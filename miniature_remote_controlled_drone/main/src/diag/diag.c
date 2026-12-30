/**
 * @file diag.c
 * @brief 诊断任务实现。
 *
 * @details
 * 每 DRONE_DIAG_PERIOD_MS 一轮：读取串口命令转交飞控任务，输出飞控投递的
 * 文本与快照，最后批量输出日志记录。平台 qosa_snprintf 不支持 %f，所有浮点数
 * 都转成定点整数后格式化。
 */

#include "diag/diag.h"
#include "cloud/remote_link.h"
#include "qosa_cJSON.h"
#include "flight/tuning.h"
#include "board_config.h"
#include "drone_log.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"
#include <math.h>

#define DRONE_DIAG_STACK_SIZE 4096
#define DRONE_DIAG_PERIOD_MS 5u
#define DRONE_DIAG_REQUEST_DEPTH 4
#define DRONE_DIAG_MESSAGE_DEPTH 12
#define DRONE_DIAG_PI 3.14159265358979323846f

enum {
    DIAG_TEXT = 0,
    DIAG_POSE,
    DIAG_PARAMS,
    DIAG_PARAM_RESULT,
    DIAG_ARM_EVENT,
    DIAG_IMU_FAIL
};

static const char *const disarm_reasons[] = {
    "none", "command", "emergency", "challenge_timeout", "frame_timeout",
    "imu", "battery", "outputs", "link", "local"
};
static const char *const imu_faults[] = {
    "none", "no_sample", "gap", "estimator", "inverted", "controller"
};

/**
 * @brief 按下标取名称，越界时返回 "?"。
 *
 * @param names 名称表。
 * @param count 表长。
 * @param index 下标。
 * @return 名称。
 */
static const char *name_of(const char *const *names, unsigned int count, int index)
{
    return index >= 0 && (unsigned int)index < count ? names[index] : "?";
}

typedef struct {
    int type;
    unsigned int console_generation;
    const char *text;
    int index;
    int code;
    unsigned int count;
    float value;
    unsigned int extra[4];
    drone_diag_pose_t pose;
    float params[DRONE_DIAG_PARAM_MAX];
} diag_message_t;

static qosa_task_t diag_handle = QOSA_NULL;
static qosa_msgq_t request_queue = QOSA_NULL;
static qosa_msgq_t message_queue = QOSA_NULL;
static drone_log_ring_t log_ring;
static volatile unsigned int console_started_ms;
static volatile int console_enabled;
static unsigned int console_drops;
static volatile unsigned int console_generation;
static unsigned int message_console_generation;

void drone_diag_console_enable(void)
{
    console_started_ms = qosa_get_system_tick_cnt();
    console_enabled = 1;
}

void drone_diag_console_clear(void)
{
    ++console_generation;
    drone_link_console_clear();
}

static void write_output(const char *text)
{
    Q_cJSON *root;
    char payload[512];
    CAR_LOGI("[diag] %s", text);
#if BOARD_CALIBRATION_UART_ENABLED
    (void)drone_calibration_uart_write(text);
#endif
    if (!console_enabled || message_console_generation != console_generation ||
        qosa_get_system_tick_cnt() - console_started_ms > 120000u) return;
    root = Q_cJSON_CreateObject();
    if (!root) { ++console_drops; return; }
    if (!Q_cJSON_AddStringToObject(root, "event", "console") ||
        !Q_cJSON_AddStringToObject(root, "text", text) ||
        !Q_cJSON_AddNumberToObject(root, "dropped", console_drops) ||
        !Q_cJSON_PrintPreallocated(root, payload, sizeof(payload), 0)) ++console_drops;
    else if (message_console_generation == console_generation && drone_link_console_enqueue(payload) != 0)
        ++console_drops;
    Q_cJSON_Delete(root);
}

/**
 * @brief 把浮点数格式化为指定小数位的定点文本，用于替代 %f。
 *
 * @param buffer 输出缓冲。
 * @param size 缓冲大小。
 * @param value 数值，绝对值超过 2000 时截断。
 * @param decimals 小数位数，最多 6 位。
 */
