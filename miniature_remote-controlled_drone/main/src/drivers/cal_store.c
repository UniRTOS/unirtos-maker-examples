/**
 * @file cal_store.c
 * @brief 六面加速度校准结果的 NV 存取实现（UniRTOS VFS）。
 *
 * @details 用法参照 uniclaw_unirtos 的 ucport/cli_config：qosa_vfs_open/read/write，数据放在 /data 下。
 */

#include "drivers/cal_store.h"
#include "flight/cal_record.h"
#include "drone_log.h"
#include "qosa_virtual_file.h"

#define CAL_STORE_DIR "/data"
#define CAL_STORE_FILE CAL_STORE_DIR "/drone_cal.bin"
#define CAL_STORE_TEMP CAL_STORE_DIR "/drone_cal.tmp"

/**
 * @brief 读取并校验一个记录文件。
 *
 * @param path 文件路径。
 * @param calibration 输出校准。
 * @return 0 表示有效，-1 表示无效。
 */
static int load_file(const char *path, drone_imu_calibration_t *calibration)
{
    unsigned char record[DRONE_CAL_RECORD_SIZE + 1u];
    qosa_ssize_t length;
    qosa_int32_t fd = qosa_vfs_open(path, QOSA_VFS_O_RDONLY);
    if (fd < 0) return -1;
    length = qosa_vfs_read(fd, record, sizeof(record));
    (void)qosa_vfs_close(fd);
    if (length < 0) return -1;
    return drone_cal_record_decode(record, (unsigned int)length, calibration);
}

int drone_cal_store_load(drone_imu_calibration_t *calibration)
{
    if (!calibration) return -1;
    if (load_file(CAL_STORE_FILE, calibration) == 0) return 0;
    return load_file(CAL_STORE_TEMP, calibration);
}

int drone_cal_store_save(const drone_imu_calibration_t *calibration)
{
    unsigned char record[DRONE_CAL_RECORD_SIZE];
    drone_imu_calibration_t verify;
    qosa_ssize_t written;
    qosa_int32_t fd;
    int rc;
    if (drone_cal_record_encode(calibration, record) != 0) return -1;
    (void)qosa_vfs_mkdir(CAL_STORE_DIR, 0755); /* may already exist or be a mount point */
    /* Write the main file directly: this platform's VFS may not support rename,
     * and the old unlink+rename flow silently lost the record. */
    fd = qosa_vfs_open(CAL_STORE_FILE, QOSA_VFS_O_WRONLY | QOSA_VFS_O_CREAT | QOSA_VFS_O_TRUNC);
    if (fd < 0) {
        CAR_LOGE("[cal][nv] open failed rc=%d", (int)fd);
        return -1;
    }
    written = qosa_vfs_write(fd, record, sizeof(record));
    rc = qosa_vfs_fsync(fd);
    (void)qosa_vfs_close(fd);
    if (written != (qosa_ssize_t)sizeof(record)) {
        CAR_LOGE("[cal][nv] write %d/%u", (int)written, (unsigned int)sizeof(record));
        return -1;
    }
    if (rc != 0) {
        CAR_LOGE("[cal][nv] fsync rc=%d", rc);
        return -1;
    }
    if (load_file(CAL_STORE_FILE, &verify) != 0) {
        CAR_LOGE("[cal][nv] read-back verify failed");
        return -1;
    }
    (void)qosa_vfs_unlink(CAL_STORE_TEMP); /* drop stale temp from older firmware */
    return 0;
}
