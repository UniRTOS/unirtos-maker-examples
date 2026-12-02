#ifndef __APP_TIME_H__
#define __APP_TIME_H__

#include "qosa_def.h"
#include "qosa_rtc.h"

/**
 * @file app_time.h
 * @brief 毫秒级时间工具，供各任务统一取时与超时判断。
 */

/**
 * @brief 取当前系统毫秒计数。溢出回绕由调用方用有符号差值比较处理。
 *
 * @return qosa_uint32_t 毫秒计数。
 */
static inline qosa_uint32_t app_now_ms(void)
{
#if defined(CONFIG_QOSA_SYS_TICK_PER_SECOND) && (CONFIG_QOSA_SYS_TICK_PER_SECOND > 0)
    return qosa_get_system_tick_cnt() * (1000 / CONFIG_QOSA_SYS_TICK_PER_SECOND);
#else
    return qosa_get_system_tick_cnt();
#endif
}

/**
 * @brief 判断从 base 起是否已到达 timeout_ms。
 *
 * @param[in] base 起始毫秒计数。
 * @param[in] timeout_ms 超时时长。
 * @return qosa_bool_t QOSA_TRUE 表示已超时。
 */
static inline qosa_bool_t app_ms_reached(qosa_uint32_t base, qosa_uint32_t timeout_ms)
{
    return ((qosa_int32_t)(app_now_ms() - base - timeout_ms) >= 0) ? QOSA_TRUE : QOSA_FALSE;
}

#endif /* __APP_TIME_H__ */
