/**
 * @file estimate.c
 * @brief 姿态估计实现。
 *
 * @details
 * 用陀螺仪角速度积分姿态四元数，角速度先做一阶低通。只有当电机未活动且
 * 加速度模长接近 1 g 时，才用重力方向按很小的权重做慢速修正，避免飞行中的
 * 机体加速度被误当作重力。
 */

#include "flight/estimate.h"
#include "flight/lpf.h"
#include <math.h>

#define DRONE_GRAVITY 9.80665f
/* Original XW-Drone: alpha 0.2 and weight 0.003 per cycle at ~1 kHz. */
#define DRONE_RATE_CUTOFF_HZ 35.5f
#define DRONE_ACC_WEIGHT_PER_S 3.0f

/**
 * @brief 计算三维向量的模长。
 *
 * @param value 输入向量。
 * @return 模长。
 */
static float vector_length(drone_vector_t value)
{
    return sqrtf(value.x * value.x + value.y * value.y + value.z * value.z);
}

/**
 * @brief 计算两个四元数的乘积。
 *
 * @param left 左乘四元数。
 * @param right 右乘四元数。
 * @return 乘积，未归一化。
 */
static drone_quaternion_t multiply(drone_quaternion_t left, drone_quaternion_t right)
{
    drone_quaternion_t result = {
        left.w * right.w - left.x * right.x - left.y * right.y - left.z * right.z,
        left.w * right.x + left.x * right.w + left.y * right.z - left.z * right.y,
        left.w * right.y + left.y * right.w + left.z * right.x - left.x * right.z,
        left.w * right.z + left.z * right.w + left.x * right.y - left.y * right.x
    };
    return result;
}

/**
 * @brief 将旋转向量转换为四元数。
 *
 * @details
 * 向量方向为旋转轴，长度为旋转角（弧度）。角度接近 0 时直接返回单位四元数，
 * 避免除以 0。
 *
 * @param vector 旋转向量。
 * @return 对应的旋转四元数。
 */
static drone_quaternion_t rotation_vector(drone_vector_t vector)
{
    float angle = vector_length(vector);
    drone_quaternion_t result = { 1, 0, 0, 0 };
    if (angle > 0.000001f) {
        float scale = sinf(angle * 0.5f) / angle;
        result.w = cosf(angle * 0.5f);
        result.x = vector.x * scale;
        result.y = vector.y * scale;
        result.z = vector.z * scale;
    }
    return result;
}

/**
 * @brief 对姿态右乘一次旋转并归一化。
 *
 * @details
 * 归一化后若模长异常（过小或过大）则拒绝写入，返回失败，防止姿态被污染。
 *
 * @param estimator 姿态估计器。
 * @param rotation 旋转向量，单位弧度。
 * @return 0 表示成功，-1 表示四元数异常。
 */
static int rotate(drone_estimator_t *estimator, drone_vector_t rotation)
{
    drone_quaternion_t value = multiply(estimator->attitude, rotation_vector(rotation));
    float norm = sqrtf(value.w * value.w + value.x * value.x + value.y * value.y + value.z * value.z);
    if (!(norm > 0.000001f && norm < 1000.0f)) return -1;
    value.w /= norm;
    value.x /= norm;
    value.y /= norm;
    value.z /= norm;
    estimator->attitude = value;
    return 0;
}

/**
 * @brief 按原版设计意图初始化滤波参数并重置姿态。
 *
 * @param estimator 姿态估计器。
 */
void drone_estimator_init(drone_estimator_t *estimator)
{
    estimator->rate_cutoff_hz = DRONE_RATE_CUTOFF_HZ;
    estimator->acc_weight_per_s = DRONE_ACC_WEIGHT_PER_S;
    estimator->acc_weight_flight_per_s = 0.0f;
    drone_estimator_reset(estimator);
}

/**
 * @brief 只重置姿态与角速度状态，保留滤波参数。
 *
 * @param estimator 姿态估计器。
 */
