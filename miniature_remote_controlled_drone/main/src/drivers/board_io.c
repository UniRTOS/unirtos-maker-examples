/**
 * @file board_io.c
 * @brief 按板级配置设置模组 GPIO 电压域。
 *
 * @details
 * 只做一件事：把 BOARD_IO_VOLTAGE_MV 映射到平台的电压域枚举。电压域
 * 设置错误会直接影响 SPI 电平识别，表现为 IMU 读回 0xFF 或 0x00。
 */

#include "drivers/board_io.h"
#include "board_config.h"
#include "qosa_dev_eigen.h"

/**
 * @brief 按板级配置设置模组 GPIO 电压域。
 *
 * @details
 * 与 IMU、PWM 的电平直接相关：电平域选错时 IMU 读回 0xFF/0x00。当前只支持
 * 1.8 V 和 3.3 V 两档，其余取值一律视为配置错误。
 *
 * @return 0 表示设置成功，-1 表示电压值不受支持或平台调用失败。
 */
int drone_board_io_init(void)
{
    if (BOARD_IO_VOLTAGE_MV == 1800)
        return qosa_gpio_set_voltage(VOL_1_80V) == QOSA_GPIO_SUCCESS ? 0 : -1;
    if (BOARD_IO_VOLTAGE_MV == 3300)
        return qosa_gpio_set_voltage(VOL_3_30V) == QOSA_GPIO_SUCCESS ? 0 : -1;
    return -1;
}