/**
 * @file battery.c
 * @brief 电池保护判定实现。
 *
 * @details
 * 把电压采样转换成解锁允许、低压告警和临界锁存三种结论。临界保护需要
 * 连续 900 ms 低于 3000 mV 才触发，避免瞬时压降造成误停机。
 */

#include "flight/battery.h"

/**
 * @brief 初始化电池保护状态。
 *
 * @param battery 待初始化的电池状态。
 */
void drone_battery_init(drone_battery_t *battery)
{
    drone_battery_t initial = { 0 };
    *battery = initial;
}

/**
 * @brief 依据电压与解锁状态更新电池保护。
 *
 * @details
 * 采样无效或电压超出 [0.5V, 4.5V] 时判定传感器异常并清空待定计时。
 * 未解锁时电压低于 3500 mV 禁止解锁；解锁后低于 3000 mV 持续 900 ms
 * 触发锁存保护，锁存只在重新上锁后解除。当前工程默认关闭电池监测，
 * 该逻辑只有在 BOARD_BATTERY_MONITOR_ENABLED 打开且分压硬件已校准时生效。
 *
 * @param battery 电池状态。
 * @param voltage_mv 电池电压，单位 mV。
 * @param sensor_valid 采样是否有效，0 表示读失败。
 * @param armed 解锁标志。
 * @param now_ms 采样时间。
 * @return 1 表示允许解锁或继续飞行，0 表示应禁止。
 */
int drone_battery_update(drone_battery_t *battery, int voltage_mv, int sensor_valid,
                         int armed, unsigned int now_ms)
{
    if (!battery) return 0;
    battery->ready = 0;
    if (!sensor_valid || voltage_mv < 500 || voltage_mv > 4500) {
        battery->warning = 1;
        battery->low_pending = 0;
        return 0;
    }
    battery->warning = voltage_mv < 3300;
    if (!armed) {
        battery->critical_latched = 0;
        battery->low_pending = 0;
        battery->ready = voltage_mv >= 3500;
        return battery->ready;
    }
    if (battery->critical_latched) return 0;
    if (voltage_mv < 3000) {
        if (!battery->low_pending) {
            battery->low_pending = 1;
            battery->low_since_ms = now_ms;
        } else if (now_ms - battery->low_since_ms >= 900u) {
            battery->critical_latched = 1;
            return 0;
        }
    } else {
        battery->low_pending = 0;
    }
    battery->ready = 1;
    return 1;
}