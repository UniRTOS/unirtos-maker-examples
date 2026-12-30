/**
 * @file app_main.c
 * @brief 飞控应用入口：硬件初始化、命令处理与主控制循环。
 *
 * @details
 * 任务按优先级分层（SDK 档位：HIGH 25 / ABOVE_NORMAL 16 / NORMAL 12 / BELOW_NORMAL 8）：
 *   - drone_flight（ABOVE_NORMAL）：启动初始化后以 5 ms 绝对节拍运行控制循环，
 *     高于 MQTT/网络任务（NORMAL），不占用系统保留的 HIGH/REALTIME；
 *   - drone_link / MQTT（NORMAL）：云端收发，经队列与飞控交互；
 *   - drone_diag（BELOW_NORMAL）：UART 命令与日志输出，见 diag/diag.c；
 *   - drone_battery（BELOW_NORMAL）：按需创建，周期采集电池电压。
 *
 * 主循环的固定顺序是「命令 → 电池 → 云端事件 → IMU → 台架测试 → PWM 输出
 * → 状态上报 → 日志」。飞控任务不直接读写 UART。任何硬件环节失效都会把对应能力
 * 标记为不可用并撤销控制会话，而不是尝试带故障继续飞行。
 */

#include "drivers/imu_spi.h"
#include "drivers/board_io.h"
#include "drivers/battery_adc.h"
#include "drivers/calibration_uart.h"
#include "drivers/cal_store.h"
#include "drivers/motors.h"
#include "flight/runtime.h"
#include "flight/tuning.h"
#include "diag/diag.h"
#include "cloud/remote_link.h"
#include "board_config.h"
#include "drone_log.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"
#include "unirtos_app_init_registry.h"

#define DRONE_FLIGHT_STACK_SIZE 8192
#define DRONE_FLIGHT_PRIORITY QOSA_PRIORITY_ABOVE_NORMAL
#define DRONE_BATTERY_STACK_SIZE 2048
#define DRONE_IMU_POLL_MS 5u
#define DRONE_IMU_RETRY_MS 1000u
/* Read back MPU config every 20 cycles (100 ms) to catch a brown-out reset (FS back to 250 dps / 2 g). */
#define DRONE_IMU_CONFIG_CHECK_CYCLES 20u
#define DRONE_IMU_FIFO_BATCH 16u
#define DRONE_BATTERY_POLL_MS 500u
#define DRONE_BATTERY_STATUS_TIMEOUT_MS 1500u
#define DRONE_STATUS_PERIOD_MS 200u
#define DRONE_LOG_FULL_PERIOD_MS 10u
#define DRONE_LOG_CONTROL_PERIOD_MS 50u
#define DRONE_ACCEL_FACE_SETTLE_MS 5000u
#define DRONE_ACCEL_FACE_SAMPLES 300u
#define DRONE_ACCEL_FACE_STABILITY_COUNTS 1000

static qosa_task_t flight_handle = QOSA_NULL;
static qosa_task_t battery_handle = QOSA_NULL;
static qosa_msgq_t battery_queue = QOSA_NULL;
static unsigned int log_mode;
static drone_debug_session_t debug_session;

typedef struct {
    int voltage_mv;
    int valid;
    unsigned int sampled_ms;
} battery_reading_t;

/**
 * @brief 通过串口引导用户完成六面加速度计校准。
 *
 * @details
 * 依次提示六个姿态（水平、机头朝上、机头朝下、右侧朝下、左侧朝下、倒置），
 * 每个姿态等待 DRONE_ACCEL_FACE_SETTLE_MS（5 秒）让手离开机身，再连续采样
 * DRONE_ACCEL_FACE_SAMPLES（300）次求平均。采样期间任一轴的最大最小值差
 * 超过 DRONE_ACCEL_FACE_STABILITY_COUNTS 即判为抖动并中止，避免把晃动
 * 误当作重力方向。每个姿态通过 drone_accel_calibration_add_face() 校验后
 * 累积极值，最后交给 drone_accel_calibration_finish() 求偏置与比例。
 *
 * @param imu 已打开的 IMU 驱动。不能为空。
 * @param calibration 输出加速度偏置与比例。不能为空。
 * @return 0 表示六面全部通过；-1 表示串口、读取、抖动或方向校验失败。
 * @note 全程必须拆除桨叶，并确保飞控处于上锁状态。
 */
