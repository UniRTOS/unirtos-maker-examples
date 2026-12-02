#ifndef __CAR_UART_SOUND_H__
#define __CAR_UART_SOUND_H__

#include "qosa_def.h"

/**
 * @file car_uart_sound.h
 * @brief 声源定位模块的 UART0 接收通道（car/uart 层）。
 *
 * UART0：RX=pin38，TX=pin39，复用功能 1，115200 8N1，无流控。
 * 模块周期性上报一行文本，例如 "angle:92.0 deg"，以 '\r\n' 结尾。
 * 本模块只负责收行、解析角度并缓存最新一帧，不建任务、不感知车辆控制。
 * 调用方需周期性调用 car_sound_uart_poll() 排空串口缓冲。
 */

/**
 * @brief 初始化 UART0 引脚与串口参数。
 *
 * @return int 0 表示成功（重复调用直接返回 0），-1 表示失败。
 */
int car_sound_uart_init(void);

/**
 * @brief 排空 UART0 接收缓冲并解析完整行。
 *
 * 非阻塞。建议与控制节拍一致（10 ms）周期调用。
 *
 * @return void
 */
void car_sound_uart_poll(void);

/**
 * @brief 取走最新一帧角度，并清除待处理标记。
 *
 * 每帧只返回一次；角度已归一化到 [0, 360) 度。
 *
 * @param[out] angle_tenths 输出角度，单位为 0.1 度（例如 92.0 度输出 920）。
 *                          可为 QOSA_NULL，此时仅清除待处理帧。
 * @return qosa_bool_t QOSA_TRUE 表示本次取到了新帧，QOSA_FALSE 表示无新帧。
 */
qosa_bool_t car_sound_uart_take_frame(qosa_int32_t *angle_tenths);

#endif /* __CAR_UART_SOUND_H__ */