void drone_estimator_reset(drone_estimator_t *estimator)
{
    estimator->attitude.w = 1.0f;
    estimator->attitude.x = estimator->attitude.y = estimator->attitude.z = 0.0f;
    estimator->rates.x = estimator->rates.y = estimator->rates.z = 0.0f;
    estimator->rates_initialized = 0;
}

/**
 * @brief 用陀螺仪积分姿态，并在静止时用重力方向做慢速修正。
 *
 * @details
 * 角速度先按 rate_cutoff_hz 做一阶低通再积分，系数由本次 dt 换算。加速度模长接近
 * 1 g 时施加重力修正：电机未活动用 acc_weight_per_s，活动时用更低的
 * acc_weight_flight_per_s，以抑制飞行中陀螺积分漂移。任一输入越界都返回失败，
 * 由上层判定 IMU 不可用。
 *
 * @param estimator 姿态估计器。
 * @param gyro 角速度，单位 rad/s。
 * @param accel 加速度，单位 m/s^2。
 * @param dt 距上次更新的时间，单位秒。
 * @param motors_active 电机是否活动，非 0 时改用飞行中重力修正权重。
 * @return 0 表示成功，-1 表示输入越界或姿态异常。
 */
int drone_estimator_step(drone_estimator_t *estimator, drone_vector_t gyro,
                         drone_vector_t accel, float dt, int motors_active)
{
    float accel_norm;
    drone_vector_t rotation;
    if (!estimator || !(dt > 0.0f && dt <= 0.1f) ||
        !(gyro.x >= -40.0f && gyro.x <= 40.0f) || !(gyro.y >= -40.0f && gyro.y <= 40.0f) ||
        !(gyro.z >= -40.0f && gyro.z <= 40.0f) || !(accel.x >= -100.0f && accel.x <= 100.0f) ||
        !(accel.y >= -100.0f && accel.y <= 100.0f) || !(accel.z >= -100.0f && accel.z <= 100.0f)) return -1;
    if (!estimator->rates_initialized) {
        estimator->rates = gyro;
        estimator->rates_initialized = 1;
    } else {
        float alpha = drone_lpf_alpha(estimator->rate_cutoff_hz, dt);
        estimator->rates.x += alpha * (gyro.x - estimator->rates.x);
        estimator->rates.y += alpha * (gyro.y - estimator->rates.y);
        estimator->rates.z += alpha * (gyro.z - estimator->rates.z);
    }
    rotation.x = estimator->rates.x * dt;
    rotation.y = estimator->rates.y * dt;
    rotation.z = estimator->rates.z * dt;
    if (rotate(estimator, rotation) != 0) return -1;
    accel_norm = vector_length(accel);
    if (accel_norm > DRONE_GRAVITY * 0.9f && accel_norm < DRONE_GRAVITY * 1.1f) {
        drone_quaternion_t q = estimator->attitude;
        drone_vector_t up = { 2.0f * (q.x * q.z - q.w * q.y),
                              2.0f * (q.y * q.z + q.w * q.x),
                              1.0f - 2.0f * (q.x * q.x + q.y * q.y) };
        drone_vector_t cross = { accel.y * up.z - accel.z * up.y,
                                 accel.z * up.x - accel.x * up.z,
                                 accel.x * up.y - accel.y * up.x };
        float cross_norm = vector_length(cross);
        float dot = (accel.x * up.x + accel.y * up.y + accel.z * up.z) / accel_norm;
        if (dot > 1.0f) dot = 1.0f;
        if (dot < -1.0f) dot = -1.0f;
        if (cross_norm > 0.000001f) {
            float weight = (motors_active ? estimator->acc_weight_flight_per_s : estimator->acc_weight_per_s) * dt;
            float scale = acosf(dot) * (weight > 1.0f ? 1.0f : weight) / cross_norm;
            rotation.x = cross.x * scale;
            rotation.y = cross.y * scale;
            rotation.z = cross.z * scale;
            if (rotate(estimator, rotation) != 0) return -1;
        }
    }
    return 0;
}