static void format_decimal(char *buffer, unsigned int size, float value, unsigned int decimals)
{
    static const unsigned int powers[] = { 1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u };
    const char *sign = value < 0.0f ? "-" : "";
    unsigned int scale;
    unsigned int scaled;
    unsigned int fraction;
    char digits[8];
    unsigned int index;
    if (decimals > 6u) decimals = 6u;
    scale = powers[decimals];
    if (value < 0.0f) value = -value;
    if (!(value <= 2000.0f)) value = 2000.0f;
    scaled = (unsigned int)(value * (float)scale + 0.5f);
    fraction = scaled % scale;
    for (index = decimals; index > 0u; --index) {
        digits[index - 1u] = (char)('0' + fraction % 10u);
        fraction /= 10u;
    }
    digits[decimals] = '\0';
    if (decimals) qosa_snprintf(buffer, size, "%s%u.%s", sign, scaled / scale, digits);
    else qosa_snprintf(buffer, size, "%s%u", sign, scaled / scale);
}

/**
 * @brief 把浮点数格式化为 6 位小数的定点文本，用于 PG/PV 参数输出。
 *
 * @param buffer 输出缓冲。
 * @param size 缓冲大小。
 * @param value 数值，绝对值超过 2000 时截断。
 */
static void format_fixed(char *buffer, unsigned int size, float value)
{
    format_decimal(buffer, size, value, 6);
}

/**
 * @brief 四元数换算为横滚、俯仰、偏航角（度）。
 *
 * @param q 四元数 w/x/y/z。
 * @param rpy 输出三个角度。
 */
static void quat_to_deg(const float q[4], float rpy[3])
{
    float sin_pitch = 2.0f * (q[0] * q[2] - q[3] * q[1]);
    if (sin_pitch > 1.0f) sin_pitch = 1.0f;
    if (sin_pitch < -1.0f) sin_pitch = -1.0f;
    rpy[0] = atan2f(2.0f * (q[0] * q[1] + q[2] * q[3]), 1.0f - 2.0f * (q[1] * q[1] + q[2] * q[2])) *
             180.0f / DRONE_DIAG_PI;
    rpy[1] = asinf(sin_pitch) * 180.0f / DRONE_DIAG_PI;
    rpy[2] = atan2f(2.0f * (q[0] * q[3] + q[1] * q[2]), 1.0f - 2.0f * (q[2] * q[2] + q[3] * q[3])) *
             180.0f / DRONE_DIAG_PI;
}

/**
 * @brief 四元数换算为横滚、俯仰、偏航角（0.01 度），供日志行使用。
 *
 * @param q 四元数 w/x/y/z。
 * @param rpy 输出三个角度。
 */
static void quat_to_cdeg(const float q[4], int rpy[3])
{
    float deg[3];
    quat_to_deg(q, deg);
    rpy[0] = (int)(deg[0] * 100.0f);
    rpy[1] = (int)(deg[1] * 100.0f);
    rpy[2] = (int)(deg[2] * 100.0f);
}

/**
 * @brief 输出 PS 快照（姿态、校准、时序、链路共五行）。
 *
 * @details 平台 qosa_snprintf 不支持 %f，因此先转成定点小数文本再格式化：
 * 姿态为度（2 位小数），加速度计 bias 为 m/s2（3 位），scale 为无量纲（4 位），
 * 陀螺仪 bias 为 rad/s（4 位），温度为摄氏度（1 位）。
 *
 * @param pose 快照。
 */
