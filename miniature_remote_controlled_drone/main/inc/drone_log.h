/**
 * @file drone_log.h
 * @brief 统一日志前缀宏。
 *
 * @details
 * 把 QLOGx 包装成 CAR_LOGx 并固定加上 "[drone]" 前缀，方便在串口日志里
 * 区分飞控模块与其他系统模块的输出。
 */

#ifndef DRONE_LOG_H
#define DRONE_LOG_H

#include "qosa_log.h"

#ifndef QOS_LOG_TAG
#define QOS_LOG_TAG LOG_TAG_DEMO
#endif
#define CAR_LOGE(fmt, ...) QLOGE("[drone]" fmt, ##__VA_ARGS__)
#define CAR_LOGW(fmt, ...) QLOGW("[drone]" fmt, ##__VA_ARGS__)
#define CAR_LOGI(fmt, ...) QLOGI("[drone]" fmt, ##__VA_ARGS__)
#define CAR_LOGD(fmt, ...) QLOGD("[drone]" fmt, ##__VA_ARGS__)
#define CAR_LOGV(fmt, ...) QLOGV("[drone]" fmt, ##__VA_ARGS__)

#endif