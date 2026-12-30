#ifndef __CAR_CLOUD_H__
#define __CAR_CLOUD_H__

#include "qosa_def.h"
#include "drone_cloud_config.h"

/**
 * @file drone_cloud.h
 * @brief 阿里云 IoT MQTT 收发通道。
 *
 * @details
 * 本模块只负责「连接 / 订阅 / 收包 / 发包 / 断线重连」，不包含任何业务逻辑。
 * 收到的下行报文通过回调交给业务层，业务层需要上报的状态通过
 * car_cloud_publish_uplink() 发送。函数名沿用车型工程的前缀，便于与旧工程
 * 对照阅读；在本工程中它们服务于飞控遥控链路。
 *
 * 典型用法：
 * @code
 * static void on_cloud_rx(const char *topic, const char *payload, qosa_uint32_t len)
 * {
 *     // 解析 payload 并执行动作
 * }
 *
 * void car_app_init(void)
 * {
 *     (void)car_cloud_init(on_cloud_rx);
 * }
 * @endcode
 */

/**
 * @brief 下行报文回调。
 *
 * @details
 * 回调运行在云通道任务上下文中，payload 已补齐 '\0'，长度参数仍然保留以保证
 * 二进制安全。回调内可以调用 car_cloud_publish_uplink() 回复执行结果：该函数
 * 只把消息投递到队列，不会阻塞 MQTT 收包。
 *
 * @param topic 下行 Topic 字符串，以 '\0' 结尾。
 * @param payload 下行 payload，已补齐 '\0'。
 * @param payload_len payload 实际字节数，不含结尾 '\0'。
 */
typedef void (*car_cloud_rx_cb_t)(const char *topic, const char *payload, qosa_uint32_t payload_len);

/**
 * @brief 启动云通道：创建队列与任务，连接、订阅并在断线后自动重连。
 *
 * @details
 * 首次调用会拉起云通道任务，未收到 CONNECT 应答或连接断开时按
 * CAR_CLOUD_RETRY_DELAY_S 自动重试。
 *
 * @param rx_cb 下行报文回调，可为 QOSA_NULL（此时只收发不处理）。
 * @return 0 表示任务已创建，-1 表示 MQTT 功能未使能或创建失败。
 * @note 重复调用会被忽略并返回 0。若未使能 CONFIG_QCM_MQTT_FUNC，返回 -1。
 */
int car_cloud_init(car_cloud_rx_cb_t rx_cb);

/**
 * @brief 向指定 Topic 发布一条文本消息（异步入队）。
 *
 * @details
 * 函数会把 topic 与 payload 各拷贝一份到堆上，因此调用方可以立刻释放自己的
 * 缓冲区；拷贝在发送完成后由云通道任务释放。
 *
 * @param topic 目标 Topic，不能为空。
 * @param payload 以 '\0' 结尾的载荷，不能为空。
 * @return 0 表示已入队，-1 表示未连接、参数非法或队列已满。
 * @note 可在任意任务中调用，实际发送由云通道任务完成。
 */
int car_cloud_publish(const char *topic, const char *payload);

/**
 * @brief 向默认上行 Topic 发布一条文本消息。
 *
 * @param payload 以 '\0' 结尾的载荷，不能为空。
 * @return 0 表示已入队，-1 表示失败。
 * @note 默认 Topic 由 CAR_CLOUD_TOPIC_UPLINK 给出。
 */
int car_cloud_publish_uplink(const char *payload);

/**
 * @brief 查询云通道当前是否已连接。
 *
 * @details 只有 CONNECT 成功且尚未收到断开事件时才返回已连接。
 *
 * @return 1 表示已连接，0 表示未连接。
 */
int car_cloud_is_connected(void);

#endif /* __CAR_CLOUD_H__ */
