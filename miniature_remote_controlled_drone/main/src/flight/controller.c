/**
 * @file controller.c
 * @brief 姿态控制器实现。
 *
 * @details
 * 先做输入合法性检查，再把遥控杆量转换成期望倾角，通过与实测重力方向
 * 叉乘得到旋转误差，最后经三轴角速度 PID 输出力矩并交给混控。未解锁或
 * 油门低于 5% 时不做姿态闭环，只输出怠速推力。
 */

#include "flight/controller.h"
#include "board_config.h"
#include <math.h>

#define DRONE_PI 3.1415926536f
#define DRONE_TILT_MAX (DRONE_PI / 6.0f)
#define DRONE_YAW_RATE_MAX (DRONE_PI * 300.0f / 180.0f)
#define DRONE_MIN_THRUST 0.10f

/**
 * @brief 按给定参数构造一个角速度 PID。
 *
 * @param proportional 比例系数。
 * @param integral 积分系数。
 * @param derivative 微分系数。
 * @param limit 积分项限幅。
 * @param cutoff_hz 微分一阶低通截止频率，0 表示不滤波。
 * @return 初始化后的 PID 结构。
 */
static drone_pid_t make_pid(float proportional, float integral, float derivative, float limit, float cutoff_hz)
{
    drone_pid_t pid = { 0 };
    pid.proportional = proportional;
    pid.integral_gain = integral;
    pid.derivative_gain = derivative;
    pid.integral_limit = limit;
    pid.derivative_cutoff_hz = cutoff_hz;
    return pid;
}

/**
 * @brief 初始化三轴角速度 PID 与偏航目标。
 *
 * @param controller 待初始化的控制器。
 */
void drone_controller_init(drone_controller_t *controller)
{
    controller->roll_rate = make_pid(0.06f, 0.2f, 0.002f, 0.15f, 15.0f);
    controller->pitch_rate = make_pid(0.05f, 0.2f, 0.001f, 0.15f, 15.0f);
    controller->yaw_rate = make_pid(0.3f, 0.01f, 0.0f, 0.0f, 35.5f);
    controller->angle_p_rp = 7.0f;
    controller->angle_p_yaw = 3.0f;
    controller->tilt_max = DRONE_TILT_MAX;
    controller->trim_roll = 0.036f;
    controller->trim_pitch = -0.033f;
    controller->pitch_torque_offset = -0.015f;
    controller->roll_torque_offset = -0.02f;
    controller->integral_throttle = 0.6f;
    controller->yaw_target = 0.0f;
    controller->yaw_valid = 0;
}

/**
 * @brief 清除三轴 PID 历史并作废偏航目标。
 *
 * @param controller 控制器状态。
 */
void drone_controller_reset(drone_controller_t *controller)
{
    drone_pid_reset(&controller->roll_rate);
    drone_pid_reset(&controller->pitch_rate);
    drone_pid_reset(&controller->yaw_rate);
    controller->yaw_valid = 0;
}

