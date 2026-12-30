/**
 * @file mixer.h
 * @brief 四轴混控接口与电机索引定义。
 *
 * @details
 * 电机索引顺序为后左、后右、前右、前左，与 PWM 通道和引脚配置一一对应。
 */

#ifndef DRONE_FLIGHT_MIXER_H
#define DRONE_FLIGHT_MIXER_H

/** 电机索引，顺序与 PWM 通道和板级引脚配置一一对应。 */
enum {
    DRONE_MOTOR_RL = 0,   /**< 后左 */
    DRONE_MOTOR_RR,       /**< 后右 */
    DRONE_MOTOR_FR,       /**< 前右 */
    DRONE_MOTOR_FL,       /**< 前左 */
    DRONE_MOTOR_COUNT     /**< 电机总数，固定为 4 */
};

/**
 * @brief 把总推力和三轴力矩分配到四个电机。
 *
 * @param motors 输出数组，按 RL、RR、FR、FL 排列。
 * @param armed 解锁标志，0 表示强制输出全零。
 * @param thrust 总推力，范围 [0, 1]。
 * @param roll 横滚力矩。
 * @param pitch 俯仰力矩。
 * @param yaw 偏航力矩。
 * @note 任一输入越界时四路输出全部归零。
 */
void drone_mixer_update(float motors[DRONE_MOTOR_COUNT], int armed, float thrust,
                        float roll, float pitch, float yaw);

#endif