static int calibrate_accelerometer(drone_imu_t *imu, drone_imu_calibration_t *calibration)
{
    static const drone_accel_face_e faces[] = {
        DRONE_ACCEL_FACE_Z_POS, DRONE_ACCEL_FACE_X_POS, DRONE_ACCEL_FACE_X_NEG,
        DRONE_ACCEL_FACE_Y_POS, DRONE_ACCEL_FACE_Y_NEG, DRONE_ACCEL_FACE_Z_NEG
    };
    static const char *instructions[] = {
        "[drone][imu][cal] 1/6: 水平放置，底面朝下；保持静止，5秒后采样。\r\n",
        "[drone][imu][cal] 2/6: 机头朝上，尾部朝下；保持静止，5秒后采样。\r\n",
        "[drone][imu][cal] 3/6: 机头朝下，尾部朝上；保持静止，5秒后采样。\r\n",
        "[drone][imu][cal] 4/6: 右侧朝下，左侧机臂朝上；保持静止，5秒后采样。\r\n",
        "[drone][imu][cal] 5/6: 左侧朝下，右侧机臂朝上；保持静止，5秒后采样。\r\n",
        "[drone][imu][cal] 6/6: 倒置放置，顶部朝下；保持静止，5秒后采样。\r\n"
    };
    drone_accel_calibration_t accel_calibration;
    unsigned int face;
#if BOARD_CALIBRATION_UART_ENABLED
    if (drone_calibration_uart_init() != 0) {
        CAR_LOGE("[imu][cal] UART1 init failed");
        return -1;
    }
#endif
    drone_accel_calibration_init(&accel_calibration);
    for (face = 0; face < sizeof(faces) / sizeof(faces[0]); ++face) {
        long sum_x = 0;
        long sum_y = 0;
        long sum_z = 0;
        int min_x = 32767, min_y = 32767, min_z = 32767;
        int max_x = -32768, max_y = -32768, max_z = -32768;
        unsigned int sample_index;
        drone_imu_sample_t average = { 0 };
        drone_vector_t body_accel;
        drone_diag_text(instructions[face]);
        CAR_LOGI("[imu][cal] face %u/6: %s; keep still", face + 1u, instructions[face]);
        qosa_task_sleep_ms(DRONE_ACCEL_FACE_SETTLE_MS);
        for (sample_index = 0; sample_index < DRONE_ACCEL_FACE_SAMPLES; ++sample_index) {
            drone_imu_sample_t sample;
            if (drone_imu_read(imu, &sample) != 0) {
                drone_diag_text("[drone][imu][cal] IMU read failed; calibration aborted.\r\n");
                return -1;
            }
            sum_x += sample.accel_x;
            sum_y += sample.accel_y;
            sum_z += sample.accel_z;
            if (sample.accel_x < min_x) min_x = sample.accel_x;
            if (sample.accel_x > max_x) max_x = sample.accel_x;
            if (sample.accel_y < min_y) min_y = sample.accel_y;
            if (sample.accel_y > max_y) max_y = sample.accel_y;
            if (sample.accel_z < min_z) min_z = sample.accel_z;
            if (sample.accel_z > max_z) max_z = sample.accel_z;
            qosa_task_sleep_ms(DRONE_IMU_POLL_MS);
        }
        if (max_x - min_x > DRONE_ACCEL_FACE_STABILITY_COUNTS ||
            max_y - min_y > DRONE_ACCEL_FACE_STABILITY_COUNTS ||
            max_z - min_z > DRONE_ACCEL_FACE_STABILITY_COUNTS) {
            drone_diag_text("[drone][imu][cal] Movement detected; calibration aborted.\r\n");
            CAR_LOGE("[imu][cal] face %u moved during sampling", face + 1u);
            return -1;
        }
        average.accel_x = (short)(sum_x / (long)DRONE_ACCEL_FACE_SAMPLES);
        average.accel_y = (short)(sum_y / (long)DRONE_ACCEL_FACE_SAMPLES);
        average.accel_z = (short)(sum_z / (long)DRONE_ACCEL_FACE_SAMPLES);
        if (drone_imu_accel_to_body(&average, &body_accel) != 0 ||
            drone_accel_calibration_add_face(&accel_calibration, faces[face], body_accel) != 0) {
            drone_diag_text("[drone][imu][cal] Invalid gravity direction/magnitude; calibration aborted.\r\n");
            CAR_LOGE("[imu][cal] face %u has invalid gravity direction or magnitude", face + 1u);
            return -1;
        }
        drone_diag_text("[drone][imu][cal] Face accepted.\r\n");
        CAR_LOGI("[imu][cal] face %u/6 accepted", face + 1u);
    }
    if (drone_accel_calibration_finish(&accel_calibration, calibration) != 0) {
        drone_diag_text("[drone][imu][cal] Invalid scale range; calibration aborted.\r\n");
        CAR_LOGE("[imu][cal] six-face scale range invalid");
        return -1;
    }
    drone_diag_text("[drone][imu][cal] Six-face calibration complete.\r\n");
    CAR_LOGI("[imu][cal] six-face calibration complete");
    if (drone_cal_store_save(calibration) == 0) {
        drone_diag_text("[drone][imu][cal] Saved to NV; next boot skips six-face calibration.\r\n");
    } else {
        drone_diag_text("[drone][imu][cal] NV save failed; calibration valid until reboot.\r\n");
        CAR_LOGW("[imu][cal] NV save failed");
    }
    return 0;
}

