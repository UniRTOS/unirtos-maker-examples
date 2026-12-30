/**
 * @file runtime.c
 * @brief 飞控运行时调度实现。
 *
 * @details
 * 按固定顺序执行一个控制周期：IMU 校准与姿态估计、倒置检测、安全超时
 * 检查、姿态控制与混控。任何一步失败都会清零电机输出并令 imu_ready 归零，
 * 等价于禁止解锁。
 */

#include "flight/runtime.h"
#include "flight/lpf.h"
#include "board_config.h"

#define DRONE_BATTERY_TIMEOUT_MS 1500u
/* Original XW-Drone: gyroBiasFilter alpha 0.001 at ~1 kHz after 2 s landed. */
#define DRONE_GYRO_BIAS_CUTOFF_HZ 0.159f
#define DRONE_LANDED_DELAY_MS 2000u
#define DRONE_LANDED_GYRO_MAX 0.2f
#define DRONE_GRAVITY_SQ (9.80665f * 9.80665f)

/**
 * @brief 落地静止时持续修正陀螺仪零偏。
 *
 * @details
 * 落地判据与原版一致：上一周期电机无输出且加速度模长在 1 g ±10% 内；另加
 * 角速度小于 0.2 rad/s 的门限排除明显手持转动。条件连续成立 2 秒后才开始跟踪，
 * 开机零偏采样被摆放动作污染时可在数秒内收敛。电机一旦输出即停止跟踪。
 *
 * @param runtime 飞控状态。
 * @param accel 本周期加速度，m/s^2。
 * @param gyro 本周期去零偏角速度，rad/s。
 * @param now_ms 当前时间。
 * @param dt 本周期间隔，秒。
 */
static void track_gyro_bias(drone_runtime_t *runtime, drone_vector_t accel, drone_vector_t gyro,
                            unsigned int now_ms, float dt)
{
    float accel_sq = accel.x * accel.x + accel.y * accel.y + accel.z * accel.z;
    float gyro_sq = gyro.x * gyro.x + gyro.y * gyro.y + gyro.z * gyro.z;
    int landed = !runtime->motors_active && accel_sq > 0.81f * DRONE_GRAVITY_SQ &&
                 accel_sq < 1.21f * DRONE_GRAVITY_SQ && gyro_sq < DRONE_LANDED_GYRO_MAX * DRONE_LANDED_GYRO_MAX;
    if (!landed) {
        runtime->landed_valid = 0;
    } else if (!runtime->landed_valid) {
        runtime->landed_valid = 1;
        runtime->landed_since_ms = now_ms;
    } else if (now_ms - runtime->landed_since_ms >= DRONE_LANDED_DELAY_MS) {
        drone_gyro_bias_track(&runtime->calibration, gyro, drone_lpf_alpha(DRONE_GYRO_BIAS_CUTOFF_HZ, dt));
    }
}

/**
 * @brief 汇总 IMU、电池与 PWM 状态，更新解锁前置条件。
 *
 * @details
 * 关闭电池监测时不要求电池数据；开启时要求样本新鲜且通过保护判定。
 * 任一条件失效，drone_safety_set_health() 会撤销控制会话，等价于立即上锁。
 *
 * @param runtime 飞控状态。
 * @param now_ms 当前系统毫秒时间。
 */
static void update_health(drone_runtime_t *runtime, unsigned int now_ms)
{
    int battery_ready = !BOARD_BATTERY_MONITOR_ENABLED ||
                        (runtime->battery_seen && runtime->battery.ready &&
                         now_ms - runtime->last_battery_ms <= DRONE_BATTERY_TIMEOUT_MS);
    drone_safety_set_health(&runtime->safety, runtime->imu_ready, battery_ready, runtime->outputs_ready);
}

/**
 * @brief 初始化飞控运行时及其所有子模块。
 *
 * @param runtime 待初始化的飞控状态。
 */
void drone_runtime_init(drone_runtime_t *runtime)
{
    drone_runtime_t initial = { 0 };
    *runtime = initial;
    drone_safety_init(&runtime->safety);
    drone_battery_init(&runtime->battery);
    drone_controller_init(&runtime->controller);
    drone_estimator_init(&runtime->estimator);
    drone_imu_calibration_init(&runtime->calibration);
    drone_inversion_init(&runtime->inversion);
}

/**
 * @brief 设置 PWM 输出是否可用。
 *
 * @details 不可用时同时撤销健康标志，防止残留解锁状态继续输出。
 *
 * @param runtime 飞控状态。
 * @param ready 1 表示 PWM 可用。
 */
void drone_runtime_set_outputs(drone_runtime_t *runtime, int ready)
{
    runtime->outputs_ready = ready != 0;
    if (!runtime->outputs_ready) drone_safety_set_health(&runtime->safety, 0, 0, 0);
}

