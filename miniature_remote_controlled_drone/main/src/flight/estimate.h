/**
 * @file estimate.h
 * @brief 姿态估计接口与向量、四元数类型。
 *
 * @details
 * 用陀螺仪积分姿态，并在判定静止时用重力方向做慢速修正。
 */

#ifndef DRONE_FLIGHT_ESTIMATE_H
#define DRONE_FLIGHT_ESTIMATE_H

/** 三维向量。 */
typedef struct { float x, y, z; } drone_vector_t;
/** 单位四元数，w 为实部。 */
typedef struct { float w, x, y, z; } drone_quaternion_t;

/** 姿态估计器状态与滤波参数。 */
typedef struct {
    drone_quaternion_t attitude;  /**< 当前姿态四元数 */
    drone_vector_t rates;         /**< 一阶低通后的角速度，单位 rad/s */
    int rates_initialized;        /**< 1 表示角速度滤波已完成首次赋值 */
    float rate_cutoff_hz;         /**< 角速度低通截止频率 Hz，0 表示不滤波 */
    float acc_weight_per_s;       /**< 重力修正权重，单位 1/s（每周期权重 = 该值 * dt） */
    float acc_weight_flight_per_s; /**< 电机运行时的重力修正权重 1/s，0 为关闭 */
} drone_estimator_t;

/**
 * @brief 按原版设计意图初始化滤波参数并重置姿态。
 *
 * @param estimator 姿态估计器。
 */
void drone_estimator_init(drone_estimator_t *estimator);

/**
 * @brief 只重置姿态与角速度状态，保留在线调整过的滤波参数。
 *
 * @param estimator 姿态估计器。
 */
void drone_estimator_reset(drone_estimator_t *estimator);

/**
 * @brief 用陀螺仪积分姿态，并在静止时用重力方向做慢速修正。
 *
 * @param estimator 姿态估计器。
 * @param gyro 角速度，单位 rad/s。
 * @param accel 加速度，单位 m/s^2。
 * @param dt 距上次更新的时间，单位秒。
 * @param motors_active 电机是否活动，非 0 时改用飞行中重力修正权重。
 * @return 0 表示成功，-1 表示输入越界或姿态异常。
 */
int drone_estimator_step(drone_estimator_t *estimator, drone_vector_t gyro,
                         drone_vector_t accel, float dt, int motors_active);

#endif