void drone_controller_snapshot(const drone_controller_t *controller, const drone_control_frame_t *frame,
                               int armed, drone_controller_snapshot_t *snapshot)
{
    drone_controller_snapshot_t empty = { 0 };
    const drone_pid_t *axes[3];
    float torque[3];
    float thrust;
    unsigned int index;
    if (!snapshot) return;
    *snapshot = empty;
    if (!controller || !frame || !armed) return;
    if (frame->throttle < 0.05f) {
        for (index = 0; index < DRONE_MOTOR_COUNT; ++index)
            snapshot->raw_motors[index] = BOARD_MOTOR_IDLE_THRUST;
        return;
    }
    if (!controller->roll_rate.initialized || !controller->pitch_rate.initialized ||
        !controller->yaw_rate.initialized || !(frame->throttle <= 1.0f)) return;
    axes[0] = &controller->roll_rate;
    axes[1] = &controller->pitch_rate;
    axes[2] = &controller->yaw_rate;
    for (index = 0; index < 3u; ++index) {
        snapshot->pid[index][0] = axes[index]->proportional * axes[index]->previous_error;
        snapshot->pid[index][1] = axes[index]->integral_gain * axes[index]->integral;
        snapshot->pid[index][2] = axes[index]->derivative_gain * axes[index]->derivative;
        torque[index] = snapshot->pid[index][0] + snapshot->pid[index][1] + snapshot->pid[index][2];
    }
    torque[1] += controller->pitch_torque_offset;
    torque[0] += controller->roll_torque_offset;
    snapshot->active = 1;
    if (!(torque[0] >= -10000.0f && torque[0] <= 10000.0f) ||
        !(torque[1] >= -10000.0f && torque[1] <= 10000.0f) ||
        !(torque[2] >= -10000.0f && torque[2] <= 10000.0f)) return;
    snapshot->mixer_valid = 1;
    thrust = DRONE_MIN_THRUST + (frame->throttle - 0.05f) * (1.0f - DRONE_MIN_THRUST) / 0.95f;
    snapshot->raw_motors[DRONE_MOTOR_RL] = thrust + torque[0] + torque[1] - torque[2];
    snapshot->raw_motors[DRONE_MOTOR_RR] = thrust - torque[0] + torque[1] + torque[2];
    snapshot->raw_motors[DRONE_MOTOR_FR] = thrust - torque[0] - torque[1] - torque[2];
    snapshot->raw_motors[DRONE_MOTOR_FL] = thrust + torque[0] - torque[1] + torque[2];
    for (index = 0; index < DRONE_MOTOR_COUNT; ++index) {
        if (snapshot->raw_motors[index] < 0.0f) snapshot->clip_low |= 1u << index;
        if (snapshot->raw_motors[index] > 1.0f) snapshot->clip_high |= 1u << index;
    }
}

/**
 * @brief 计算姿态自稳所需的四路电机输出。
 *
 * @details
 * 先做输入合法性检查：dt 必须在 (0, 0.1) 秒，四元数模长接近 1，
 * 遥控通道在 [-1, 1]，角速度在 +/-40 rad/s 内。任一不满足即复位控制器
 * 并返回失败。未解锁或油门低于 5% 时不做姿态闭环，只输出怠速
 * BOARD_MOTOR_IDLE_THRUST。自稳时把期望倾角（最大 +/-30 度）转换为
 * 目标重力方向，与实测方向叉乘得到旋转误差，再经角速度环输出力矩。
 *
 * @param controller 控制器状态。
 * @param estimate 当前姿态估计。
 * @param frame 遥控控制帧。
 * @param armed 解锁标志。
 * @param dt 控制周期，单位秒。
 * @param motors 四路电机输出。
 * @return 0 表示已输出，-1 表示输入非法。
 */