/**
 * @brief 提交一次电池采样并刷新健康状态。
 *
 * @param runtime 飞控状态。
 * @param voltage_mv 电池电压，单位 mV。
 * @param valid 采样是否有效。
 * @param now_ms 采样时间。
 */
void drone_runtime_update_battery(drone_runtime_t *runtime, int voltage_mv, int valid, unsigned int now_ms)
{
    runtime->battery_seen = 1;
    runtime->last_battery_ms = now_ms;
    (void)drone_battery_update(&runtime->battery, voltage_mv, valid, runtime->safety.armed, now_ms);
    update_health(runtime, now_ms);
}

/**
 * @brief 将新的控制挑战值提交给安全模块。
 *
 * @param runtime 飞控状态。
 * @param challenge 新的挑战值。
 * @param now_ms 签发时间。
 */
void drone_runtime_challenge(drone_runtime_t *runtime, unsigned int challenge, unsigned int now_ms)
{
    drone_safety_set_challenge(&runtime->safety, challenge, now_ms);
}

/**
 * @brief 处理一条遥控控制帧。
 *
 * @details 先刷新健康状态，再交给安全模块做时效、序号和范围校验。
 *
 * @param runtime 飞控状态。
 * @param frame 控制帧。
 * @param now_ms 接收时间。
 * @return 1 表示被接受，0 表示被拒绝。
 */
int drone_runtime_receive(drone_runtime_t *runtime, const drone_control_frame_t *frame, unsigned int now_ms)
{
    if (!runtime || !frame) return 0;
    update_health(runtime, now_ms);
    return drone_safety_accept(&runtime->safety, frame, now_ms);
}

/**
 * @brief 采样失步：清零估计与陀螺零偏，撤销健康状态。
 *
 * @param runtime 飞控状态。
 * @param now_ms 当前时间。
 * @param fault DRONE_IMU_FAULT_* 原因。
 */
static void lose_sync(drone_runtime_t *runtime, unsigned int now_ms, int fault)
{
    runtime->imu_ready = 0;
    runtime->imu_fault = fault;
    runtime->step_time_valid = 0;
    runtime->motors_active = 0;
    runtime->landed_valid = 0;
    drone_gyro_calibration_reset(&runtime->calibration);
    drone_estimator_reset(&runtime->estimator);
    update_health(runtime, now_ms);
}

/**
 * @brief 记录一次周期间隔统计。
 *
 * @param runtime 飞控状态。
 * @param elapsed 与上一周期的间隔，ms。
 */
static void record_interval(drone_runtime_t *runtime, unsigned int elapsed)
{
    if (runtime->timing_intervals != ~0u) {
        runtime->timing_total_ms += elapsed;
        ++runtime->timing_intervals;
    }
    if (elapsed > runtime->timing_max_ms) runtime->timing_max_ms = elapsed;
    if (elapsed >= 8u && runtime->timing_overruns != ~0u) ++runtime->timing_overruns;
    if (elapsed >= 100u && runtime->timing_invalid != ~0u) ++runtime->timing_invalid;
}

/**
 * @brief 处理一个 IMU 样本：校准、姿态估计、倒置与安全检查、控制与混控。
 *
 * @param runtime 飞控状态。
 * @param sample IMU 样本。
 * @param dt 样本间隔，秒。
 * @param now_ms 当前时间。
 * @param motors 四路电机输出。
 * @return 0 表示正常（含陀螺仍在校准），-1 表示控制器拒绝。
 */
static int process_sample(drone_runtime_t *runtime, const drone_imu_sample_t *sample, float dt,
                          unsigned int now_ms, float motors[DRONE_MOTOR_COUNT])
{
    drone_vector_t accel;
    drone_vector_t gyro;
    float up_z;
    int calibrated;
    drone_mixer_update(motors, 0, 0, 0, 0, 0);
    runtime->last_temperature_raw = sample->temperature;
    calibrated = drone_imu_process(&runtime->calibration, sample, &accel, &gyro) == 0;
    if (calibrated) {
        runtime->last_gyro = gyro;
        runtime->last_accel = accel;
        track_gyro_bias(runtime, accel, gyro, now_ms, dt);
    } else {
        runtime->landed_valid = 0;
    }
    if (!calibrated || drone_estimator_step(&runtime->estimator, gyro, accel, dt, runtime->motors_active) != 0) {
        runtime->imu_ready = 0;
        runtime->imu_fault = DRONE_IMU_FAULT_ESTIMATOR;
        runtime->motors_active = 0;
        update_health(runtime, now_ms);
        return 0;
    }
    up_z = 1.0f - 2.0f * (runtime->estimator.attitude.x * runtime->estimator.attitude.x +
                           runtime->estimator.attitude.y * runtime->estimator.attitude.y);
    runtime->imu_ready = drone_inversion_update(&runtime->inversion, up_z, runtime->safety.armed, now_ms) &&
                         (runtime->safety.armed || up_z > 0.0f);
    if (!runtime->imu_ready) runtime->imu_fault = DRONE_IMU_FAULT_INVERTED;
    update_health(runtime, now_ms);
    drone_safety_tick(&runtime->safety, now_ms);
    if (drone_controller_step(&runtime->controller, &runtime->estimator, &runtime->safety.frame,
                              runtime->safety.armed, dt, motors) != 0) {
        runtime->imu_ready = 0;
        runtime->imu_fault = DRONE_IMU_FAULT_CONTROLLER;
        runtime->motors_active = 0;
        update_health(runtime, now_ms);
        return -1;
    }
    runtime->motors_active = motors[0] > 0.0f || motors[1] > 0.0f || motors[2] > 0.0f || motors[3] > 0.0f;
    return 0;
}