/**
 * @brief 采集 PS 所需的状态快照并投递给诊断任务。
 *
 * @details 换算欧拉角与格式化放在诊断任务里做，飞控任务只拷贝数值。
 *
 * @param runtime 当前飞控状态。
 * @param imu 当前 IMU 状态。
 */
static void post_pose(const drone_runtime_t *runtime, const drone_imu_t *imu)
{
    drone_diag_pose_t pose;
    const drone_imu_calibration_t *cal = &runtime->calibration;
    pose.quat[0] = runtime->estimator.attitude.w;
    pose.quat[1] = runtime->estimator.attitude.x;
    pose.quat[2] = runtime->estimator.attitude.y;
    pose.quat[3] = runtime->estimator.attitude.z;
    pose.accel_bias[0] = cal->accel_bias.x;
    pose.accel_bias[1] = cal->accel_bias.y;
    pose.accel_bias[2] = cal->accel_bias.z;
    pose.accel_scale[0] = cal->accel_scale.x;
    pose.accel_scale[1] = cal->accel_scale.y;
    pose.accel_scale[2] = cal->accel_scale.z;
    pose.gyro_bias[0] = cal->bias.x;
    pose.gyro_bias[1] = cal->bias.y;
    pose.gyro_bias[2] = cal->bias.z;
    pose.imu_ready = imu->ready;
    pose.accel_ready = cal->accel_ready;
    pose.gyro_ready = cal->ready;
    pose.who_am_i = imu->who_am_i;
    pose.timing_intervals = runtime->timing_intervals;
    pose.timing_avg_us = runtime->timing_intervals ?
        (unsigned int)(runtime->timing_total_ms * 1000u / runtime->timing_intervals) : 0u;
    pose.timing_max_ms = runtime->timing_max_ms;
    pose.timing_overruns = runtime->timing_overruns;
    pose.timing_invalid = runtime->timing_invalid;
    /* MPU6500: T(degC) = raw / 333.87 + 21 */
    pose.temperature_c10 = (int)((float)runtime->last_temperature_raw / 33.387f) + 210;
    pose.link_frames = runtime->safety.frame_count;
    pose.link_gap_max_ms = runtime->safety.frame_gap_max_ms;
    pose.link_gaps_over_2s = runtime->safety.frame_gaps_over_2s;
    pose.disarm_count = runtime->safety.disarm_count;
    pose.disarm_reason = (int)runtime->safety.disarm_reason;
    pose.imu_fault = runtime->imu_fault;
    pose.imu_spi_errors = imu->read_fail_spi;
    pose.imu_zero_reads = imu->read_fail_zero;
    pose.imu_config_lost = imu->config_lost;
    pose.imu_fifo_overflows = imu->fifo_overflows;
    pose.imu_samples = runtime->imu_samples;
    drone_diag_pose(&pose);
}

/**
 * @brief 投递全部调参参数的当前值。
 *
 * @param runtime 飞控状态。
 */
static void post_params(const drone_runtime_t *runtime)
{
    float values[DRONE_DIAG_PARAM_MAX];
    unsigned int count = drone_tuning_count();
    unsigned int index;
    if (count > DRONE_DIAG_PARAM_MAX) count = DRONE_DIAG_PARAM_MAX;
    for (index = 0; index < count; ++index)
        if (drone_tuning_get(runtime, index, &values[index]) != 0) values[index] = 0.0f;
    drone_diag_params(values, count);
}

/**
 * @brief 把浮点数按比例缩放并限幅到 short。
 *
 * @param value 原始值。
 * @param scale 缩放系数。
 * @return 限幅后的整数。
 */
static short to_short(float value, float scale)
{
    float scaled = value * scale;
    if (!(scaled > -32767.0f)) return -32767;
    if (scaled > 32767.0f) return 32767;
    return (short)scaled;
}

/**
 * @brief 按 LOG 模式向环形缓冲写入一条记录。
 *
 * @details
 * 模式 1 每 10 ms 一条完整记录（约 8 KB/s，接近 115200 baud 上限）；模式 2 每个
 * 新 IMU 样本一条仅含陀螺仪的短记录，用于拿控制环实际看到的振动谱。
 * 缓冲满时丢弃并计数，不影响控制环。
 *
 * @param runtime 飞控状态。
 * @param motors 本周期电机输出。
 * @param now 当前系统毫秒时间。
 * @param new_sample 本周期是否处理了新的 IMU 样本。
 * @param last_log_ms 上次写入时间，输入输出。
 */
