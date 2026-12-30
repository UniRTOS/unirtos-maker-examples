/**
 * @file safety.c
 * @brief 解锁/上锁、挑战值校验与超时保护实现。
 *
 * @details
 * 实现「挑战值 + 递增序号 + 时效」三重校验。上锁和急停不受挑战值限制，
 * 保证任何情况下都能停机；解锁则额外要求先收到过低油门中立帧，并满足
 * IMU、电池、PWM 三项健康条件。挑战值超过 4500 ms 未更新、控制帧间隔超过
 * 4000 ms 或云链路断开时，已解锁则进入缓降（同原版 descend()：姿态改平，
 * 油门每 10 s 降满量程，降到 0 上锁），未解锁则直接撤销会话。
 */

#include "flight/safety.h"

#define DRONE_CONTROL_TIMEOUT_MS 4000u
#define DRONE_CHALLENGE_TIMEOUT_MS 4500u
#define DRONE_DESCEND_TIME_MS 10000.0f

/**
 * @brief 上锁并清除油门指令。
 *
 * @param state 安全状态。
 */
static void disarm(drone_safety_t *state)
{
    state->armed = 0;
    state->arm_eligible = 0;
    state->descending = 0;
    state->frame.throttle = 0.0f;
}

/**
 * @brief 失联时进入缓降；未解锁或油门已为 0 时直接撤销会话。
 *
 * @details 撤销挑战值使旧帧失效，只有链路恢复后新挑战值下的控制帧才能接管。
 *
 * @param state 安全状态。
 * @param reason 触发原因，缓降结束上锁时记录。
 * @param now_ms 当前系统毫秒时间。
 */
static void start_descend(drone_safety_t *state, drone_disarm_reason_t reason, unsigned int now_ms)
{
    if (state->descending) return;
    if (!state->armed || !(state->frame.throttle > 0.0f)) {
        drone_safety_disconnect_for(state, reason);
        return;
    }
    state->challenge_valid = 0;
    state->previous_challenge_valid = 0;
    state->frame_valid = 0;
    state->last_sequence = 0;
    state->frame.roll = 0.0f;
    state->frame.pitch = 0.0f;
    state->frame.yaw = 0.0f;
    state->frame.action = DRONE_CONTROL_NONE;
    state->descending = 1;
    state->descend_last_ms = now_ms;
    state->descend_reason = reason;
}

/**
 * @brief 初始化安全状态为未解锁、无挑战值。
 *
 * @param state 安全状态。
 */
void drone_safety_init(drone_safety_t *state)
{
    drone_safety_t empty = { 0 };
    *state = empty;
}

/**
 * @brief 更新解锁所需的健康条件。
 *
 * @details IMU、电池、PWM 任一不可用即调用 drone_safety_disconnect()，
 * 立即撤销挑战值、控制帧和解锁状态。
 *
 * @param state 安全状态。
 * @param imu_ready IMU 是否可用。
 * @param battery_ready 电池是否可用（监测关闭时恒为可用）。
 * @param outputs_ready PWM 是否可用。
 */
void drone_safety_set_health(drone_safety_t *state, int imu_ready, int battery_ready, int outputs_ready)
{
    state->imu_ready = imu_ready != 0;
    state->battery_ready = battery_ready != 0;
    state->outputs_ready = outputs_ready != 0;
    if (!state->outputs_ready) drone_safety_disconnect_for(state, DRONE_DISARM_OUTPUTS);
    else if (!state->imu_ready) drone_safety_disconnect_for(state, DRONE_DISARM_IMU);
    else if (!state->battery_ready) drone_safety_disconnect_for(state, DRONE_DISARM_BATTERY);
}

/**
 * @brief 接受新的挑战值，并保留上一值以容忍链路延迟。
 *
 * @details
 * 挑战值每 2 秒轮换，网络中可能同时存在新旧两代控制帧。切换时把旧值
 * 及其签发时间、序号水位一起保存，旧帧只在很短的窗口内仍可被接受。
 *
 * @param state 安全状态。
 * @param challenge 新挑战值，0 表示无效并被忽略。
 * @param now_ms 签发时间。
 */
void drone_safety_set_challenge(drone_safety_t *state, unsigned int challenge, unsigned int now_ms)
{
    if (challenge == 0u || state->challenge == challenge) return;
    state->previous_challenge = state->challenge;
    state->previous_challenge_time_ms = state->challenge_time_ms;
    state->previous_sequence = state->last_sequence;
    state->previous_challenge_valid = state->challenge_valid;
    state->challenge = challenge;
    state->challenge_time_ms = now_ms;
    state->last_sequence = 0u;
    state->challenge_valid = 1;
}

/**
 * @brief 撤销控制会话：清空挑战值、控制帧并上锁。
 *
 * @param state 安全状态。
 */
void drone_safety_disconnect(drone_safety_t *state)
{
    drone_safety_disconnect_for(state, DRONE_DISARM_LOCAL);
}

/**
 * @brief 带原因撤销控制会话。
 *
 * @details 只有「解锁→上锁」的跳变才记录原因，未解锁时的重复撤销不覆盖。
 *
 * @param state 安全状态。
 * @param reason 撤销原因。
 */
void drone_safety_disconnect_for(drone_safety_t *state, drone_disarm_reason_t reason)
{
    if (state->armed) {
        state->disarm_reason = reason;
        if (state->disarm_count != ~0u) ++state->disarm_count;
    }
    state->challenge_valid = 0;
    state->previous_challenge_valid = 0;
    state->frame_valid = 0;
    state->last_sequence = 0;
    disarm(state);
}

