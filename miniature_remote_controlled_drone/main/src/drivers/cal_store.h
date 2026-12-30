/**
 * @file cal_store.h
 * @brief 六面加速度校准结果的 NV（VFS 文件）存取。
 */

#ifndef DRONE_DRIVERS_CAL_STORE_H
#define DRONE_DRIVERS_CAL_STORE_H

#include "flight/imu_processing.h"

/**
 * @brief 从 NV 读取加速度校准。
 *
 * @param calibration 成功时写入偏置、比例并置位 accel_ready；失败时不修改。
 * @return 0 表示读到有效记录，-1 表示文件不存在或记录无效。
 */
int drone_cal_store_load(drone_imu_calibration_t *calibration);

/**
 * @brief 把已完成的加速度校准写入 NV。
 *
 * @details 直接写正式文件并 fsync，写后读回校验，校验通过才返回 0；失败输出具体步骤日志。
 * 加载时仍兼容旧固件留下的临时文件。
 *
 * @param calibration 校准状态，accel_ready 必须为 1。
 * @return 0 表示成功，-1 表示失败。
 */
int drone_cal_store_save(const drone_imu_calibration_t *calibration);

#endif
