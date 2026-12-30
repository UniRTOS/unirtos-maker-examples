/**
 * @file inversion.h
 * @brief 持续倒置检测接口。
 *
 * @details
 * 用于识别「机体已经翻过来且持续一段时间」的失控状态，并锁存为需要停机。
 */

#ifndef DRONE_FLIGHT_INVERSION_H
#define DRONE_FLIGHT_INVERSION_H

/** 持续倒置检测状态。 */
typedef struct {
    unsigned int since_ms;  /**< 本轮倒置开始的时刻 */
    int pending;            /**< 1 表示已检测到倒置但尚未计时完成 */
    int latched;            /**< 1 表示已锁存为需要停机，只在重新上锁后解除 */
} drone_inversion_t;

/**
 * @brief 清除倒置检测的计时和锁存状态。
 *
 * @param state 倒置检测状态。
 */
void drone_inversion_init(drone_inversion_t *state);

/**
 * @brief 判断机体是否持续倒置并应触发停机。
 *
 * @param state 倒置检测状态。
 * @param body_up_z 机体向上轴在世界系中的 Z 分量，有效范围 [-1.01, 1.01]。
 * @param armed 解锁标志。
 * @param now_ms 当前系统毫秒时间。
 * @return 1 表示可以继续运行，0 表示应停机或输入无效。
 * @note 低于 -0.7 持续 1500 ms 即锁存，且不会自动解除。
 */
int drone_inversion_update(drone_inversion_t *state, float body_up_z, int armed, unsigned int now_ms);

#endif