#ifndef __CAR_UART_UNO_H__
#define __CAR_UART_UNO_H__

#include "qosa_def.h"

typedef enum
{
    CAR_UNO_SENT = 0,
    CAR_UNO_CONFIRMED,
    CAR_UNO_WRITE_FAILED,
    CAR_UNO_ACK_TIMEOUT,
    CAR_UNO_SUPERSEDED,
} car_uno_result_e;

typedef void (*car_uno_result_cb_t)(qosa_uint32_t command_id, car_uno_result_e result,
                                   qosa_uint32_t timestamp_ms);

/**
 * @brief 查询 UART1 是否已初始化并可用于发送。
 *
 * @return qosa_bool_t QOSA_TRUE 表示可以发送。
 */
qosa_bool_t car_uno_uart_is_ready(void);
/** SENT 后还会报告确认/失败；加减速等待 SPD 回执，但绝不重发。 */
/**
 * @brief 发送单字节命令并带回调，用于需要感知发送结果的调用方。
 *
 * 发送后依次回调 SENT，之后视情况回调 CONFIRMED / ACK_TIMEOUT / WRITE_FAILED /
 * SUPERSEDED。产品代码当前使用不带回调的变体，本接口供测试与扩展使用。
 *
 * @param[in] byte       命令字节。
 * @param[in] command_id 调用方标识，回调时原样返回。
 * @param[in] callback   结果回调，可为 QOSA_NULL。
 * @return int 0 表示已入队，-1 表示未初始化或队列已满。
 */
int car_uno_uart_send_tracked(qosa_uint8_t byte, qosa_uint32_t command_id, car_uno_result_cb_t callback);

/**
 * @file car_uart_uno.h
 * @brief 与目标板（Arduino UNO）通信的 UART1 通道（car/uart 层）。
 *
 * UART1：RX=pin17，TX=pin18，9600 8N1，无流控。
 * 发送为异步入队，由独立任务写串口；接收数据按行打印到日志。
 * 本模块不感知命令语义、不感知车辆控制与云端。
 */

/**
 * @brief 初始化 UART1 引脚、串口参数并启动收发任务。
 *
 * @return int 0 表示成功（重复调用直接返回 0），-1 表示失败。
 */
int car_uno_uart_init(void);

/**
 * @brief 异步发送数据到目标板（拷贝入队，不阻塞，任意任务可调用）。
 *
 * @param[in] data 待发送数据。
 * @param[in] len 字节数，1 ~ CAR_CFG_UNO_TX_MAX。
 * @return int 0 表示已入队，-1 表示未初始化、参数非法或队列已满。
 */
int car_uno_uart_send(const qosa_uint8_t *data, qosa_uint32_t len);

/**
 * @brief 发送单字节运动命令，并等待 UNO 回 "CMD:<byte>" 确认，超时自动重发。
 *
 * 新命令会取代尚未确认的旧命令；重发在 UART 任务内完成，调用方不阻塞。
 * 仅用于幂等命令（F/B/L/R/S/A），加减速等非幂等命令请用 car_uno_uart_send。
 *
 * @param[in] byte 命令字节。
 * @return int 0 表示已入队，-1 表示未初始化或队列满。
 */
int car_uno_uart_send_acked(qosa_uint8_t byte);

#endif /* __CAR_UART_UNO_H__ */
