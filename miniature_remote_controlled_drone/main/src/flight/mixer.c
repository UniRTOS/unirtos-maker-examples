/**
 * @file mixer.c
 * @brief 四轴 X 型混控实现。
 *
 * @details
 * 把总推力和三轴力矩按符号表分配到四个电机，每路结果限制在 [0, 1]。
 * 未解锁或任一输入越界时四路全部输出 0，保证异常输入不会驱动电机。
 */

#include "flight/mixer.h"

/**
 * @brief 将单路推力限制到 [0, 1]。
 *
 * @param value 未经限制的推力值。
 * @return 限幅后的推力。
 */
static float clamp_motor(float value)
{
    if (value < 0.0f) return 0.0f;
    if (value > 1.0f) return 1.0f;
    return value;
}

/**
 * @brief 把总推力和三轴力矩分配到四个电机。
 *
 * @details
 * 未解锁、推力越界或任一转矩超出 [-10000, 10000] 时，直接输出四路 0，
 * 保证异常输入不会驱动电机。分配采用 X 型四轴符号表：
 * 后左 +roll +pitch -yaw，后右 -roll +pitch +yaw，
 * 前右 -roll -pitch -yaw，前左 +roll -pitch +yaw。
 *
 * @param motors 输出数组，按 RL、RR、FR、FL 排列。
 * @param armed 解锁标志，0 表示强制停机。
 * @param thrust 总推力，范围 [0, 1]。
 * @param roll 横滚力矩。
 * @param pitch 俯仰力矩。
 * @param yaw 偏航力矩。
 */
void drone_mixer_update(float motors[DRONE_MOTOR_COUNT], int armed, float thrust,
                        float roll, float pitch, float yaw)
{
    if (!armed || !(thrust >= 0.0f && thrust <= 1.0f) ||
        !(roll >= -10000.0f && roll <= 10000.0f) || !(pitch >= -10000.0f && pitch <= 10000.0f) ||
        !(yaw >= -10000.0f && yaw <= 10000.0f)) {
        for (int index = 0; index < DRONE_MOTOR_COUNT; ++index) motors[index] = 0.0f;
        return;
    }

    motors[DRONE_MOTOR_RL] = clamp_motor(thrust + roll + pitch - yaw);
    motors[DRONE_MOTOR_RR] = clamp_motor(thrust - roll + pitch + yaw);
    motors[DRONE_MOTOR_FR] = clamp_motor(thrust - roll - pitch - yaw);
    motors[DRONE_MOTOR_FL] = clamp_motor(thrust + roll - pitch + yaw);
}