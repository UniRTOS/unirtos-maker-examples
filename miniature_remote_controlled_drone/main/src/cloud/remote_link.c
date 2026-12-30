/**
 * @file remote_link.c
 * @brief 云链路任务：挑战值轮换、遥测发布与断链通知。
 *
 * @details
 * 把「阿里云 MQTT 有没有消息」转换成飞控能理解的三类事件：控制帧、
 * 挑战值、链路断开。挑战值每 2 秒轮换一次，遥测同样按 2 秒发布，
 * 以满足阿里云实例每秒 5 条消息的限制；状态新鲜度阈值 1500 ms 取得比
 * 飞控 200 ms 上报周期更宽，避免界面上的解锁状态闪烁。
 */

#include "cloud/remote_link.h"
#include "cloud/control_message.h"
#include "board_config.h"
#include "drone_cloud.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"

#define DRONE_LINK_EVENT_DEPTH 16
#define DRONE_LINK_STATUS_DEPTH 1
#define DRONE_LINK_TASK_STACK 4096
#define DRONE_LINK_INTERVAL_MS 200u
/* Aliyun instance limit: 5 msg/s up+down and 5 msg/s forwarding, shared with web control frames. */
#define DRONE_LINK_CHALLENGE_MS 2000u
#define DRONE_LINK_PUBLISH_MS 2000u
#define DRONE_LINK_STATUS_TIMEOUT_MS 1500u
#define DRONE_LINK_CONSOLE_MS 1500u
#define DRONE_LINK_CONSOLE_DEPTH 32
#define DRONE_LINK_CONSOLE_BYTES 512

static qosa_msgq_t event_queue = QOSA_NULL;
static qosa_msgq_t status_queue = QOSA_NULL;
static qosa_msgq_t console_queue = QOSA_NULL;
static volatile unsigned int console_generation;
static qosa_task_t link_task_handle = QOSA_NULL;

/**
 * @brief 判断飞控状态快照是否仍然新鲜。
 *
 * @details
 * 超过 DRONE_LINK_STATUS_TIMEOUT_MS（1500 ms）未更新即视为过期。该阈值需明显
 * 大于飞控 200 ms 的上报周期，否则界面会出现解锁状态闪烁。
 *
 * @param status 状态快照，可为空。
 * @param now_ms 当前系统毫秒时间。
 * @return 1 表示新鲜，0 表示过期或参数为空。
 */
int drone_link_status_fresh(const drone_link_status_t *status, unsigned int now_ms)
{
    return status && now_ms - status->sampled_ms <= DRONE_LINK_STATUS_TIMEOUT_MS;
}

/**
 * @brief 判断是否到达遥测发布周期。
 *
 * @details 首次发布立即执行，之后每 DRONE_LINK_PUBLISH_MS（2000 ms）一次，
 * 以符合阿里云实例每秒 5 条消息的限制。
 *
 * @param now_ms 当前系统毫秒时间。
 * @param last_ms 上次发布的时间。
 * @param published 是否已发布过至少一次。
 * @return 1 表示应当发布，0 表示尚未到期。
 */
int drone_link_publish_due(unsigned int now_ms, unsigned int last_ms, int published)
{
    return !published || now_ms - last_ms >= DRONE_LINK_PUBLISH_MS;
}

/**
 * @brief 云下行报文回调：解析并投递到飞控事件队列。
 *
 * @details 运行在云通道任务上下文，只做解析和入队，不做任何控制动作，
 * 避免在 MQTT 回调里阻塞收包。
 *
 * @param topic 下行主题，当前不校验（订阅时已限定主题）。
 * @param payload JSON 报文。
 * @param length 报文长度。
 */
static void on_cloud_message(const char *topic, const char *payload, qosa_uint32_t length)
{
    drone_link_event_t event = { 0 };
    (void)topic;
    if (!event_queue) return;
    if (drone_parse_control(payload, length, &event.frame) == 0) event.type = DRONE_LINK_CONTROL;
    else if (drone_parse_debug(payload, length, &event.debug) == 0) event.type = DRONE_LINK_DEBUG;
    else return;
    event.issued_ms = qosa_get_system_tick_cnt();
    (void)qosa_msgq_release(event_queue, sizeof(event), (qosa_uint8_t *)&event, QOSA_NO_WAIT);
}

