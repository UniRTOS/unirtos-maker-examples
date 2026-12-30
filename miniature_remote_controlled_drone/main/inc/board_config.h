/**
 * @file board_config.h
 * @brief 板级硬件配置（引脚、复用、量程、安全开关）。
 *
 * @details
 * 所有板级差异都集中在本文件，驱动层不再出现魔术数字。修改引脚或
 * 电压域前请先核对模组手册：电机四路必须是 PWM0 至 PWM3 可用的引脚，
 * IMU 片选必须支持切换为 GPIO 输出，否则软件片选方案无法工作。
 *
 * 安全相关开关默认按「台架调试」配置：允许无硬件看门狗运行、关闭电池监测、
 * 保留 10% 怠速推力以贴近原机行为。上真机前必须逐项复核。
 */

#ifndef DRONE_BOARD_CONFIG_H
#define DRONE_BOARD_CONFIG_H

#define BOARD_MOTOR_RL_PIN             (30)
#define BOARD_MOTOR_RR_PIN             (31)
#define BOARD_MOTOR_FR_PIN             (32)
#define BOARD_MOTOR_FL_PIN             (33)
#define BOARD_MOTOR_RL_PWM_CHANNEL     (0)
#define BOARD_MOTOR_RR_PWM_CHANNEL     (1)
#define BOARD_MOTOR_FR_PWM_CHANNEL     (2)
#define BOARD_MOTOR_FL_PWM_CHANNEL     (3)
#define BOARD_MOTOR_RL_PIN_FUNC        (5)
#define BOARD_MOTOR_RR_PIN_FUNC        (5)
#define BOARD_MOTOR_FR_PIN_FUNC        (5)
#define BOARD_MOTOR_FL_PIN_FUNC        (5)
#define BOARD_MOTOR_PWM_FREQUENCY_HZ   (78000)
#define BOARD_MOTOR_PWM_PRESCALER      (1)
#define BOARD_MOTOR_TEST_PULSE_MS      (2000u)
#define BOARD_MOTOR_OUTPUT_ENABLED     (1)
/* Armed motor output while throttle < 5%: 0 = motors stay still; 0.10f = original XW-Drone idle spin. */
#define BOARD_MOTOR_IDLE_THRUST        (0.10f)
#define BOARD_FLIGHT_ARM_ENABLED       (1)
#define BOARD_HARDWARE_WATCHDOG_VERIFIED (0)
#define BOARD_BENCH_TEST_WITHOUT_WATCHDOG (1)
#define BOARD_IO_VOLTAGE_MV             (3300)

#define BOARD_IMU_SPI_PORT             (0)
#define BOARD_IMU_SPI_CS_PIN           (66)
#define BOARD_IMU_SPI_CS_GPIO          (8)
#define BOARD_IMU_SPI_MOSI_PIN         (67)
#define BOARD_IMU_SPI_MISO_PIN         (28)
#define BOARD_IMU_SPI_SCK_PIN          (29)
#define BOARD_IMU_SPI_CS_PIN_FUNC      (0)
#define BOARD_IMU_SPI_MOSI_PIN_FUNC    (1)
#define BOARD_IMU_SPI_MISO_PIN_FUNC    (1)
#define BOARD_IMU_SPI_SCK_PIN_FUNC     (1)
#define BOARD_IMU_M00                  (0)
#define BOARD_IMU_M01                  (1)
#define BOARD_IMU_M02                  (0)
#define BOARD_IMU_M10                  (-1)
#define BOARD_IMU_M11                  (0)
#define BOARD_IMU_M12                  (0)
#define BOARD_IMU_M20                  (0)
#define BOARD_IMU_M21                  (0)
#define BOARD_IMU_M22                  (1)
#define BOARD_IMU_CS_SELFTEST_MS       (500u)
#define BOARD_IMU_CS_SELFTEST_PULSES   (3u)

#ifndef BOARD_CALIBRATION_UART_ENABLED
#define BOARD_CALIBRATION_UART_ENABLED (0)
#endif
#define BOARD_CALIBRATION_UART_PORT     (1)
#define BOARD_CALIBRATION_UART_TX_PIN   (18)
#define BOARD_CALIBRATION_UART_RX_PIN   (17)
#define BOARD_CALIBRATION_UART_PIN_FUNC (1)
#define BOARD_CALIBRATION_UART_BAUD    (115200)

#define BOARD_BATTERY_ADC_CHANNEL      (-1)
#define BOARD_BATTERY_MONITOR_ENABLED  (0)
#define BOARD_BATTERY_ADC_SCALE        (0)
#define BOARD_BATTERY_DIVIDER_NUM      (1)
#define BOARD_BATTERY_DIVIDER_DEN      (1)
#define BOARD_STATUS_LED_PIN           (-1)

#endif