/**
 * @brief 云链路断开：已解锁且有油门时进入缓降，否则直接撤销会话。
 *
 * @param state 安全状态。
 * @param now_ms 当前系统毫秒时间。
 */
void drone_safety_link_lost(drone_safety_t *state, unsigned int now_ms)
{
    start_descend(state, DRONE_DISARM_LINK, now_ms);
}

/**
 * @brief 校验并应用一条遥控控制帧。
 *
 * @details
 * 上锁和急停不受挑战值限制，只要链路存在就执行，保证能随时停机。
 * 其余动作要求挑战值为当前值或短暂保留的上一值、序号严格递增、
 * 挑战未超时，且四个通道都在合法范围内。
 * 解锁还必须满足：先收到过低油门中立帧（arm_eligible）、油门低于 5%、
 * IMU/电池/PWM 全部就绪。
 *
 * @param state 安全状态。
 * @param frame 待处理的控制帧。
 * @param now_ms 接收时间。
 * @return 1 表示帧被接受，0 表示被拒绝。
 */
int drone_safety_accept(drone_safety_t *state, const drone_control_frame_t *frame, unsigned int now_ms)
{
    int current;
    if (!state || !frame) return 0;
    if (frame->action == DRONE_CONTROL_DISARM || frame->action == DRONE_CONTROL_EMERGENCY_STOP) {
        drone_safety_disconnect_for(state, frame->action == DRONE_CONTROL_DISARM ?
                                    DRONE_DISARM_COMMAND : DRONE_DISARM_EMERGENCY);
        return 1;
    }
    drone_safety_tick(state, now_ms);
    current = state->challenge_valid && frame->challenge == state->challenge &&
              now_ms - state->challenge_time_ms <= DRONE_CHALLENGE_TIMEOUT_MS &&
              frame->sequence > state->last_sequence;
    if ((!current && !(state->previous_challenge_valid && frame->challenge == state->previous_challenge &&
                       now_ms - state->previous_challenge_time_ms <= DRONE_CHALLENGE_TIMEOUT_MS &&
                       frame->sequence > state->previous_sequence)) ||
        !(frame->roll >= -1.0f && frame->roll <= 1.0f) ||
        !(frame->pitch >= -1.0f && frame->pitch <= 1.0f) ||
        !(frame->yaw >= -1.0f && frame->yaw <= 1.0f) ||
        !(frame->throttle >= 0.0f && frame->throttle <= 1.0f) ||
        frame->action < DRONE_CONTROL_NONE || frame->action > DRONE_CONTROL_EMERGENCY_STOP) {
        return 0;
    }

    state->frame = *frame;
    state->descending = 0;
    if (state->frame_count) {
        unsigned int gap = now_ms - state->stat_last_frame_ms;
        if (gap > state->frame_gap_max_ms) state->frame_gap_max_ms = gap;
        if (gap > 2000u && state->frame_gaps_over_2s != ~0u) ++state->frame_gaps_over_2s;
    }
    if (state->frame_count != ~0u) ++state->frame_count;
    state->stat_last_frame_ms = now_ms;
    if (current) {
        state->last_sequence = frame->sequence;
        state->previous_challenge_valid = 0;
    } else {
        state->previous_sequence = frame->sequence;
    }
    state->last_frame_ms = now_ms;
    state->frame_valid = 1;
    if (frame->action == DRONE_CONTROL_NONE && frame->throttle < 0.05f &&
               state->imu_ready && state->battery_ready && state->outputs_ready) {
        state->arm_eligible = 1;
    } else if (frame->action == DRONE_CONTROL_ARM && frame->throttle < 0.05f &&
               state->imu_ready && state->battery_ready && state->outputs_ready && state->arm_eligible) {
        state->armed = 1;
        state->arm_eligible = 0;
    }
    return 1;
}

/**
 * @brief 检查挑战值和控制帧是否超时。
 *
 * @details
 * 挑战值超过 4500 ms 未更新，或控制帧间隔超过 4000 ms，即进入缓降（未解锁则
 * 直接撤销会话）。缓降中按经过时间扣减油门，降到 0 时上锁并记录触发原因。
 * 未解锁状态下没有有效会话时持续保持上锁。
 *
 * @param state 安全状态。
 * @param now_ms 当前系统毫秒时间。
 */
void drone_safety_tick(drone_safety_t *state, unsigned int now_ms)
{
    if (state->descending) {
        int elapsed = (int)(now_ms - state->descend_last_ms);
        if (elapsed <= 0) return;
        state->descend_last_ms = now_ms;
        state->frame.throttle -= (float)elapsed / DRONE_DESCEND_TIME_MS;
        if (!(state->frame.throttle > 0.0f)) drone_safety_disconnect_for(state, state->descend_reason);
        return;
    }
    if (state->challenge_valid && now_ms - state->challenge_time_ms > DRONE_CHALLENGE_TIMEOUT_MS)
        start_descend(state, DRONE_DISARM_CHALLENGE_TIMEOUT, now_ms);
    else if (state->challenge_valid && state->frame_valid && now_ms - state->last_frame_ms > DRONE_CONTROL_TIMEOUT_MS)
        start_descend(state, DRONE_DISARM_FRAME_TIMEOUT, now_ms);
    else if (!state->challenge_valid || !state->frame_valid)
        disarm(state);
}