/**
 * @file cal_record.c
 * @brief 六面加速度校准记录编解码实现。
 *
 * @details
 * 布局（小端）：魔数 "DCAL"(4) | 版本(2) | 保留(2) | accel_bias xyz(12) |
 * accel_scale xyz(12) | 前 32 字节的 CRC32(4)。解码时除校验魔数、版本和 CRC 外，
 * 还按六面校准的合法区间检查数值，防止损坏或旧格式数据被当成有效校准。
 */

#include "flight/cal_record.h"

#define CAL_MAGIC 0x4c414344u
#define CAL_VERSION 1u
#define CAL_CRC_OFFSET 32u

typedef union {
    float value;
    unsigned int bits;
} float_bits_t;

static unsigned int crc32(const unsigned char *data, unsigned int length)
{
    unsigned int crc = 0xffffffffu;
    unsigned int index;
    int bit;
    for (index = 0; index < length; ++index) {
        crc ^= data[index];
        for (bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void put_u32(unsigned char *out, unsigned int value)
{
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
    out[2] = (unsigned char)(value >> 16);
    out[3] = (unsigned char)(value >> 24);
}

static unsigned int get_u32(const unsigned char *in)
{
    return (unsigned int)in[0] | ((unsigned int)in[1] << 8) | ((unsigned int)in[2] << 16) |
           ((unsigned int)in[3] << 24);
}

static void put_float(unsigned char *out, float value)
{
    float_bits_t bits;
    bits.value = value;
    put_u32(out, bits.bits);
}

static float get_float(const unsigned char *in)
{
    float_bits_t bits;
    bits.bits = get_u32(in);
    return bits.value;
}

int drone_cal_record_encode(const drone_imu_calibration_t *calibration, unsigned char record[DRONE_CAL_RECORD_SIZE])
{
    if (!calibration || !record || !calibration->accel_ready) return -1;
    put_u32(record, CAL_MAGIC);
    record[4] = (unsigned char)CAL_VERSION;
    record[5] = (unsigned char)(CAL_VERSION >> 8);
    record[6] = 0;
    record[7] = 0;
    put_float(record + 8, calibration->accel_bias.x);
    put_float(record + 12, calibration->accel_bias.y);
    put_float(record + 16, calibration->accel_bias.z);
    put_float(record + 20, calibration->accel_scale.x);
    put_float(record + 24, calibration->accel_scale.y);
    put_float(record + 28, calibration->accel_scale.z);
    put_u32(record + CAL_CRC_OFFSET, crc32(record, CAL_CRC_OFFSET));
    return 0;
}

int drone_cal_record_decode(const unsigned char *record, unsigned int length, drone_imu_calibration_t *calibration)
{
    float values[6];
    unsigned int index;
    if (!record || !calibration || length != DRONE_CAL_RECORD_SIZE) return -1;
    if (get_u32(record) != CAL_MAGIC || ((unsigned int)record[4] | ((unsigned int)record[5] << 8)) != CAL_VERSION ||
        get_u32(record + CAL_CRC_OFFSET) != crc32(record, CAL_CRC_OFFSET)) return -1;
    for (index = 0; index < 6u; ++index) values[index] = get_float(record + 8u + index * 4u);
    /* Same envelope as drone_accel_calibration_finish(): span 15..24.5 m/s^2 gives scale 0.80..1.31. */
    for (index = 0; index < 3u; ++index) {
        if (!(values[index] > -5.0f && values[index] < 5.0f)) return -1;
        if (!(values[index + 3u] > 0.75f && values[index + 3u] < 1.35f)) return -1;
    }
    calibration->accel_bias.x = values[0];
    calibration->accel_bias.y = values[1];
    calibration->accel_bias.z = values[2];
    calibration->accel_scale.x = values[3];
    calibration->accel_scale.y = values[4];
    calibration->accel_scale.z = values[5];
    calibration->accel_ready = 1;
    return 0;
}
