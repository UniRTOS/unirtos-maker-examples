/**
 * @file tuning.c
 * @brief 在线调参参数表实现。
 *
 * @details
 * 参数按编号通过 switch 映射到 drone_runtime_t 内的字段，不依赖 offsetof，
 * 便于在 -nostdinc 主机测试下编译。范围取「原版默认值的合理扫描区间」并留余量，
 * 只用于挡住明显的误输入，不代表这些值都可以安全试飞。
 */

#include "flight/tuning.h"

typedef struct {
    const char *name;
    float minimum;
    float maximum;
} tuning_entry_t;

static const tuning_entry_t entries[] = {
    { "ANG_P", 0.0f, 30.0f },      /* roll/pitch angle P */
    { "ANG_YP", 0.0f, 30.0f },
    { "R_P", 0.0f, 1.0f }, { "R_I", 0.0f, 1.0f }, { "R_D", 0.0f, 0.05f },
    { "R_WU", 0.0f, 1.0f }, { "R_DFC", 0.0f, 200.0f },
    { "P_P", 0.0f, 1.0f }, { "P_I", 0.0f, 1.0f }, { "P_D", 0.0f, 0.05f },
    { "P_WU", 0.0f, 1.0f }, { "P_DFC", 0.0f, 200.0f },
    { "Y_P", 0.0f, 2.0f }, { "Y_I", 0.0f, 1.0f }, { "Y_D", 0.0f, 0.1f },
    { "Y_WU", 0.0f, 1.0f }, { "Y_DFC", 0.0f, 200.0f },
    { "RATE_FC", 0.0f, 200.0f },
    { "ACC_W", 0.0f, 50.0f },
    { "TILT", 0.05f, 0.8f },
    { "TRIM_R", -0.1f, 0.1f },
    { "TRIM_P", -0.1f, 0.1f },
    { "P_TOF", -0.1f, 0.1f },
    { "I_THR", 0.0f, 0.9f },
    { "ACC_WF", 0.0f, 10.0f },
    { "R_TOF", -0.1f, 0.1f }
};

#define TUNING_COUNT (sizeof(entries) / sizeof(entries[0]))

/**
 * @brief 把参数编号映射为运行时字段地址。
 *
 * @param runtime 飞控状态。
 * @param index 参数编号。
 * @return 字段地址；编号越界返回 0。
 */
static float *field(drone_runtime_t *runtime, unsigned int index)
{
    drone_controller_t *c = &runtime->controller;
    drone_pid_t *pids[3] = { &c->roll_rate, &c->pitch_rate, &c->yaw_rate };
    if (index == 0u) return &c->angle_p_rp;
    if (index == 1u) return &c->angle_p_yaw;
    if (index < 17u) {
        drone_pid_t *pid = pids[(index - 2u) / 5u];
        switch ((index - 2u) % 5u) {
        case 0: return &pid->proportional;
        case 1: return &pid->integral_gain;
        case 2: return &pid->derivative_gain;
        case 3: return &pid->integral_limit;
        default: return &pid->derivative_cutoff_hz;
        }
    }
    switch (index) {
    case 17: return &runtime->estimator.rate_cutoff_hz;
    case 18: return &runtime->estimator.acc_weight_per_s;
    case 19: return &c->tilt_max;
    case 20: return &c->trim_roll;
    case 21: return &c->trim_pitch;
    case 22: return &c->pitch_torque_offset;
    case 23: return &c->integral_throttle;
    case 24: return &runtime->estimator.acc_weight_flight_per_s;
    case 25: return &c->roll_torque_offset;
    default: return 0;
    }
}

/**
 * @brief 比较两个以零结尾的字符串。
 *
 * @param left 字符串，不能为空。
 * @param right 字符串，不能为空。
 * @return 1 表示相等。
 */
static int same(const char *left, const char *right)
{
    while (*left && *left == *right) { ++left; ++right; }
    return *left == *right;
}

unsigned int drone_tuning_count(void)
{
    return (unsigned int)TUNING_COUNT;
}

const char *drone_tuning_name(unsigned int index)
{
    return index < TUNING_COUNT ? entries[index].name : 0;
}

int drone_tuning_find(const char *name)
{
    unsigned int index;
    if (!name) return -1;
    for (index = 0; index < TUNING_COUNT; ++index)
        if (same(name, entries[index].name)) return (int)index;
    return -1;
}

void drone_tuning_range(unsigned int index, float *minimum, float *maximum)
{
    *minimum = index < TUNING_COUNT ? entries[index].minimum : 0.0f;
    *maximum = index < TUNING_COUNT ? entries[index].maximum : 0.0f;
}

int drone_tuning_get(const drone_runtime_t *runtime, unsigned int index, float *value)
{
    float *target;
    if (!runtime || !value || index >= TUNING_COUNT) return -1;
    target = field((drone_runtime_t *)runtime, index);
    if (!target) return -1;
    *value = *target;
    return 0;
}

int drone_tuning_set(drone_runtime_t *runtime, unsigned int index, float value)
{
    float *target;
    if (!runtime || index >= TUNING_COUNT || !(target = field(runtime, index))) return DRONE_TUNING_UNKNOWN;
    if (runtime->safety.armed) return DRONE_TUNING_ARMED;
    if (!(value >= entries[index].minimum && value <= entries[index].maximum)) return DRONE_TUNING_RANGE;
    *target = value;
    drone_controller_reset(&runtime->controller);
    return DRONE_TUNING_OK;
}