static void push_log(const drone_runtime_t *runtime, const float motors[DRONE_MOTOR_COUNT],
                     unsigned int now, int new_sample, unsigned int *last_log_ms)
{
    unsigned int elapsed = now - *last_log_ms;
    unsigned int index;
    if (log_mode == 0u || !new_sample) return;
    if (log_mode == 1u && elapsed < DRONE_LOG_FULL_PERIOD_MS) return;
    if (log_mode == 3u && elapsed < DRONE_LOG_CONTROL_PERIOD_MS) return;
    drone_log_record_t record = { 0 };
    record.t_ms = now;
    record.dt_ms = (unsigned char)(elapsed > 255u ? 255u : elapsed);
    record.flags = (unsigned char)((runtime->safety.armed ? 0x01u : 0u) | (runtime->imu_ready ? 0x02u : 0u) |
                                   (log_mode == 2u ? 0x04u : 0u) | (log_mode == 3u ? 0x08u : 0u));
    record.gyro[0] = to_short(runtime->last_gyro.x, 1000.0f);
    record.gyro[1] = to_short(runtime->last_gyro.y, 1000.0f);
    record.gyro[2] = to_short(runtime->last_gyro.z, 1000.0f);
    record.rates[0] = to_short(runtime->estimator.rates.x, 1000.0f);
    record.rates[1] = to_short(runtime->estimator.rates.y, 1000.0f);
    record.rates[2] = to_short(runtime->estimator.rates.z, 1000.0f);
    record.quat[0] = to_short(runtime->estimator.attitude.w, 10000.0f);
    record.quat[1] = to_short(runtime->estimator.attitude.x, 10000.0f);
    record.quat[2] = to_short(runtime->estimator.attitude.y, 10000.0f);
    record.quat[3] = to_short(runtime->estimator.attitude.z, 10000.0f);
    record.command[0] = to_short(runtime->safety.frame.roll, 1000.0f);
    record.command[1] = to_short(runtime->safety.frame.pitch, 1000.0f);
    record.command[2] = to_short(runtime->safety.frame.throttle, 1000.0f);
    for (index = 0; index < DRONE_MOTOR_COUNT; ++index)
        record.motors[index] = (unsigned short)to_short(motors[index], 1000.0f);
    if (log_mode == 3u)
        drone_controller_snapshot(&runtime->controller, &runtime->safety.frame,
                                  runtime->safety.armed && runtime->imu_ready && runtime->outputs_ready &&
                                  !drone_motors_test_all_active(), &record.snapshot);
    (void)drone_log_ring_push(drone_diag_log_ring(), &record);
    *last_log_ms = now;
}

/**
 * @brief 处理诊断任务转交的校准、查询、调参、日志和拆桨电机测试命令。
 *
 * @details
 * 单次调用最多处理 4 条命令，避免命令洪水占满主循环。处理顺序体现了安全
 * 优先级：PS/PG/LOG 只读或仅改日志，任何时候都可用；四路台架测试进行中时
 * 拒绝其它命令；PV 仅在上锁时生效；CA 会先撤销控制会话并清零输出；任何电机
 * 测试都要求已上锁、PWM 可用，MALL 还额外要求 IMU 就绪，以便异常时能立刻停机。
 *
 * @param runtime 飞控状态，含安全模块与校准数据。
 * @param imu IMU 驱动状态。
 * @param imu_calibration_failed 校准失败标记，失败后阻止自动重试。
 * @param motors_available PWM 输出是否可用。
 * @param now 当前系统毫秒时间。
 * @param motors 四路电机输出缓冲区，用于写入清零值。
 */
static void discard_remote_session(drone_runtime_t *runtime)
{
    drone_link_event_t discarded;
    drone_safety_disconnect(&runtime->safety);
    debug_session.challenge[0] = debug_session.challenge[1] = 0;
    while (drone_link_poll(&discarded)) { }
}

