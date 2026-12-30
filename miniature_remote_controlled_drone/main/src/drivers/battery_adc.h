/**
 * @file battery_adc.h
 * @brief 电池电压 ADC 采样接口。
 *
 * @details
 * 读取一次 ADC 并按板级分压比例换算成毫伏。当前板级默认关闭电池监测。
 */

#ifndef DRONE_BATTERY_ADC_H
#define DRONE_BATTERY_ADC_H

int drone_battery_adc_read_mv(int *voltage_mv);

#endif