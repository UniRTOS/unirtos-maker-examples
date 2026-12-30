/**
 * @file battery_adc.c
 * @brief 电池电压 ADC 采样与分压换算。
 *
 * @details
 * 换算全部使用整数运算，避免引入浮点。分压比例由 BOARD_BATTERY_DIVIDER_NUM
 * 与 BOARD_BATTERY_DIVIDER_DEN 给出，选值必须保证最大电池电压分压后不超过
 * ADC 量程上限，否则读数会饱和。
 */

#include "drivers/battery_adc.h"
#include "board_config.h"
#include "qosa_adc.h"

/**
 * @brief 读取一次电池 ADC 并按板级分压比例换算电压。
 *
 * @details
 * 换算是整数运算：电池电压 = 引脚电压 * BOARD_BATTERY_DIVIDER_NUM /
 * BOARD_BATTERY_DIVIDER_DEN。当前板级默认关闭电池监测（通道为 -1），
 * 函数会直接返回失败，飞控据此跳过电池保护判定。
 *
 * @param voltage_mv 输出电池电压，单位 mV。不能为空。
 * @return 0 表示成功，-1 表示参数非法、电池监测未启用或 ADC 调用失败。
 */
int drone_battery_adc_read_mv(int *voltage_mv)
{
    qosa_adc_aux_scale_e scale = (qosa_adc_aux_scale_e)BOARD_BATTERY_ADC_SCALE;
    int input_mv = 0;
    long long calculated;
    if (!voltage_mv || BOARD_BATTERY_ADC_CHANNEL < 0 || BOARD_BATTERY_ADC_CHANNEL >= QOSA_ADC_CHANNEL_MAX ||
        BOARD_BATTERY_ADC_SCALE < 0 || BOARD_BATTERY_ADC_SCALE > 4 ||
        BOARD_BATTERY_DIVIDER_NUM <= 0 || BOARD_BATTERY_DIVIDER_DEN <= 0) return -1;
    if (qosa_adc_ioctl((qosa_adc_channel_e)BOARD_BATTERY_ADC_CHANNEL, QOSA_ADC_IOCTL_SET_SCALE, &scale) != QOSA_ADC_SUCCESS ||
        qosa_adc_get_volt((qosa_adc_channel_e)BOARD_BATTERY_ADC_CHANNEL, &input_mv) != QOSA_ADC_SUCCESS || input_mv < 0) return -1;
    calculated = (long long)input_mv * BOARD_BATTERY_DIVIDER_NUM / BOARD_BATTERY_DIVIDER_DEN;
    if (calculated < 0 || calculated > 10000) return -1;
    *voltage_mv = (int)calculated;
    return 0;
}