static void print_pose(const drone_diag_pose_t *pose)
{
    char line[320];
    char text[6][24];
    float rpy[3];
    unsigned int uart_drops = 0;
#if BOARD_CALIBRATION_UART_ENABLED
    uart_drops = drone_calibration_uart_tx_drops();
#endif
    quat_to_deg(pose->quat, rpy);
    format_decimal(text[0], sizeof(text[0]), rpy[0], 2);
    format_decimal(text[1], sizeof(text[1]), rpy[1], 2);
    format_decimal(text[2], sizeof(text[2]), rpy[2], 2);
    qosa_snprintf(line, sizeof(line), "PS imu=%d accel_cal=%d gyro_cal=%d roll=%s pitch=%s yaw=%s who=0x%x\r\n",
                  pose->imu_ready, pose->accel_ready, pose->gyro_ready, text[0], text[1], text[2],
                  (int)pose->who_am_i);
    write_output(line);
    format_decimal(text[0], sizeof(text[0]), pose->accel_bias[0], 3);
    format_decimal(text[1], sizeof(text[1]), pose->accel_bias[1], 3);
    format_decimal(text[2], sizeof(text[2]), pose->accel_bias[2], 3);
    format_decimal(text[3], sizeof(text[3]), pose->accel_scale[0], 4);
    format_decimal(text[4], sizeof(text[4]), pose->accel_scale[1], 4);
    format_decimal(text[5], sizeof(text[5]), pose->accel_scale[2], 4);
    qosa_snprintf(line, sizeof(line), "PS accel_bias=%s,%s,%s accel_scale=%s,%s,%s\r\n",
                  text[0], text[1], text[2], text[3], text[4], text[5]);
    write_output(line);
    format_decimal(text[0], sizeof(text[0]), pose->gyro_bias[0], 4);
    format_decimal(text[1], sizeof(text[1]), pose->gyro_bias[1], 4);
    format_decimal(text[2], sizeof(text[2]), pose->gyro_bias[2], 4);
    qosa_snprintf(line, sizeof(line), "PS gyro_bias=%s,%s,%s\r\n", text[0], text[1], text[2]);
    write_output(line);
    qosa_snprintf(line, sizeof(line),
                  "PS timing intervals=%u avg_us=%u max_ms=%u overrun=%u invalid=%u log_drops=%u uart_drops=%u samples=%u fifo_ovf=%u\r\n",
                  pose->timing_intervals, pose->timing_avg_us, pose->timing_max_ms,
                  pose->timing_overruns, pose->timing_invalid, log_ring.drops, uart_drops,
                  pose->imu_samples, pose->imu_fifo_overflows);
    write_output(line);
    format_decimal(text[0], sizeof(text[0]), (float)pose->temperature_c10 / 10.0f, 1);
    qosa_snprintf(line, sizeof(line),
                  "PS link frames=%u max_gap_ms=%u gaps_over_2s=%u disarms=%u last_disarm=%s imu_fault=%s temp=%s imu_spi_err=%u imu_zero=%u imu_cfg_lost=%u\r\n",
                  pose->link_frames, pose->link_gap_max_ms, pose->link_gaps_over_2s, pose->disarm_count,
                  name_of(disarm_reasons, sizeof(disarm_reasons) / sizeof(disarm_reasons[0]), pose->disarm_reason),
                  name_of(imu_faults, sizeof(imu_faults) / sizeof(imu_faults[0]), pose->imu_fault),
                  text[0], pose->imu_spi_errors, pose->imu_zero_reads, pose->imu_config_lost);
    write_output(line);
}

/**
 * @brief 按参数表输出全部参数的名称、当前值与范围。
 *
 * @param message 含参数值的消息。
 */
static void print_params(const diag_message_t *message)
{
    unsigned int index;
    for (index = 0; index < message->count; ++index) {
        char value[24];
        char minimum[24];
        char maximum[24];
        char line[96];
        float low;
        float high;
        drone_tuning_range(index, &low, &high);
        format_fixed(value, sizeof(value), message->params[index]);
        format_fixed(minimum, sizeof(minimum), low);
        format_fixed(maximum, sizeof(maximum), high);
        qosa_snprintf(line, sizeof(line), "PG %s=%s [%s,%s]\r\n", drone_tuning_name(index), value, minimum, maximum);
        write_output(line);
    }
}

/**
 * @brief 输出 PV 结果。
 *
 * @param message 结果消息。
 */
static void print_param_result(const diag_message_t *message)
{
    static const char *reasons[] = { "OK", "unknown name", "out of range", "rejected: disarm first" };
    char value[24];
    char line[96];
    int reason = -message->code;
    if (message->index < 0) {
        write_output("PV error: unknown name; send PG for the list\r\n");
        return;
    }
    if (reason < 0 || reason > 3) reason = 1;
    format_fixed(value, sizeof(value), message->value);
    qosa_snprintf(line, sizeof(line), "PV %s=%s %s\r\n", drone_tuning_name((unsigned int)message->index),
                  value, reasons[reason]);
    write_output(line);
}

static int diagnostic_milli(float value, int *overflow)
{
    if (!(value >= -1000000.0f)) { *overflow = 1; return -1000000000; }
    if (!(value <= 1000000.0f)) { *overflow = 1; return 1000000000; }
    return (int)(value * 1000.0f);
}

/**
 * @brief 输出一条日志记录。
 *
 * @param record 日志记录。
 */