int drone_controller_step(drone_controller_t *controller, const drone_estimator_t *estimate,
                          const drone_control_frame_t *frame, int armed, float dt,
                          float motors[DRONE_MOTOR_COUNT])
{
    drone_quaternion_t q;
    drone_vector_t actual;
    drone_vector_t target;
    drone_vector_t error;
    float norm;
    float cross_norm;
    float dot;
    float yaw;
    float yaw_command;
    float yaw_error;
    float target_roll;
    float target_pitch;
    float thrust;
    float roll_torque;
    float pitch_torque;
    float yaw_torque;
    if (!controller || !estimate || !frame || !motors) return -1;
    drone_mixer_update(motors, 0, 0, 0, 0, 0);
    q = estimate->attitude;
    norm = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!(dt > 0.0f && dt < 0.1f) || !(norm > 0.9f && norm < 1.1f) ||
        !(frame->roll >= -1.0f && frame->roll <= 1.0f) ||
        !(frame->pitch >= -1.0f && frame->pitch <= 1.0f) ||
        !(frame->yaw >= -1.0f && frame->yaw <= 1.0f) ||
        !(frame->throttle >= 0.0f && frame->throttle <= 1.0f) ||
        !(estimate->rates.x >= -40.0f && estimate->rates.x <= 40.0f) ||
        !(estimate->rates.y >= -40.0f && estimate->rates.y <= 40.0f) ||
        !(estimate->rates.z >= -40.0f && estimate->rates.z <= 40.0f)) {
        drone_controller_reset(controller);
        return -1;
    }
    if (!armed) {
        drone_controller_reset(controller);
        return 0;
    }
    if (frame->throttle < 0.05f) {
        drone_controller_reset(controller);
        drone_mixer_update(motors, BOARD_MOTOR_IDLE_THRUST > 0.0f, BOARD_MOTOR_IDLE_THRUST, 0, 0, 0);
        return 0;
    }
    actual.x = 2.0f * (q.x * q.z - q.w * q.y);
    actual.y = 2.0f * (q.y * q.z + q.w * q.x);
    actual.z = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
    target_roll = frame->roll * controller->tilt_max + controller->trim_roll;
    target_pitch = frame->pitch * controller->tilt_max + controller->trim_pitch;
    target.x = -sinf(target_pitch);
    target.y = sinf(target_roll) * cosf(target_pitch);
    target.z = cosf(target_roll) * cosf(target_pitch);
    error.x = target.y * actual.z - target.z * actual.y;
    error.y = target.z * actual.x - target.x * actual.z;
    error.z = target.x * actual.y - target.y * actual.x;
    cross_norm = sqrtf(error.x * error.x + error.y * error.y + error.z * error.z);
    dot = target.x * actual.x + target.y * actual.y + target.z * actual.z;
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;
    if (cross_norm > 0.000001f) {
        float factor = acosf(dot) / cross_norm;
        error.x *= factor;
        error.y *= factor;
    } else {
        error.x = error.y = 0.0f;
    }
    yaw = atan2f(2.0f * (q.x * q.y + q.w * q.z), q.w * q.w + q.x * q.x - q.y * q.y - q.z * q.z);
    yaw_command = frame->yaw >= -0.1f && frame->yaw <= 0.1f ? 0.0f : frame->yaw;
    if (!controller->yaw_valid || yaw_command != 0.0f) {
        controller->yaw_target = yaw;
        controller->yaw_valid = 1;
    }
    yaw_error = controller->yaw_target - yaw;
    if (yaw_error > DRONE_PI) yaw_error -= 2.0f * DRONE_PI;
    if (yaw_error < -DRONE_PI) yaw_error += 2.0f * DRONE_PI;
    roll_torque = drone_pid_update(&controller->roll_rate, controller->angle_p_rp * error.x - estimate->rates.x, dt);
    pitch_torque = drone_pid_update(&controller->pitch_rate, controller->angle_p_rp * error.y - estimate->rates.y, dt);
    if (frame->throttle < controller->integral_throttle) {
        roll_torque -= controller->roll_rate.integral_gain * controller->roll_rate.integral;
        pitch_torque -= controller->pitch_rate.integral_gain * controller->pitch_rate.integral;
        controller->roll_rate.integral = 0.0f;
        controller->pitch_rate.integral = 0.0f;
    }
    pitch_torque += controller->pitch_torque_offset;
    roll_torque += controller->roll_torque_offset;
    yaw_torque = drone_pid_update(&controller->yaw_rate, controller->angle_p_yaw * yaw_error - yaw_command * DRONE_YAW_RATE_MAX - estimate->rates.z, dt);
    thrust = DRONE_MIN_THRUST + (frame->throttle - 0.05f) * (1.0f - DRONE_MIN_THRUST) / 0.95f;
    drone_mixer_update(motors, 1, thrust, roll_torque, pitch_torque, yaw_torque);
    return 0;
}