static void process_request(drone_runtime_t *runtime, drone_imu_t *imu,
                             int *imu_calibration_failed, int motors_available,
                             unsigned int now, float motors[DRONE_MOTOR_COUNT],
                             const drone_uart_request_t *input)
{
    drone_uart_request_t request = *input;
    do {
        drone_uart_command_e command = request.command;
        unsigned int motor_index;
        if (command == DRONE_UART_COMMAND_PRINT_STATUS) {
            post_pose(runtime, imu);
            continue;
        }
        if (command == DRONE_UART_COMMAND_PRINT_PARAMS) {
            post_params(runtime);
            continue;
        }
        if (command == DRONE_UART_COMMAND_LOG) {
            static const char *headers[] = {
                "LOG 0: off\r\n",
                "LOG 1: L,t_ms,gx,gy,gz,rx,ry,rz(mrad/s),roll,pitch(cdeg),cmd_r,cmd_p,cmd_t,m_rl,m_rr,m_fr,m_fl(permille),dt_ms,flags\r\n",
                "LOG 2: G,t_ms,gx,gy,gz(mrad/s), one line per 5 ms cycle (last 1 kHz sample)\r\n",
                "LOG 3: L/P/M at 20 Hz, matching t_ms; P and M values in permille\r\n"
            };
            log_mode = (unsigned int)request.value;
            if (log_mode > 3u) log_mode = 0u;
            drone_diag_text(headers[log_mode]);
            continue;
        }
        if (drone_motors_test_all_active()) {
            drone_diag_text("Motor test active; command rejected.\r\n");
            continue;
        }
        if (command == DRONE_UART_COMMAND_SET_PARAM) {
            int index = drone_tuning_find(request.name);
            float value = 0.0f;
            int code = index < 0 ? DRONE_TUNING_UNKNOWN : drone_tuning_set(runtime, (unsigned int)index, request.value);
            if (index >= 0) (void)drone_tuning_get(runtime, (unsigned int)index, &value);
            drone_diag_param_result(index, code, value);
            continue;
        }
        if (command == DRONE_UART_COMMAND_CALIBRATE) {
            drone_diag_console_clear();
            if (!imu->ready) {
                if (drone_imu_spi_open(imu) != 0) {
                    drone_diag_text("CA failed: IMU cannot be initialized.\r\n");
                    continue;
                }
            }
            drone_safety_disconnect(&runtime->safety);
            drone_imu_calibration_init(&runtime->calibration);
            *imu_calibration_failed = 0;
            (void)drone_runtime_step(runtime, QOSA_NULL, now, motors);
            if (motors_available) (void)drone_motors_write(motors);
            drone_diag_text("CA started; outputs locked. Remove propellers.\r\n");
            if (calibrate_accelerometer(imu, &runtime->calibration) != 0) {
                *imu_calibration_failed = 1;
                drone_imu_spi_close(imu);
                drone_diag_text("CA failed; send CA to retry.\r\n");
            } else {
                *imu_calibration_failed = 0;
                runtime->step_time_valid = 0;
                drone_estimator_reset(&runtime->estimator);
                drone_diag_text("CA complete; gyro bias calibration follows.\r\n");
            }
            discard_remote_session(runtime);
            continue;
        }
        if (runtime->safety.armed) {
            drone_diag_text("Motor test rejected: disarm first.\r\n");
            continue;
        }
        if (!motors_available) {
            drone_diag_text("Motor test rejected: PWM outputs unavailable.\r\n");
            continue;
        }
        if (command == DRONE_UART_COMMAND_TEST_ALL) {
            if (!imu->ready || !runtime->imu_ready) {
                drone_diag_text("Motor test rejected: IMU not ready.\r\n");
                continue;
            }
            drone_safety_disconnect(&runtime->safety);
            drone_mixer_update(motors, 0, 0, 0, 0, 0);
            if (drone_motors_test_all_start(qosa_get_system_tick_cnt()) != 0)
                drone_diag_text("Motor test failed; outputs disabled.\r\n");
            else
                drone_diag_text("MALL started: full output for 2 seconds. REMOVE PROPELLERS.\r\n");
            continue;
        }
        switch (command) {
        case DRONE_UART_COMMAND_TEST_MFL: motor_index = DRONE_MOTOR_FL; break;
        case DRONE_UART_COMMAND_TEST_MFR: motor_index = DRONE_MOTOR_FR; break;
        case DRONE_UART_COMMAND_TEST_MRL: motor_index = DRONE_MOTOR_RL; break;
        case DRONE_UART_COMMAND_TEST_MRR: motor_index = DRONE_MOTOR_RR; break;
        default: continue;
        }
        drone_safety_disconnect(&runtime->safety);
        (void)drone_mixer_update(motors, 0, 0, 0, 0, 0);
        if (drone_motors_test_single(motor_index) != 0) {
            (void)drone_motors_write(motors);
            drone_diag_text("Motor test failed; output set to zero.\r\n");
        } else {
            drone_diag_text("Motor test complete; output set to zero.\r\n");
        }
        discard_remote_session(runtime);
    } while (0);
}

static void process_requests(drone_runtime_t *runtime, drone_imu_t *imu,
                             int *imu_calibration_failed, int motors_available,
                             unsigned int now, float motors[DRONE_MOTOR_COUNT])
{
    drone_uart_request_t request;
    unsigned int count = 0;
    (void)now;
    while (count++ < 4u && drone_diag_poll_request(&request)) {
        process_request(runtime, imu, imu_calibration_failed, motors_available,
                         qosa_get_system_tick_cnt(), motors, &request);
    }
}

