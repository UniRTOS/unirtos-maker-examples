/**
 * @file pid.h
 * @brief 角速度环 PID 结构与接口。
 *
 * @details
 * PID 采用微分先行 + 一阶滤波的形式：微分项基于误差变化率并做低通，
 * 积分项按 integral_limit 单独限幅，同时限制累计状态，避免长时间超限。
 */

#ifndef DRONE_FLIGHT_PID_H
#define DRONE_FLIGHT_PID_H

/** 单轴角速度 PID 状态与参数。 */
typedef struct {
    float proportional;           /**< 比例系数 */
    float integral_gain;          /**< 积分系数 */
    float derivative_gain;        /**< 微分系数 */
    float integral_limit;         /**< 积分项输出限幅，0 表示不允许积分 */
    float derivative_cutoff_hz;   /**< 微分一阶低通截止频率 Hz，0 表示不滤波 */
    float integral;               /**< 累计积分 */
    float derivative;             /**< 滤波后的微分 */
    float previous_error;         /**< 上次误差，用于求微分 */
    int initialized;              /**< 1 表示已有历史误差 */
    int derivative_initialized;   /**< 1 表示微分已完成首次赋值 */
} drone_pid_t;

/**
 * @brief 清除 PID 控制器保存的历史状态。
 *
 * @param pid 控制器状态，不能为空。
 */
void drone_pid_reset(drone_pid_t *pid);

/**
 * @brief 计算一次 PID 输出。
 *
 * @param pid 控制器状态。
 * @param error 当前误差。
 * @param dt 距上次更新的时间，单位秒。
 * @return 比例、积分、微分三项之和。
 * @note 误差越界时复位并返回 0；dt 不在 (0, 0.1) 秒内时清除积分和微分状态。
 */
float drone_pid_update(drone_pid_t *pid, float error, float dt);

#endif