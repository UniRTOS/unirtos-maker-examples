/**
 * @file tuning.h
 * @brief 在线调参参数表。
 *
 * @details
 * 把 PID 增益、积分限幅、滤波截止频率、角度环 P、最大倾角与配平统一登记为
 * 「名称 + 范围」表，供串口 PG/PV 命令读写。仅允许在上锁时修改，修改成功后
 * 清除 PID 历史，避免旧积分带着新增益继续输出。参数只保存在 RAM，重启恢复默认。
 */

#ifndef DRONE_FLIGHT_TUNING_H
#define DRONE_FLIGHT_TUNING_H

#include "flight/runtime.h"

/** drone_tuning_set() 的返回码。 */
enum {
    DRONE_TUNING_OK = 0,        /**< 已生效 */
    DRONE_TUNING_UNKNOWN = -1,  /**< 参数编号不存在 */
    DRONE_TUNING_RANGE = -2,    /**< 超出允许范围，原值不变 */
    DRONE_TUNING_ARMED = -3     /**< 已解锁，拒绝修改 */
};

/**
 * @brief 获取参数总数。
 *
 * @return 参数表条目数。
 */
unsigned int drone_tuning_count(void);

/**
 * @brief 获取参数名称。
 *
 * @param index 参数编号。
 * @return 大写名称；编号越界时返回 0。
 */
const char *drone_tuning_name(unsigned int index);

/**
 * @brief 按名称查找参数编号（区分大小写，名称均为大写）。
 *
 * @param name 以零结尾的名称。
 * @return 参数编号；未找到返回 -1。
 */
int drone_tuning_find(const char *name);

/**
 * @brief 获取参数允许范围。
 *
 * @param index 参数编号，越界时输出 0。
 * @param minimum 输出下限。
 * @param maximum 输出上限。
 */
void drone_tuning_range(unsigned int index, float *minimum, float *maximum);

/**
 * @brief 读取参数当前值。
 *
 * @param runtime 飞控状态。
 * @param index 参数编号。
 * @param value 输出当前值。
 * @return 0 表示成功，-1 表示编号越界或参数为空。
 */
int drone_tuning_get(const drone_runtime_t *runtime, unsigned int index, float *value);

/**
 * @brief 修改参数并清除控制器历史。
 *
 * @param runtime 飞控状态。
 * @param index 参数编号。
 * @param value 新值，必须位于允许范围内。
 * @return DRONE_TUNING_* 返回码。
 */
int drone_tuning_set(drone_runtime_t *runtime, unsigned int index, float value);

#endif
