/**
 * @file board_io.h
 * @brief 模组 GPIO 电压域配置接口。
 *
 * @details
 * IMU 与 PWM 的电平依赖模组 IO 电压域，上电后必须先调用本接口。
 */

#ifndef DRONE_BOARD_IO_H
#define DRONE_BOARD_IO_H
int drone_board_io_init(void);
#endif