/**
 * @brief 向飞控任务发送一条链路事件。
 *
 * @param event 事件内容。不能为空。
 * @return 1 表示入队成功，0 表示队列未创建或已满。
 */
static int send_event(drone_link_event_t *event)
{
    return qosa_msgq_release(event_queue, sizeof(*event), (qosa_uint8_t *)event, QOSA_NO_WAIT) == QOSA_OK;
}

/**
 * @brief 遥控链路任务：轮换挑战值、周期发布遥测、处理断链。
 *
 * @details
 * 每 DRONE_LINK_INTERVAL_MS（200 ms）执行一次：先取最新状态快照，再判断链路。
 * 链路正常时每 2 秒生成一个新挑战值并下发，同时按 2 秒周期上报遥测；
 * 链路断开或状态过期时立即向飞控投递 DISCONNECTED 事件并作废挑战值。
 * 挑战值用随机数、系统时间和计时异或得到，避免可预测。
 *
 * @param context 任务上下文，未使用。
 */
static void link_task(void *context)
{
    drone_link_status_t status = { 0 };
    unsigned int last_challenge_ms = 0;
    unsigned int challenge = 0;
    unsigned int last_publish_ms = 0;
    unsigned int last_console_ms = 0;
    int console_sent = 0;
    int console_pending = 0;
    unsigned int seen_console_generation = 0;
    char console_payload[DRONE_LINK_CONSOLE_BYTES];
    int was_connected = 0;
    int has_status = 0;
    int published = 0;
    (void)context;
    for (;;) {
        drone_link_status_t latest;
        unsigned int now;
        while (qosa_msgq_wait(status_queue, (qosa_uint8_t *)&latest, sizeof(latest), QOSA_NO_WAIT) == QOSA_OK) {
            status = latest;
            has_status = 1;
        }
        now = qosa_get_system_tick_cnt();
        if (seen_console_generation != console_generation) {
            console_pending = 0;
            seen_console_generation = console_generation;
        }
        if (!car_cloud_is_connected() || !has_status || !drone_link_status_fresh(&status, now)) {
            if (was_connected) {
                drone_link_event_t event = { 0 };
                event.type = DRONE_LINK_DISCONNECTED;
                if (send_event(&event)) was_connected = 0;
            }
            challenge = 0;
            published = 0;
        } else {
            if (!was_connected || challenge == 0u || now - last_challenge_ms >= DRONE_LINK_CHALLENGE_MS) {
                drone_link_event_t event = { 0 };
                unsigned int next = ((unsigned int)qosa_rand() ^ (unsigned int)qosa_get_system_time_seconds() ^ now) & 0x7fffffffu;
                if (next == 0u || next == challenge) next = (challenge % 0x7ffffffeu) + 1u;
                event.type = DRONE_LINK_CHALLENGE;
                event.issued_ms = now;
                event.challenge = next;
                if (send_event(&event)) {
                    challenge = next;
                    last_challenge_ms = now;
                    was_connected = 1;
                    published = 0;
                }
            }
            if (challenge != 0u && drone_link_publish_due(now, last_publish_ms, published)) {
                char payload[256];
                qosa_snprintf(payload, sizeof(payload),
                              "{\"event\":\"challenge\",\"challenge\":%u,\"battery_mv\":%d,\"battery_required\":%s,\"bench_mode\":%s,\"mode\":\"STAB\",\"armed\":%s,\"imu_ready\":%s,\"outputs_ready\":%s}",
                              challenge, status.battery_valid ? status.battery_mv : -1,
                              BOARD_BATTERY_MONITOR_ENABLED ? "true" : "false",
                              (BOARD_BENCH_TEST_WITHOUT_WATCHDOG && !BOARD_HARDWARE_WATCHDOG_VERIFIED) ? "true" : "false",
                              status.armed ? "true" : "false", status.imu_ready ? "true" : "false",
                              status.outputs_ready ? "true" : "false");
                (void)car_cloud_publish_uplink(payload);
                last_publish_ms = now;
                published = 1;
            }
        }
        if (car_cloud_is_connected() && !status.armed &&
            (!console_sent || now - last_console_ms >= DRONE_LINK_CONSOLE_MS) &&
            (!published || now - last_publish_ms >= 400u)) {
            if (!console_pending)
                console_pending = qosa_msgq_wait(console_queue, (qosa_uint8_t *)console_payload,
                                                 sizeof(console_payload), QOSA_NO_WAIT) == QOSA_OK;
            if (console_pending) {
                if (car_cloud_publish_uplink(console_payload) == 0) console_pending = 0;
                last_console_ms = now;
                console_sent = 1;
            }
        }
        qosa_task_sleep_ms(DRONE_LINK_INTERVAL_MS);
    }
}