static void print_record(const drone_log_record_t *record)
{
    char line[160];
    if (record->flags & 0x04u) {
        qosa_snprintf(line, sizeof(line), "G,%u,%d,%d,%d\r\n", record->t_ms,
                      record->gyro[0], record->gyro[1], record->gyro[2]);
    } else {
        float q[4];
        int rpy[3];
        unsigned int index;
        for (index = 0; index < 4u; ++index) q[index] = (float)record->quat[index] / 10000.0f;
        quat_to_cdeg(q, rpy);
        qosa_snprintf(line, sizeof(line), "L,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%u,%u,%u,%u,%u\r\n",
                      record->t_ms, record->gyro[0], record->gyro[1], record->gyro[2],
                      record->rates[0], record->rates[1], record->rates[2], rpy[0], rpy[1],
                      record->command[0], record->command[1], record->command[2],
                      record->motors[0], record->motors[1], record->motors[2], record->motors[3],
                      record->dt_ms, record->flags);
    }
    CAR_LOGI("[log] %s", line);
#if BOARD_CALIBRATION_UART_ENABLED
    (void)drone_calibration_uart_write(line);
#endif
    if (record->flags & 0x08u) {
        int values[9];
        int raw[4];
        int pid_overflow = 0;
        int motor_overflow = 0;
        unsigned int index;
        for (index = 0; index < 9u; ++index)
            values[index] = diagnostic_milli(record->snapshot.pid[index / 3u][index % 3u], &pid_overflow);
        for (index = 0; index < 4u; ++index)
            raw[index] = diagnostic_milli(record->snapshot.raw_motors[index], &motor_overflow);
        qosa_snprintf(line, sizeof(line), "P,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n",
                      record->t_ms, record->snapshot.active, pid_overflow,
                      values[0], values[1], values[2], values[3], values[4], values[5],
                      values[6], values[7], values[8]);
        CAR_LOGI("[log] %s", line);
#if BOARD_CALIBRATION_UART_ENABLED
        (void)drone_calibration_uart_write(line);
#endif
        qosa_snprintf(line, sizeof(line), "M,%u,%d,%d,%d,%d,%d,%d,%u,%u\r\n",
                      record->t_ms, record->snapshot.mixer_valid, motor_overflow,
                      raw[0], raw[1], raw[2], raw[3], record->snapshot.clip_low, record->snapshot.clip_high);
        CAR_LOGI("[log] %s", line);
#if BOARD_CALIBRATION_UART_ENABLED
        (void)drone_calibration_uart_write(line);
#endif
    }
}

/**
 * @brief 诊断任务主循环。
 *
 * @details 命令队列满时直接回复 Busy，不阻塞串口接收；校准期间飞控任务阻塞，
 * 期间收到的命令会在队列容量内排队，超出部分被拒绝。
 *
 * @param context 任务参数，未使用。
 */
static void diag_task(void *context)
{
    (void)context;
    for (;;) {
#if BOARD_CALIBRATION_UART_ENABLED
        drone_uart_request_t request;
#endif
        diag_message_t message;
        drone_log_record_t record;
        unsigned int count = 0;
#if BOARD_CALIBRATION_UART_ENABLED
        while (count++ < 4u && drone_calibration_uart_read_command(&request) > 0) {
            if (request.command == DRONE_UART_COMMAND_INVALID)
                (void)drone_calibration_uart_write(
                    "Commands: CA PS PG PV <name> <value> LOG <0|1|2|3> MFL MFR MRL MRR MALL\r\n");
            else if (qosa_msgq_release(request_queue, sizeof(request), (qosa_uint8_t *)&request, QOSA_NO_WAIT) != QOSA_OK)
                (void)drone_calibration_uart_write("Busy: flight task has not consumed earlier commands\r\n");
        }
        #endif
        count = 0;
        while (count++ < 8u && qosa_msgq_wait(message_queue, (qosa_uint8_t *)&message, sizeof(message), QOSA_NO_WAIT) == QOSA_OK) {
            message_console_generation = message.console_generation;
            if (message.type == DIAG_TEXT && message.text) write_output(message.text);
            else if (message.type == DIAG_POSE) print_pose(&message.pose);
            else if (message.type == DIAG_PARAMS) print_params(&message);
            else if (message.type == DIAG_PARAM_RESULT) print_param_result(&message);
            else if (message.type == DIAG_ARM_EVENT) {
                char line[128];
                if (message.index == 2)
                    qosa_snprintf(line, sizeof(line), "EV t_ms=%u descend reason=%s\r\n", message.count,
                                  name_of(disarm_reasons, sizeof(disarm_reasons) / sizeof(disarm_reasons[0]), message.code));
                else if (message.index)
                    qosa_snprintf(line, sizeof(line), "EV t_ms=%u armed\r\n", message.count);
                else
                    qosa_snprintf(line, sizeof(line), "EV t_ms=%u disarmed reason=%s imu_fault=%s\r\n", message.count,
                                  name_of(disarm_reasons, sizeof(disarm_reasons) / sizeof(disarm_reasons[0]), message.code),
                                  name_of(imu_faults, sizeof(imu_faults) / sizeof(imu_faults[0]), (int)message.value));
                write_output(line);
            } else if (message.type == DIAG_IMU_FAIL) {
                char line[128];
                qosa_snprintf(line, sizeof(line), "EV t_ms=%u imu_fail spi_err=%u zero=%u cfg_lost=%u reg=0x%02x err=%d\r\n",
                              message.count, message.extra[0], message.extra[1], message.extra[2],
                              message.extra[3], message.code);
                write_output(line);
            }
        }
        count = 0;
        while (count++ < 16u && drone_log_ring_pop(&log_ring, &record)) print_record(&record);
        qosa_task_sleep_ms(DRONE_DIAG_PERIOD_MS);
    }
}

