/**
 * @file motors.h
 * @brief 四路电机 PWM 驱动接口。
 *
 * @details
 * 包含通道打开/关闭、推力写入，以及用于台架验证的单路与四路满速测试。
 * 台架测试接口不参与飞控闭环，仅供拆桨验证 PWM 波形与转向使用。
 */

#ifndef DRONE_MOTORS_H
#define DRONE_MOTORS_H

#include "flight/mixer.h"

/**
 * @brief 关闭已打开的四路电机 PWM 并结束台架测试。
 */
void drone_motors_close(void);

/**
 * @brief 复用电机引脚并初始化四路零占空比 PWM。
 *
 * @return 0 表示四路全部就绪，-1 表示配置非法或平台调用失败。
 */
int drone_motors_open(void);

/**
 * @brief 按归一化推力更新四路 PWM 占空比。
 *
 * @param motors 按 RL、RR、FR、FL 排列的推力数组，取值 [0, 1]。不能为空。
 * @return 0 表示成功，-1 表示参数为空、通道未就绪或 PWM 故障。
 */
int drone_motors_write(const float motors[DRONE_MOTOR_COUNT]);

/**
 * @brief 单路满占空比台架测试，阻塞 BOARD_MOTOR_TEST_PULSE_MS 后归零。
 *
 * @param motor_index 电机数组下标，范围 [0, DRONE_MOTOR_COUNT)。
 * @return 0 表示完成并已归零，-1 表示通道未就绪或写入失败。
 * @note 调用方必须先上锁并拆除全部桨叶。
 */
int drone_motors_test_single(unsigned int motor_index);

/**
 * @brief 启动四路满占空比台架测试，由 tick 到期停止。
 *
 * @param now_ms 启动时刻的系统毫秒时间。
 * @return 0 表示已启动，-1 表示已在测试中或写入失败。
 * @note 调用方必须先上锁并拆除全部桨叶；非阻塞实现允许主循环继续响应急停。
 */
int drone_motors_test_all_start(unsigned int now_ms);

/**
 * @brief 检查四路台架测试是否到期并停止。
 *
 * @param now_ms 当前系统毫秒时间，支持无符号回绕。
 * @return 1 表示本次到期并已停止，0 表示未到期或未在测试，-1 表示停止失败。
 */
int drone_motors_test_all_tick(unsigned int now_ms);

/**
 * @brief 提前结束四路台架测试并写入零占空比。
 *
 * @return 0 表示已停止或本就空闲，-1 表示写零失败。
 */
int drone_motors_test_all_stop(void);

/**
 * @brief 查询四路台架测试是否正在进行。
 *
 * @return 1 表示正在测试，0 表示空闲。
 */
int drone_motors_test_all_active(void);

#endif