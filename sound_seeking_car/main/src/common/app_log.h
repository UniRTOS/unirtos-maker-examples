#ifndef __APP_LOG_H__
#define __APP_LOG_H__

/**
 * @file app_log.h
 * @brief 项目统一日志宏：所有日志自动加 APP_LOG_PREFIX 前缀，便于统一搜索与修改。
 *
 * 用法：APP_LOGI("[uart][tx] %d byte(s)", n); 输出 "[car][uart][tx] 1 byte(s)"。
 * 格式串必须是字符串字面量（与前缀在编译期拼接）。
 */

#include "qosa_log.h"

#ifndef QOS_LOG_TAG
#define QOS_LOG_TAG LOG_TAG_DEMO
#endif

#ifndef APP_LOG_PREFIX
#define APP_LOG_PREFIX "[car]"
#endif

#define APP_LOGE(fmt, ...) QLOGE(APP_LOG_PREFIX fmt, ##__VA_ARGS__)
#define APP_LOGW(fmt, ...) QLOGW(APP_LOG_PREFIX fmt, ##__VA_ARGS__)
#define APP_LOGI(fmt, ...) QLOGI(APP_LOG_PREFIX fmt, ##__VA_ARGS__)
#define APP_LOGD(fmt, ...) QLOGD(APP_LOG_PREFIX fmt, ##__VA_ARGS__)
#define APP_LOGV(fmt, ...) QLOGV(APP_LOG_PREFIX fmt, ##__VA_ARGS__)

#endif /* __APP_LOG_H__ */