/**
 * @brief 非阻塞投递一条消息，队列满时丢弃。
 *
 * @param message 消息。
 */
static void post(diag_message_t *message)
{
    message->console_generation = console_generation;
    if (message_queue)
        (void)qosa_msgq_release(message_queue, sizeof(*message), (qosa_uint8_t *)message, QOSA_NO_WAIT);
}

int drone_diag_start(void)
{
    if (diag_handle) return 0;
    drone_log_ring_reset(&log_ring);
    if (qosa_msgq_create(&request_queue, sizeof(drone_uart_request_t), DRONE_DIAG_REQUEST_DEPTH) != QOSA_OK ||
        qosa_msgq_create(&message_queue, sizeof(diag_message_t), DRONE_DIAG_MESSAGE_DEPTH) != QOSA_OK ||
        qosa_task_create(&diag_handle, DRONE_DIAG_STACK_SIZE, QOSA_PRIORITY_BELOW_NORMAL,
                         "drone_diag", diag_task, QOSA_NULL) != QOSA_OK) {
        CAR_LOGE("[diag] task creation failed");
        diag_handle = QOSA_NULL;
        return -1;
    }
    return 0;
}

int drone_diag_poll_request(drone_uart_request_t *request)
{
    return request_queue &&
           qosa_msgq_wait(request_queue, (qosa_uint8_t *)request, sizeof(*request), QOSA_NO_WAIT) == QOSA_OK;
}

void drone_diag_text(const char *text)
{
    diag_message_t message;
    message.type = DIAG_TEXT;
    message.text = text;
    post(&message);
}

void drone_diag_pose(const drone_diag_pose_t *pose)
{
    diag_message_t message;
    message.type = DIAG_POSE;
    message.pose = *pose;
    post(&message);
}

void drone_diag_params(const float *values, unsigned int count)
{
    diag_message_t message;
    unsigned int index;
    message.type = DIAG_PARAMS;
    message.count = count > DRONE_DIAG_PARAM_MAX ? DRONE_DIAG_PARAM_MAX : count;
    for (index = 0; index < message.count; ++index) message.params[index] = values[index];
    post(&message);
}

void drone_diag_param_result(int index, int code, float value)
{
    diag_message_t message;
    message.type = DIAG_PARAM_RESULT;
    message.index = index;
    message.code = code;
    message.value = value;
    post(&message);
}

void drone_diag_arm_event(unsigned int now_ms, int armed, int reason, int imu_fault)
{
    diag_message_t message;
    message.type = DIAG_ARM_EVENT;
    message.count = now_ms;
    message.index = armed;
    message.code = reason;
    message.value = (float)imu_fault;
    post(&message);
}

void drone_diag_imu_fail(unsigned int now_ms, unsigned int spi_errors, unsigned int zero_reads,
                         unsigned int config_lost, unsigned int reg, int platform_error)
{
    diag_message_t message;
    message.type = DIAG_IMU_FAIL;
    message.count = now_ms;
    message.extra[0] = spi_errors;
    message.extra[1] = zero_reads;
    message.extra[2] = config_lost;
    message.extra[3] = reg;
    message.code = platform_error;
    post(&message);
}

drone_log_ring_t *drone_diag_log_ring(void)
{
    return &log_ring;
}
