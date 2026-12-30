/**
 * @file runtime.h
 * @brief 飞控运行时聚合结构与接口。
 *
 * @details
 * 把安全、电池、控制器、姿态估计、IMU 校准和倒置检测聚合为一个状态机，
 * 由 drone_runtime_step() 驱动一个完整控制周期。
 */

#ifndef DRONE_FLIGHT_RUNTIME_H
#define DRONE_FLIGHT_RUNTIME_H

#include "flight/battery.h"
#include "flight/controller.h"
#include "flight/imu_processing.h"
#include "flight/inversion.h"

/** MPU FIFO 采样间隔：SMPLRT_DIV=0 且 DLPF 开启时为 1 kHz。 */
#define DRONE_IMU_SAMPLE_DT_S 0.001f

/** imu_ready 最近一次被清零的原因，用于定位意外上锁。 */
enum {
    DRONE_IMU_FAULT_NONE = 0,     /**< 未发生 */
    DRONE_IMU_FAULT_NO_SAMPLE,    /**< 本周期没有 IMU 样本 */
    DRONE_IMU_FAULT_GAP,          /**< 样本间隔 >= 100 ms */
    DRONE_IMU_FAULT_ESTIMATOR,    /**< 未校准或姿态估计失败 */
    DRONE_IMU_FAULT_INVERTED,     /**< 倒置检测未通过 */
    DRONE_IMU_FAULT_CONTROLLER    /**< 控制器拒绝（角速度或姿态异常） */
};

/** 飞控运行时：把各子模块与共享标志聚合在一起。 */
typedef struct {
    drone_safety_t safety;                  /**< 解锁、挑战值与超时状态 */
    drone_battery_t battery;                /**< 电池保护状态 */
    drone_controller_t controller;          /**< 三轴角速度控制器 */
    drone_estimator_t estimator;            /**< 姿态估计器 */
    drone_imu_calibration_t calibration;    /**< 加速度与陀螺仪校准参数 */
    drone_inversion_t inversion;            /**< 持续倒置检测 */
    unsigned int last_step_ms;              /**< 上次控制周期的时刻 */
    unsigned int last_battery_ms;           /**< 上次电池采样的时刻 */
    unsigned long long timing_total_ms;      /**< 连续样本间隔累计值，单位 ms */
    unsigned int timing_intervals;           /**< 已统计的样本间隔数 */
    unsigned int timing_max_ms;              /**< 最大样本间隔，单位 ms */
    unsigned int timing_overruns;            /**< 间隔不小于 8 ms 的次数 */
    unsigned int timing_invalid;             /**< 间隔为 0 或不小于 100 ms 的次数 */
    int step_time_valid;                    /**< 1 表示 last_step_ms 可用于求 dt */
    int battery_seen;                       /**< 1 表示已收到过电池样本 */
    int outputs_ready;                      /**< 1 表示 PWM 输出可用 */
    int imu_ready;                          /**< 1 表示本轮 IMU 数据有效 */
    int motors_active;                      /**< 上周期任一电机输出非 0，为 1 时不做重力修正 */
    int landed_valid;                       /**< 1 表示当前处于落地静止计时中 */
    unsigned int landed_since_ms;           /**< 本次落地静止开始时刻 */
    drone_vector_t last_gyro;               /**< 最近一次校准后的角速度，供日志使用 */
    drone_vector_t last_accel;              /**< 最近一次校准后的加速度，供日志使用 */
    int imu_fault;                          /**< DRONE_IMU_FAULT_*，最近一次 imu_ready 清零的原因 */
    short last_temperature_raw;             /**< 最近一次 IMU 温度原始值 */
    unsigned int imu_samples;               /**< 批量模式下已处理的 IMU 样本数 */
} drone_runtime_t;

/**
 * @brief 初始化飞控运行时及其所有子模块。
 *
 * @param runtime 待初始化的飞控状态。
 */
void drone_runtime_init(drone_runtime_t *runtime);

/**
 * @brief 设置 PWM 输出是否可用。
 *
 * @param runtime 飞控状态。
 * @param ready 1 表示 PWM 可用。
 * @note 不可用时同时撤销控制会话，防止残留解锁状态继续输出。
 */
void drone_runtime_set_outputs(drone_runtime_t *runtime, int ready);

/**
 * @brief 提交一次电池采样并刷新健康状态。
 *
 * @param runtime 飞控状态。
 * @param voltage_mv 电池电压，单位 mV。
 * @param valid 采样是否有效。
 * @param now_ms 采样时间。
 */
void drone_runtime_update_battery(drone_runtime_t *runtime, int voltage_mv, int valid, unsigned int now_ms);

/**
 * @brief 将新的控制挑战值提交给安全模块。
 *
 * @param runtime 飞控状态。
 * @param challenge 新的挑战值。
 * @param now_ms 签发时间。
 */
void drone_runtime_challenge(drone_runtime_t *runtime, unsigned int challenge, unsigned int now_ms);

/**
 * @brief 处理一条遥控控制帧。
 *
 * @param runtime 飞控状态。
 * @param frame 控制帧。
 * @param now_ms 接收时间。
 * @return 1 表示被接受，0 表示被拒绝。
 */
int drone_runtime_receive(drone_runtime_t *runtime, const drone_control_frame_t *frame, unsigned int now_ms);

/**
 * @brief 执行一次完整飞控周期。
 *
 * @param runtime 飞控状态。
 * @param sample IMU 样本，传 NULL 表示本次无有效数据。
 * @param now_ms 当前系统毫秒时间。
 * @param motors 四路电机输出。
 * @return 0 表示正常，-1 表示本周期失败。
 * @note 步进间隔必须在 (0, 100) ms 内，否则视为采样失步并重置估计器。
 */
int drone_runtime_step(drone_runtime_t *runtime, const drone_imu_sample_t *sample,
                       unsigned int now_ms, float motors[DRONE_MOTOR_COUNT]);

/**
 * @brief 用一批 1 kHz FIFO 样本执行一个飞控周期。
 *
 * @details
 * 与原版 XW-Drone 一致，每个样本都按 1 ms 做估计与控制；电机输出取最后一个样本的结果。
 * 首次调用只建立时间基准并丢弃样本；周期间隔 >= 100 ms 视为失步。
 * 本周期没有样本时保持上周期输出（已上锁则清零）。
 *
 * @param runtime 飞控状态。
 * @param samples 样本数组，按时间顺序。
 * @param count 样本数。
 * @param now_ms 当前系统毫秒时间。
 * @param motors 四路电机输出。
 * @return 0 表示正常，-1 表示失步或控制器拒绝。
 */
int drone_runtime_step_batch(drone_runtime_t *runtime, const drone_imu_sample_t *samples, unsigned int count,
                             unsigned int now_ms, float motors[DRONE_MOTOR_COUNT]);

#endif