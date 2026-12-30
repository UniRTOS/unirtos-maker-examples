/**
 * @file inversion.c
 * @brief 持续倒置检测实现。
 *
 * @details
 * 用机体向上轴在世界系中的 Z 分量判断姿态：低于 -0.7 表示已接近倒置，
 * 持续 1500 ms 即锁存为异常。锁存后不再自动解除，必须重新上锁才能清除。
 */

#include "flight/inversion.h"

/**
 * @brief 清除倒置检测的计时和锁存状态。
 *
 * @param state 倒置检测状态。
 */
void drone_inversion_init(drone_inversion_t *state)
{
    drone_inversion_t initial = { 0 };
    *state = initial;
}

/**
 * @brief 判断机体是否持续倒置并应触发停机。
 *
 * @details
 * body_up_z 是机体 Z 轴在世界坐标中的 Z 分量：正立约为 +1，倒置约为 -1。
 * 低于 -0.7 持续 1500 ms 即锁存为异常，锁存后不再自动解除，必须上锁重置。
 * 未解锁时清空状态，避免地面摆放方向影响后续判断。
 *
 * @param state 倒置检测状态。
 * @param body_up_z 机体向上轴在世界系中的 Z 分量，有效范围 [-1.01, 1.01]。
 * @param armed 解锁标志。
 * @param now_ms 当前系统毫秒时间。
 * @return 1 表示可以继续运行，0 表示应停机或输入无效。
 */
int drone_inversion_update(drone_inversion_t *state, float body_up_z, int armed, unsigned int now_ms)
{
    if (!state || !(body_up_z >= -1.01f && body_up_z <= 1.01f)) return 0;
    if (!armed) {
        drone_inversion_init(state);
        return 1;
    }
    if (state->latched) return 0;
    if (body_up_z < -0.7f) {
        if (!state->pending) {
            state->since_ms = now_ms;
            state->pending = 1;
        } else if (now_ms - state->since_ms >= 1500u) {
            state->latched = 1;
            return 0;
        }
    } else {
        state->pending = 0;
    }
    return 1;
}