/**
 * @brief 周期采集电池电压并投递给飞控主任务。
 *
 * @details
 * 每 DRONE_BATTERY_POLL_MS（500 ms）读取一次 ADC，把结果连同采样时刻打包后
 * 以非阻塞方式投递到队列。队列满时直接丢弃本次样本，由主任务继续使用上一
 * 份数据并按新鲜度判定，不做阻塞等待。
 *
 * @param context 任务参数，当前未使用。
 */
static void battery_task(void *context)
{
    (void)context;
    for (;;) {
        battery_reading_t reading = { 0 };
        reading.valid = drone_battery_adc_read_mv(&reading.voltage_mv) == 0;
        reading.sampled_ms = qosa_get_system_tick_cnt();
        (void)qosa_msgq_release(battery_queue, sizeof(reading), (qosa_uint8_t *)&reading, QOSA_NO_WAIT);
        qosa_task_sleep_ms(DRONE_BATTERY_POLL_MS);
    }
}

/**
 * @brief 初始化硬件与云端，然后运行飞控主循环。
 *
 * @details
 * 启动阶段依次完成：延时等待系统稳定、初始化飞控运行时、配置 IO 电压域、
 * 打开串口并启动诊断任务、按需创建电池任务、启动云链路、在安全检查全部通过时
 * 打开 PWM。主循环按 5 ms 绝对节拍运行，顺序为：命令请求 → 电池样本 → 云端事件 →
 * IMU 读取与姿态解算 → 台架测试计时 → PWM 输出 → 状态上报 → 日志。某轮超时后
 * 直接以当前时间重新对齐，不连续补帧，且每轮至少让出 1 ms。
 *
 * 任一硬件环节失败都会把对应能力标记为不可用并撤销控制会话：IMU 读失败会
 * 关闭 SPI，PWM 写入失败会关闭通道，MALL 停止失败会直接锁死飞行。IMU 初始化
 * 失败后按 DRONE_IMU_RETRY_MS（1 秒）重试，但六面校准失败不再自动重试，
 * 必须重新发送 CA 命令。
 *
 * @param context 任务参数，当前未使用。
 * @note 台架模式下没有独立硬件看门狗，必须拆桨并保持人在现场。
 */
