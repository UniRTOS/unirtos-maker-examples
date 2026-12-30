/**
 * @file pid.c
 * @brief 角速度环 PID 实现。
 *
 * @details
 * 采用微分先行 + 一阶滤波：微分项基于误差变化率并做低通，积分项按
 * integral_limit 单独限幅以防止饱和。时间戳异常（dt 不在合理区间）时按首次
 * 采样处理，避免积分冲击。
 */

#include "flight/pid.h"
#include "flight/lpf.h"

/**
 * @brief 清除 PID 控制器保存的历史状态。
 *
 * @details
 * 同时清零积分、滤波后的微分、历史误差和两个初始化标志。解锁切换、
 * 输入越界或姿态失步后调用，避免旧积分继续推动电机。
 *
 * @param pid 控制器状态，不能为空。
 */
void drone_pid_reset(drone_pid_t *pid)
{
    pid->integral = 0.0f;
    pid->derivative = 0.0f;
    pid->previous_error = 0.0f;
    pid->initialized = 0;
    pid->derivative_initialized = 0;
}

/**
 * @brief 计算一次 PID 输出。
 *
 * @details
 * 误差超出 [-10000, 10000] 视为输入异常，此时复位并返回 0。
 * 仅在 dt 位于 (0, 0.1) 秒时更新积分和微分，其余情况按首次采样处理，
 * 以免时间戳跳变造成积分冲击。积分项按 integral_limit 限幅，
 * 达到限幅时同步限制累计状态，避免反向恢复被过量积分延迟。
 *
 * @param pid 控制器状态。
 * @param error 当前误差。
 * @param dt 距上次更新的时间，单位秒。
 * @return 比例、积分、微分三项之和。
 */
float drone_pid_update(drone_pid_t *pid, float error, float dt)
{
    float integral_term;
    if (!(error >= -10000.0f && error <= 10000.0f)) {
        drone_pid_reset(pid);
        return 0.0f;
    }
    if (pid->initialized && dt > 0.0f && dt < 0.1f) {
        float derivative = (error - pid->previous_error) / dt;
        pid->integral += error * dt;
        if (!pid->derivative_initialized) {
            pid->derivative = derivative;
            pid->derivative_initialized = 1;
        } else {
            pid->derivative += drone_lpf_alpha(pid->derivative_cutoff_hz, dt) * (derivative - pid->derivative);
        }
    } else {
        pid->integral = 0.0f;
        pid->derivative = 0.0f;
        pid->derivative_initialized = 0;
    }
    pid->previous_error = error;
    pid->initialized = 1;
    integral_term = pid->integral_gain * pid->integral;
    if (pid->integral_gain == 0.0f || pid->integral_limit <= 0.0f) {
        integral_term = 0.0f;
        pid->integral = 0.0f;
    } else if (integral_term > pid->integral_limit) {
        integral_term = pid->integral_limit;
        pid->integral = integral_term / pid->integral_gain;
    } else if (integral_term < -pid->integral_limit) {
        integral_term = -pid->integral_limit;
        pid->integral = integral_term / pid->integral_gain;
    }
    return pid->proportional * error + integral_term + pid->derivative_gain * pid->derivative;
}