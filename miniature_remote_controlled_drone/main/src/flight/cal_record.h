/**
 * @file cal_record.h
 * @brief 六面加速度校准结果的持久化记录编解码。
 *
 * @details
 * 只负责把偏置与比例打包成带魔数、版本和 CRC32 的定长小端字节流，以及
 * 反向校验解包；不涉及文件系统，便于主机单元测试。
 */

#ifndef DRONE_FLIGHT_CAL_RECORD_H
#define DRONE_FLIGHT_CAL_RECORD_H

#include "flight/imu_processing.h"

#define DRONE_CAL_RECORD_SIZE 36u

/**
 * @brief 把已完成的加速度校准编码为持久化记录。
 *
 * @param calibration 校准状态，accel_ready 必须为 1。
 * @param record 输出缓冲，长度 DRONE_CAL_RECORD_SIZE。
 * @return 0 表示成功，-1 表示参数为空或校准未完成。
 */
int drone_cal_record_encode(const drone_imu_calibration_t *calibration, unsigned char record[DRONE_CAL_RECORD_SIZE]);

/**
 * @brief 校验并解码持久化记录，成功时写入偏置、比例并置位 accel_ready。
 *
 * @param record 记录字节流。
 * @param length 实际读到的长度。
 * @param calibration 校准状态；失败时不修改。
 * @return 0 表示成功，-1 表示长度、魔数、版本、CRC 或取值范围不合法。
 */
int drone_cal_record_decode(const unsigned char *record, unsigned int length, drone_imu_calibration_t *calibration);

#endif
