/**
 * @file lpf.h
 * @brief 一阶低通滤波系数换算。
 *
 * @details
 * 一阶 IIR y += alpha * (x - y) 的截止频率与采样间隔强耦合，同一 alpha 在
 * 1 kHz 与 200 Hz 上对应完全不同的滤波器。这里按 alpha = 1 - exp(-2*pi*fc*dt)
 * 换算，使截止频率不随控制周期变化。
 */

#ifndef DRONE_FLIGHT_LPF_H
#define DRONE_FLIGHT_LPF_H

#include <math.h>

/**
 * @brief 由截止频率和采样间隔计算一阶低通系数。
 *
 * @param cutoff_hz 截止频率，单位 Hz；小于等于 0 表示不滤波。
 * @param dt 采样间隔，单位秒。
 * @return 取值 [0, 1] 的滤波系数，1 表示直通。
 */
static inline float drone_lpf_alpha(float cutoff_hz, float dt)
{
    float alpha;
    if (!(cutoff_hz > 0.0f) || !(dt > 0.0f)) return 1.0f;
    alpha = 1.0f - expf(-6.28318531f * cutoff_hz * dt);
    if (alpha < 0.0f) return 0.0f;
    return alpha > 1.0f ? 1.0f : alpha;
}

#endif