static void flight_task(void *context)
{
    qosa_task_sleep_ms(5000); // Give some time for system to stabilize before initializing IMU
    drone_imu_t imu = { 0 };
    static drone_runtime_t runtime;
    battery_reading_t reading = { 0 };
    float motors[DRONE_MOTOR_COUNT] = { 0 };
    unsigned int last_imu_attempt = 0;
    unsigned int last_status = 0;
    unsigned int last_log = 0;
    unsigned int next_tick;
    int imu_attempted = 0;
    int imu_calibration_failed = 0;
    int motors_available = 0;
    int was_armed = 0;
    int was_descending = 0;
    unsigned int imu_checks = 0;
    unsigned int fifo_count = 0;
    static drone_imu_sample_t fifo_samples[DRONE_IMU_FIFO_BATCH];
    int io_ready;
    (void)context;

    drone_runtime_init(&runtime);
    io_ready = drone_board_io_init() == 0;
    if (!io_ready) CAR_LOGE("[boot] IO voltage not configured or unavailable; hardware locked");
#if BOARD_CALIBRATION_UART_ENABLED
    if (drone_calibration_uart_init() != 0) CAR_LOGW("[uart] UART1 command channel unavailable");
#endif
    if (drone_diag_start() == 0)
        drone_diag_text("[drone] Commands: CA PS PG PV LOG MFL MFR MRL MRR\r\n");
    else
        CAR_LOGW("[diag] diagnostic task unavailable");
    if (drone_cal_store_load(&runtime.calibration) == 0) {
        drone_diag_text("[drone][imu][cal] Six-face calibration loaded from NV; send CA to redo.\r\n");
        CAR_LOGI("[imu][cal] six-face calibration loaded from NV");
    } else {
        CAR_LOGI("[imu][cal] no valid NV calibration; six-face calibration required");
    }
    CAR_LOGI("[boot] flight arm=%d motor output=%d battery adc=%d", BOARD_FLIGHT_ARM_ENABLED,
             BOARD_MOTOR_OUTPUT_ENABLED, BOARD_BATTERY_ADC_CHANNEL);
    if (!BOARD_BATTERY_MONITOR_ENABLED) CAR_LOGW("[boot] battery monitoring disabled");
    if (BOARD_BENCH_TEST_WITHOUT_WATCHDOG && !BOARD_HARDWARE_WATCHDOG_VERIFIED)
        CAR_LOGW("[boot] bench mode: independent motor watchdog is not verified");
    if (BOARD_BATTERY_MONITOR_ENABLED &&
        (qosa_msgq_create(&battery_queue, sizeof(battery_reading_t), 1) != QOSA_OK ||
         qosa_task_create(&battery_handle, DRONE_BATTERY_STACK_SIZE, QOSA_PRIORITY_BELOW_NORMAL,
                          "drone_battery", battery_task, QOSA_NULL) != QOSA_OK)) {
        CAR_LOGE("[boot] battery task unavailable; flight locked");
    }
    if (drone_link_start() != 0) {
        CAR_LOGW("[boot] cloud unavailable or not configured");
    }
    if (BOARD_MOTOR_OUTPUT_ENABLED && BOARD_FLIGHT_ARM_ENABLED && io_ready &&
        (BOARD_HARDWARE_WATCHDOG_VERIFIED || BOARD_BENCH_TEST_WITHOUT_WATCHDOG) &&
        (!BOARD_BATTERY_MONITOR_ENABLED || BOARD_BATTERY_ADC_CHANNEL >= 0)) {
        motors_available = drone_motors_open() == 0;
        if (!motors_available) CAR_LOGE("[boot] PWM unavailable; flight locked");
    }
    drone_runtime_set_outputs(&runtime, motors_available);
    next_tick = qosa_get_system_tick_cnt();
    for (;;) {
        unsigned int now = qosa_get_system_tick_cnt();
        unsigned int events = 0;
        int new_sample = 0;
        int wait;
        drone_link_event_t event;
        process_requests(&runtime, &imu, &imu_calibration_failed, motors_available, now, motors);
        now = qosa_get_system_tick_cnt();
        while (battery_queue && qosa_msgq_wait(battery_queue, (qosa_uint8_t *)&reading, sizeof(reading), QOSA_NO_WAIT) == QOSA_OK) {
            drone_runtime_update_battery(&runtime, reading.voltage_mv, reading.valid, reading.sampled_ms);
        }
        while (events++ < 16u && drone_link_poll(&event)) {
            if (drone_motors_test_all_active()) {
                if (event.type == DRONE_LINK_DISCONNECTED ||
                    (event.type == DRONE_LINK_CONTROL &&
                     (event.frame.action == DRONE_CONTROL_DISARM || event.frame.action == DRONE_CONTROL_EMERGENCY_STOP))) {
                    if (drone_motors_test_all_stop() != 0) {
                        motors_available = 0;
                        drone_runtime_set_outputs(&runtime, 0);
                    }
                    drone_diag_text("MALL stopped.\r\n");
                }
                drone_safety_disconnect(&runtime.safety);
                continue;
            }
            if (event.type == DRONE_LINK_CHALLENGE) {
                drone_runtime_challenge(&runtime, event.challenge, event.issued_ms);
                drone_debug_set_challenge(&debug_session, event.challenge, event.issued_ms);
            } else if (event.type == DRONE_LINK_DEBUG) {
                drone_uart_request_t request;
                drone_diag_console_enable();
                if (now - event.issued_ms > 1500u ||
                    !drone_debug_accept(&debug_session, &event.debug, now, runtime.safety.armed)) {
                    drone_diag_text("WEB rejected: disarm first, use a fresh challenge and wait 2 seconds.\r\n");
                    continue;
                }
                if (drone_calibration_parse_command(event.debug.command, &request) != 0 ||
                    request.command == DRONE_UART_COMMAND_TEST_ALL) {
                    drone_diag_text("WEB commands: PS PG PV <name> <value> LOG <0|1|2|3> CA MFL MFR MRL MRR\r\n");
                    continue;
                }
                if (request.command != DRONE_UART_COMMAND_CALIBRATE)
                    drone_diag_text("WEB accepted; executing command.\r\n");
                process_request(&runtime, &imu, &imu_calibration_failed, motors_available, now, motors, &request);
                now = qosa_get_system_tick_cnt();
            } else if (event.type == DRONE_LINK_CONTROL)
                (void)drone_runtime_receive(&runtime, &event.frame, now);
            else if (event.type == DRONE_LINK_DISCONNECTED) {
                debug_session.challenge[0] = debug_session.challenge[1] = 0;
                drone_safety_link_lost(&runtime.safety, now);
            }
        }
        if (!imu.ready) {
            (void)drone_runtime_step(&runtime, QOSA_NULL, now, motors);
            if (io_ready && !imu_calibration_failed && (!imu_attempted || now - last_imu_attempt >= DRONE_IMU_RETRY_MS)) {
                imu_attempted = 1;
                last_imu_attempt = now;
                int imu_result = drone_imu_spi_open(&imu);
                if (imu_result != 0) {
                    CAR_LOGW("[imu] SPI initialization failed");
                    CAR_LOGW("[imu] detail stage=%d api=0x%08x pin=%d reg=0x%02x who=0x%02x",
                             imu_result, (unsigned int)imu.platform_error, imu.failed_pin,
                             (unsigned int)imu.failed_register, (unsigned int)imu.who_am_i);
                } else if (!runtime.calibration.accel_ready &&
                           calibrate_accelerometer(&imu, &runtime.calibration) != 0) {
                    imu_calibration_failed = 1;
                    drone_imu_spi_close(&imu);
                    CAR_LOGE("[imu][cal] failed; flight locked, reboot to retry");
                } else CAR_LOGI("[imu] SPI sensor ready; calibrating gyro");
            }
        } else if (drone_imu_read_fifo(&imu, fifo_samples, DRONE_IMU_FIFO_BATCH, &fifo_count) != 0 ||
                   (++imu_checks % DRONE_IMU_CONFIG_CHECK_CYCLES == 0u && drone_imu_check_config(&imu) != 0)) {
            if (drone_motors_test_all_active()) (void)drone_motors_test_all_stop();
            drone_imu_spi_close(&imu);
            CAR_LOGE("[imu] sample/config failed spi=%u zero=%u cfg=%u reg=0x%02x err=%d", imu.read_fail_spi,
                     imu.read_fail_zero, imu.config_lost, (unsigned int)imu.failed_register, imu.platform_error);
            drone_diag_imu_fail(now, imu.read_fail_spi, imu.read_fail_zero, imu.config_lost,
                                imu.failed_register, imu.platform_error);
            /* Outputs stay open at zero duty: the IMU fault already disarms, and PWM must be usable after recovery. */
            (void)drone_runtime_step(&runtime, QOSA_NULL, now, motors);
        } else {
            (void)drone_runtime_step_batch(&runtime, fifo_samples, fifo_count, now, motors);
            new_sample = fifo_count != 0u;
        }
        if (drone_motors_test_all_active() && !runtime.imu_ready) (void)drone_motors_test_all_stop();
        {
            int test_result = drone_motors_test_all_tick(qosa_get_system_tick_cnt());
            if (test_result > 0) drone_diag_text("MALL complete; outputs set to zero.\r\n");
            if (test_result < 0) {
                motors_available = 0;
                drone_runtime_set_outputs(&runtime, 0);
                CAR_LOGE("[motor] MALL stop failed; flight locked");
            }
        }
        if (motors_available && !drone_motors_test_all_active() && drone_motors_write(motors) != 0) {
            drone_motors_close();
            motors_available = 0;
            drone_runtime_set_outputs(&runtime, 0);
            CAR_LOGE("[motor] PWM write failed; flight locked");
        }
        if (now - last_status >= DRONE_STATUS_PERIOD_MS) {
            int battery_fresh = reading.valid && now - reading.sampled_ms <= DRONE_BATTERY_STATUS_TIMEOUT_MS;
            drone_link_status_t status = { reading.voltage_mv, battery_fresh, runtime.safety.armed,
                                           runtime.imu_ready, motors_available, now };
            drone_link_report(&status);
            last_status = now;
        }
        push_log(&runtime, motors, now, new_sample, &last_log);
        if (runtime.safety.armed != was_armed) {
            was_armed = runtime.safety.armed;
            drone_diag_arm_event(now, was_armed, (int)runtime.safety.disarm_reason, runtime.imu_fault);
        }
        if (runtime.safety.descending != was_descending) {
            was_descending = runtime.safety.descending;
            if (was_descending) drone_diag_arm_event(now, 2, (int)runtime.safety.descend_reason, runtime.imu_fault);
        }
        /* Absolute schedule: a late cycle realigns instead of bursting, and always yields >= 1 ms. */
        next_tick += DRONE_IMU_POLL_MS;
        wait = (int)(next_tick - qosa_get_system_tick_cnt());
        if (wait <= 0 || wait > (int)DRONE_IMU_POLL_MS) {
            next_tick = qosa_get_system_tick_cnt() + 1u;
            wait = 1;
        }
        qosa_task_sleep_ms((unsigned int)wait);
    }
}

/**
 * @brief 注册飞控任务。
 *
 * @details 通过 UNIRTOS_APP_EXPORT 在系统初始化阶段被调用；重复调用不会创建
 * 第二个飞控任务，避免重复初始化硬件。
 */
static void app_init(void)
{
    if (flight_handle == QOSA_NULL &&
        qosa_task_create(&flight_handle, DRONE_FLIGHT_STACK_SIZE, DRONE_FLIGHT_PRIORITY,
                         "drone_flight", flight_task, QOSA_NULL) != QOSA_OK) {
        CAR_LOGE("[boot] task creation failed");
    }
}

UNIRTOS_APP_EXPORT(700, "unir_drone", app_init);