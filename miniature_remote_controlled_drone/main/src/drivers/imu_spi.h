/**
 * @file imu_spi.h
 * @brief IMU SPI 总线与片选管理接口。
 *
 * @details
 * 对外只暴露打开和关闭两个动作，内部负责引脚复用、SPI 模式设置以及
 * 软件片选 GPIO 的建立。
 */

#ifndef DRONE_IMU_SPI_H
#define DRONE_IMU_SPI_H

#include "drivers/mpu6500.h"

/**
 * @brief 配置 SPI 引脚与模式，随后初始化 MPU。
 *
 * @param imu 输出驱动状态和错误信息。不能为空。
 * @return 0 表示 MPU 就绪，否则返回 DRONE_IMU_ERR_* 阶段错误码。
 */
int drone_imu_spi_open(drone_imu_t *imu);

/**
 * @brief 关闭 SPI 端口并把片选恢复到空闲高电平。
 *
 * @param imu IMU 状态，可为空。
 */
void drone_imu_spi_close(drone_imu_t *imu);

#endif