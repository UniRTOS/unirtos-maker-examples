/**
 * @file imu_processing.h
 * @brief IMU 数据处理与校准接口。
 *
 * @details
 * 负责把原始样本转换到机体坐标，并维护六面加速度校准与陀螺仪零偏。
 */

#ifndef DRONE_FLIGHT_IMU_PROCESSING_H
#define DRONE_FLIGHT_IMU_PROCESSING_H

#include "drivers/mpu6500.h"
#include "flight/estimate.h"

#define DRONE_GYRO_CALIBRATION_SAMPLES 300u

/** 六面校准的姿态面编号。 */
typedef enum {
    DRONE_ACCEL_FACE_X_POS = 0,  /**< +X 轴朝下 */
    DRONE_ACCEL_FACE_X_NEG,      /**< -X 轴朝下 */
    DRONE_ACCEL_FACE_Y_POS,      /**< +Y 轴朝下 */
    DRONE_ACCEL_FACE_Y_NEG,      /**< -Y 轴朝下 */
    DRONE_ACCEL_FACE_Z_POS,      /**< +Z 轴朝上（水平放置） */
    DRONE_ACCEL_FACE_Z_NEG,      /**< -Z 轴朝下（倒置） */
    DRONE_ACCEL_FACE_COUNT       /**< 面总数，固定为 6 */
} drone_accel_face_e;

/** 六面校准的累积状态。 */
typedef struct {
    drone_vector_t minimum;   /**< 三个轴已采到的最小值 */
    drone_vector_t maximum;   /**< 三个轴已采到的最大值 */
    unsigned int face_mask;   /**< 已采集的面位掩码，全 6 位为 0x3F */
} drone_accel_calibration_t;

/** IMU 校准参数与采样进度。 */
typedef struct {
    drone_vector_t sum;           /**< 陀螺仪偏置采样累加值 */
    drone_vector_t bias;          /**< 陀螺仪零偏，单位 rad/s */
    drone_vector_t accel_bias;    /**< 加速度偏置，单位 m/s^2 */
    drone_vector_t accel_scale;   /**< 加速度比例，正常接近 1 */
    unsigned int samples;         /**< 已累积的陀螺仪样本数 */
    int accel_ready;              /**< 1 表示六面加速度校准已完成 */
    int ready;                    /**< 1 表示陀螺仪偏置采样已完成 */
} drone_imu_calibration_t;

/**
 * @brief 重置全部 IMU 校准参数。
 *
 * @param calibration 校准状态。
 */
void drone_imu_calibration_init(drone_imu_calibration_t *calibration);

/**
 * @brief 只重置陀螺仪偏置采样，保留六面加速度校准结果。
 *
 * @param calibration 校准状态。
 */
void drone_gyro_calibration_reset(drone_imu_calibration_t *calibration);

/**
 * @brief 初始化六面加速度校准的极值和面标记。
 *
 * @param calibration 六面校准状态。
 */
void drone_accel_calibration_init(drone_accel_calibration_t *calibration);

/**
 * @brief 校验并记录一个姿态面的平均重力向量。
 *
 * @param calibration 六面校准状态。
 * @param face 当前姿态面编号。
 * @param average_accel 该面平均加速度，已转换到机体坐标，单位 m/s^2。
 * @return 0 表示接受，-1 表示重复、方向错误或模长异常。
 */
int drone_accel_calibration_add_face(drone_accel_calibration_t *calibration,
                                     drone_accel_face_e face, drone_vector_t average_accel);

/**
 * @brief 由六面极值计算加速度计偏置与比例。
 *
 * @param accel_calibration 六面校准状态。
 * @param imu_calibration 接收偏置与比例；同时置位 accel_ready。
 * @return 0 表示成功，-1 表示面未采全或跨度异常。
 */
int drone_accel_calibration_finish(const drone_accel_calibration_t *accel_calibration,
                                   drone_imu_calibration_t *imu_calibration);

/**
 * @brief 将原始加速度按安装矩阵转换到机体坐标并换算单位。
 *
 * @param sample 原始 IMU 样本。
 * @param accel 输出加速度，单位 m/s^2。
 * @return 0 表示成功，-1 表示参数为空。
 */
int drone_imu_accel_to_body(const drone_imu_sample_t *sample, drone_vector_t *accel);

/**
 * @brief 应用加速度校准、估算陀螺仪偏置并输出机体系数据。
 *
 * @param calibration 校准状态。
 * @param sample 原始 IMU 样本。
 * @param accel 输出加速度，单位 m/s^2。
 * @param gyro 输出角速度，单位 rad/s。
 * @return 0 表示陀螺仪已校准并输出了有效数据，-1 表示仍在采样或输入无效。
 */
int drone_imu_process(drone_imu_calibration_t *calibration, const drone_imu_sample_t *sample,
                      drone_vector_t *accel, drone_vector_t *gyro);

/**
 * @brief 落地静止时把残余角速度按低通并入陀螺仪零偏。
 *
 * @param calibration 校准状态。
 * @param gyro 已去零偏的角速度，rad/s。
 * @param alpha 低通系数 [0, 1]。
 */
void drone_gyro_bias_track(drone_imu_calibration_t *calibration, drone_vector_t gyro, float alpha);

#endif