/**
 * @file battery.h
 * @brief 电池保护判定接口。
 *
 * @details
 * 把电压采样转换成解锁允许、低压告警和临界锁存三种结论。
 */

#ifndef DRONE_FLIGHT_BATTERY_H
#define DRONE_FLIGHT_BATTERY_H

/** 电池保护状态。 */
typedef struct {
    unsigned int low_since_ms;  /**< 本轮低压开始的时刻 */
    int low_pending;            /**< 1 表示已低于临界电压但尚未计时完成 */
    int critical_latched;       /**< 1 表示已锁存为临界，只在重新上锁后解除 */
    int warning;                /**< 1 表示电压偏低，仅提示不禁飞 */
    int ready;                  /**< 1 表示电压满足解锁条件 */
} drone_battery_t;

/**
 * @brief 初始化电池保护状态。
 *
 * @param battery 待初始化的电池状态。
 */
void drone_battery_init(drone_battery_t *battery);

/**
 * @brief 依据电压与解锁状态更新电池保护。
 *
 * @param battery 电池状态。
 * @param voltage_mv 电池电压，单位 mV。
 * @param sensor_valid 采样是否有效，0 表示读失败。
 * @param armed 解锁标志。
 * @param now_ms 采样时间。
 * @return 1 表示允许解锁或继续飞行，0 表示应禁止。
 * @note 采样无效或电压超出 [0.5V, 4.5V] 判为传感器异常；解锁后低于 3000 mV
 *       持续 900 ms 触发锁存保护。
 */
int drone_battery_update(drone_battery_t *battery, int voltage_mv, int sensor_valid,
                         int armed, unsigned int now_ms);

#endif