/**
 * @file remote_link.h
 * @brief 云链路与飞控之间的桥接接口。
 *
 * @details
 * 定义链路事件与状态快照结构，并在内部任务中负责挑战值轮换、遥测发布
 * 和断链通知。飞控主循环只通过队列与本模块交互，不直接接触 MQTT。
 */

#ifndef DRONE_CLOUD_REMOTE_LINK_H
#define DRONE_CLOUD_REMOTE_LINK_H

#include "flight/safety.h"
#include "cloud/control_message.h"

/** 链路事件类型。 */
typedef enum {
    DRONE_LINK_CONTROL = 1,   /**< 收到并解析成功的控制帧 */
    DRONE_LINK_CHALLENGE,     /**< 新的挑战值 */
    DRONE_LINK_DISCONNECTED,  /**< MQTT 断开或状态过期 */
    DRONE_LINK_DEBUG
} drone_link_event_type_t;

/** 一条链路事件。 */
typedef struct {
    drone_link_event_type_t type;   /**< 事件类型 */
    unsigned int issued_ms;         /**< 签发时刻，仅挑战事件有效 */
    unsigned int challenge;         /**< 挑战值，仅挑战事件有效 */
    drone_control_frame_t frame;    /**< 控制帧，仅控制事件有效 */
    drone_debug_command_t debug;
} drone_link_event_t;

/** 飞控状态快照，用于上报云端。 */
typedef struct {
    int battery_mv;              /**< 电池电压，单位 mV */
    int battery_valid;           /**< 1 表示电压采样有效 */
    int armed;                   /**< 1 表示已解锁 */
    int imu_ready;               /**< 1 表示 IMU 数据有效 */
    int outputs_ready;           /**< 1 表示 PWM 输出可用 */
    unsigned int sampled_ms;     /**< 快照时刻，用于新鲜度判定 */
} drone_link_status_t;

/**
 * @brief 创建事件队列并启动云连接与遥控任务。
 *
 * @return 0 表示启动成功，-1 表示已启动过或资源创建失败。
 */
int drone_link_start(void);

/**
 * @brief 非阻塞获取一条遥控链路事件。
 *
 * @param event 输出事件。不能为空。
 * @return 1 表示读到事件，0 表示无事件或队列未创建。
 */
int drone_link_poll(drone_link_event_t *event);

int drone_link_console_enqueue(const char *payload);
void drone_link_console_clear(void);

/**
 * @brief 提交一份飞控状态快照给链路任务。
 *
 * @param status 状态快照，可为空。
 */
void drone_link_report(const drone_link_status_t *status);

/**
 * @brief 判断飞控状态快照是否仍然新鲜。
 *
 * @param status 状态快照，可为空。
 * @param now_ms 当前系统毫秒时间。
 * @return 1 表示新鲜，0 表示过期或参数为空。
 */
int drone_link_status_fresh(const drone_link_status_t *status, unsigned int now_ms);

/**
 * @brief 判断是否到达遥测发布周期。
 *
 * @param now_ms 当前系统毫秒时间。
 * @param last_ms 上次发布的时间。
 * @param published 是否已发布过至少一次。
 * @return 1 表示应当发布，0 表示尚未到期。
 */
int drone_link_publish_due(unsigned int now_ms, unsigned int last_ms, int published);

#endif