/**
 * @brief 执行一次完整飞控周期。
 *
 * @details
 * 顺序为：IMU 校准与姿态估计、倒置检测、安全超时检查、姿态控制与混控。
 * 任何一步失败都会清零电机输出并令 imu_ready 归零，等价于禁止解锁。
 * 步进间隔必须在 (0, 100) ms 内，否则视为采样失步并重置估计器。
 *
 * @param runtime 飞控状态。
 * @param sample IMU 样本，传 NULL 表示本次无有效数据。
 * @param now_ms 当前系统毫秒时间。
 * @param motors 四路电机输出。
 * @return 0 表示正常，-1 表示本周期失败。
 */
int drone_runtime_step(drone_runtime_t *runtime, const drone_imu_sample_t *sample,
                       unsigned int now_ms, float motors[DRONE_MOTOR_COUNT])
{
    drone_vector_t accel;
    drone_vector_t gyro;
    unsigned int elapsed;
    if (!runtime || !motors) return -1;
    if (sample && runtime->step_time_valid && now_ms == runtime->last_step_ms) {
        if (runtime->timing_invalid != ~0u) ++runtime->timing_invalid;
        return 0;
    }
    drone_mixer_update(motors, 0, 0, 0, 0, 0);
    if (!sample) {
        lose_sync(runtime, now_ms, DRONE_IMU_FAULT_NO_SAMPLE);
        return -1;
    }
    runtime->last_temperature_raw = sample->temperature;
    if (!runtime->step_time_valid) {
        runtime->last_step_ms = now_ms;
        runtime->step_time_valid = 1;
        (void)drone_imu_process(&runtime->calibration, sample, &accel, &gyro);
        runtime->imu_ready = 0;
        update_health(runtime, now_ms);
        return 0;
    }
    elapsed = now_ms - runtime->last_step_ms;
    runtime->last_step_ms = now_ms;
    record_interval(runtime, elapsed);
    if (elapsed >= 100u) {
        lose_sync(runtime, now_ms, DRONE_IMU_FAULT_GAP);
        return -1;
    }
    return process_sample(runtime, sample, (float)elapsed / 1000.0f, now_ms, motors);
}

int drone_runtime_step_batch(drone_runtime_t *runtime, const drone_imu_sample_t *samples, unsigned int count,
                             unsigned int now_ms, float motors[DRONE_MOTOR_COUNT])
{
    unsigned int elapsed;
    unsigned int index;
    int result = 0;
    if (!runtime || !motors || (count && !samples)) return -1;
    if (!runtime->step_time_valid) {
        drone_mixer_update(motors, 0, 0, 0, 0, 0);
        runtime->last_step_ms = now_ms;
        runtime->step_time_valid = 1;
        runtime->imu_ready = 0;
        update_health(runtime, now_ms);
        return 0;
    }
    elapsed = now_ms - runtime->last_step_ms;
    runtime->last_step_ms = now_ms;
    if (elapsed) record_interval(runtime, elapsed);
    if (elapsed >= 100u) {
        drone_mixer_update(motors, 0, 0, 0, 0, 0);
        lose_sync(runtime, now_ms, DRONE_IMU_FAULT_GAP);
        return -1;
    }
    if (!count) {
        drone_safety_tick(&runtime->safety, now_ms);
        if (!runtime->safety.armed) drone_mixer_update(motors, 0, 0, 0, 0, 0);
        return 0;
    }
    for (index = 0; index < count; ++index)
        if (process_sample(runtime, &samples[index], DRONE_IMU_SAMPLE_DT_S, now_ms, motors) != 0) result = -1;
    if (runtime->imu_samples != ~0u) runtime->imu_samples += count;
    return result;
}