#ifndef __CAR_CONTROL_H__
#define __CAR_CONTROL_H__

#include "qosa_def.h"

/**
 * @file car_control.h
 * @brief 小车运动控制（car 层）：把声源角度换算成 UNO 单字节运动指令。
 *
 * 所有运动都执行同一个动作周期：
 *   转向对准（偏差在死区内则跳过）-> 静置 -> 前进 CAR_CFG_FORWARD_MS -> 停车。
 *
 * 两种工作模式：
 *   - 自动循声模式：收到一帧角度即执行一次动作周期，周期内到达的角度帧仅更新缓存。
 *   - 手动模式：不响应角度帧，只执行显式下发的指令。
 *
 * 动作由控制任务按时长推进；UNO 回执缺失只记日志（由 UART 层自动重发），
 * 不会中断周期，也不会反馈给调用方。
 */

/** 小车工作模式 */
typedef enum
{
    CAR_MODE_MANUAL = 0, /*!< 手动模式：仅响应显式指令 */
    CAR_MODE_AUTO,       /*!< 自动循声模式：收到角度帧即动作 */
} car_mode_e;

/** 受理阶段即可判定的错误码（调用时同步返回） */
typedef enum
{
    CAR_RESULT_OK = 0,
    CAR_ERROR_INVALID_COMMAND = -1,
    CAR_ERROR_UNAVAILABLE = -2,
    CAR_ERROR_QUEUE_FULL = -3,
    CAR_ERROR_NO_DIRECTION = -4,
} car_result_e;

/**
 * @brief 错误码对应的英文原因，用于日志与调用方判断。
 */
const char *car_control_result_reason(car_result_e result);

/**
 * @brief 启动循声控制任务（同时初始化 UART0 与 UART1）。
 *
 * 重复调用会被忽略并返回 0。
 *
 * @return int 0 表示任务已运行，-1 表示任务创建失败。
 */
int car_control_start(void);

/**
 * @brief 切换工作模式。
 *
 * 切到手动模式会立即取消正在进行的动作周期并下发停车。
 *
 * @param[in] mode 目标模式。
 * @return void
 */
void car_control_set_mode(car_mode_e mode);

/**
 * @brief 查询当前工作模式。
 *
 * @return car_mode_e 当前模式。
 */
car_mode_e car_control_get_mode(void);

/**
 * @brief 取声源角度快照。
 *
 * 返回最近一帧仍在 CAR_CFG_FRAME_TIMEOUT_MS 内的角度。
 * 该接口只读取本地缓存，不会把角度外发。
 *
 * @param[out] angle_tenths 输出角度，单位 0.1 度，[0, 3600)；可为 QOSA_NULL。
 * @return qosa_bool_t QOSA_TRUE 表示缓存有效，QOSA_FALSE 表示无可用角度。
 */
qosa_bool_t car_control_sound_angle(qosa_int32_t *angle_tenths);

/**
 * @brief 记录当前声源角度为"本次循声的朝向基准"。
 *
 * 调用方在需要固定朝向基准时调用；角度只在本机缓存。
 *
 * @return qosa_bool_t QOSA_TRUE 表示当前有可锁存的有效角度。
 */
qosa_bool_t car_control_latch_sound_angle(void);

/**
 * @brief 读取锁存的声源角度。
 *
 * @param[out] angle_tenths 输出角度，单位 0.1 度，[0, 3600)；可为 QOSA_NULL。
 * @return qosa_bool_t QOSA_TRUE 表示锁存角度仍有效。
 */
qosa_bool_t car_control_latched_angle(qosa_int32_t *angle_tenths);

/**
 * @brief 按锁存（无锁存时退化为最新）的声源角度执行一次动作周期。
 *
 * 与自动循声模式的周期完全一致；本函数立即返回。
 *
 * @return int 0 表示已执行，负值为 car_result_e 错误码（无声源方向、控制不可用等）。
 */
int car_control_seek_forward(void);

/**
 * @brief 按给定方向执行动作，并取消正在进行的动作周期。
 *
 * 指令集合与 UNO 固件一致：
 *   F 前进 / A 自动避障前进：直接前进 CAR_CFG_FORWARD_MS 后停车（等同角度 0）；
 *   R 右转 / L 左转：分别按 90 / 270 度对准后前进，等同自动循声周期；
 *   B 后退：不转向，直接倒车 CAR_CFG_FORWARD_MS 后停车；
 *   S 停车：立即停车；+ / - 加减速：立即下发，不改变运动状态。
 *
 * @param[in] cmd 指令字符。
 * @return int 0 表示已执行，负值为 car_result_e 错误码。
 */
int car_control_move(char cmd);

/**
 * @brief 取消动作周期并下发停车。
 *
 * @return int 0 表示成功，负值为 car_result_e 错误码。
 */
int car_control_stop(void);

#endif /* __CAR_CONTROL_H__ */