/**
 * @brief 创建事件队列并启动云连接与遥控任务。
 *
 * @details
 * 依次创建事件队列（深度 16）、状态队列（深度 1）、初始化云通道，
 * 最后创建链路任务。任一步失败都会回滚已创建的资源。
 *
 * @return 0 表示启动成功，-1 表示已启动过或资源创建失败。
 */
int drone_link_start(void)
{
    if (event_queue || status_queue) return -1;
    if (qosa_msgq_create(&event_queue, sizeof(drone_link_event_t), DRONE_LINK_EVENT_DEPTH) != QOSA_OK) return -1;
    if (qosa_msgq_create(&status_queue, sizeof(drone_link_status_t), DRONE_LINK_STATUS_DEPTH) != QOSA_OK) {
        (void)qosa_msgq_delete(event_queue);
        event_queue = QOSA_NULL;
        return -1;
    }
    if (qosa_msgq_create(&console_queue, DRONE_LINK_CONSOLE_BYTES, DRONE_LINK_CONSOLE_DEPTH) != QOSA_OK) {
        (void)qosa_msgq_delete(status_queue);
        (void)qosa_msgq_delete(event_queue);
        status_queue = QOSA_NULL;
        event_queue = QOSA_NULL;
        return -1;
    }
    if (car_cloud_init(on_cloud_message) != 0) {
        (void)qosa_msgq_delete(console_queue);
        (void)qosa_msgq_delete(status_queue);
        (void)qosa_msgq_delete(event_queue);
        status_queue = QOSA_NULL;
        event_queue = QOSA_NULL;
        console_queue = QOSA_NULL;
        return -1;
    }
    if (qosa_task_create(&link_task_handle, DRONE_LINK_TASK_STACK, QOSA_PRIORITY_NORMAL,
                         "drone_link", link_task, QOSA_NULL) != QOSA_OK) {
        return -1;
    }
    return 0;
}

/**
 * @brief 非阻塞获取一条遥控链路事件。
 *
 * @param event 输出事件。不能为空。
 * @return 1 表示读到事件，0 表示无事件或队列未创建。
 */
int drone_link_poll(drone_link_event_t *event)
{
    if (!event || !event_queue) return 0;
    return qosa_msgq_wait(event_queue, (qosa_uint8_t *)event, sizeof(*event), QOSA_NO_WAIT) == QOSA_OK;
}

int drone_link_console_enqueue(const char *payload)
{
    char message[DRONE_LINK_CONSOLE_BYTES] = { 0 };
    unsigned int length = 0;
    if (!payload || !console_queue || !car_cloud_is_connected()) return -1;
    while (payload[length]) {
        if (length >= sizeof(message) - 1u) return -1;
        message[length] = payload[length];
        ++length;
    }
    return qosa_msgq_release(console_queue, sizeof(message), (qosa_uint8_t *)message, QOSA_NO_WAIT) == QOSA_OK ? 0 : -1;
}

void drone_link_console_clear(void)
{
    char discarded[DRONE_LINK_CONSOLE_BYTES];
    if (!console_queue) return;
    while (qosa_msgq_wait(console_queue, (qosa_uint8_t *)discarded, sizeof(discarded), QOSA_NO_WAIT) == QOSA_OK) { }
    ++console_generation;
}

/**
 * @brief 提交一份飞控状态快照给链路任务。
 *
 * @details 队列深度为 1，新快照会覆盖旧快照，保证链路任务读到的总是最新状态。
 *
 * @param status 状态快照，可为空。
 */
void drone_link_report(const drone_link_status_t *status)
{
    if (status && status_queue)
        (void)qosa_msgq_release(status_queue, sizeof(*status), (qosa_uint8_t *)status, QOSA_NO_WAIT);
}