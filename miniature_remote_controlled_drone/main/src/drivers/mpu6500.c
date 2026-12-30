/**
 * @file mpu6500.c
 * @brief MPU6500 系列寄存器级 SPI 驱动实现。
 *
 * @details
 * 寄存器访问、量程配置和样本解码。所有多字节读取都使用单次突发传输，
 * 保证六个轴来自同一采样时刻。若六轴全为 0，通常意味着 MISO 没有实际
 * 回应（片选未生效或线序错误），此时清除 ready 标志触发上层重新初始化。
 */

#include "drivers/mpu6500.h"

#define MPU_CONFIG_VALUE 0x41u       /* FIFO_MODE=1 (stop when full) | DLPF 184 Hz, as original DLPF_MAX */
#define MPU_ACCEL_CONFIG2_VALUE 0x01u
#define MPU_USER_CTRL_VALUE 0x50u    /* FIFO_EN | I2C_IF_DIS */
#define MPU_FIFO_EN_VALUE 0xf8u      /* TEMP | XG | YG | ZG | ACCEL: same 14-byte layout as 0x3B */
#define MPU_FIFO_FRAME 14u
#define MPU_FIFO_FULL_BYTES (512u - MPU_FIFO_FRAME)

/**
 * @brief 连续读取若干个 MPU 寄存器。
 *
 * @details
 * 首字节写入「寄存器地址 | 0x80」表示读操作，随后一次性读出 length+1 个字节，
 * 第一个字节是地址回显需要丢弃。单帧最多 15 字节，由栈上缓冲区决定。
 *
 * @param imu 驱动状态。不能为空。
 * @param reg 起始寄存器地址。
 * @param data 输出缓冲区，长度至少为 length。
 * @param length 需要读取的字节数，最大 14。
 * @return 0 表示成功，-1 表示长度越界或传输失败。
 */
static int read_registers(drone_imu_t *imu, unsigned char reg, unsigned char *data, unsigned int length)
{
    unsigned char tx[15] = { 0 };
    unsigned char rx[15] = { 0 };
    unsigned int index;
    if (length > 14u) return -1;
    tx[0] = reg | 0x80u;
    if (imu->transfer(imu->context, tx, rx, length + 1u) != 0) {
        imu->failed_register = reg;
        return -1;
    }
    for (index = 0; index < length; ++index) data[index] = rx[index + 1u];
    return 0;
}

/**
 * @brief 写入一个 MPU 寄存器。
 *
 * @details MPU 的写时序首字节即寄存器地址（最高位为 0），无需额外的读标志。
 *
 * @param imu 驱动状态。不能为空。
 * @param reg 寄存器地址。
 * @param value 写入值。
 * @return 0 表示成功，-1 表示传输失败。
 */
static int write_register(drone_imu_t *imu, unsigned char reg, unsigned char value)
{
    unsigned char tx[2] = { reg, value };
    unsigned char rx[2] = { 0 };
    int result = imu->transfer(imu->context, tx, rx, 2u);
    if (result != 0) imu->failed_register = reg;
    return result;
}

/**
 * @brief 把高字节在前的两个字节解码为有符号 16 位值。
 *
 * @param data 指向两个原始字节。不能为空。
 * @return 解码后的有符号值。
 */
static short decode_word(const unsigned char *data)
{
    return (short)(((unsigned int)data[0] << 8) | data[1]);
}

/**
 * @brief 解码 14 字节样本（加速度、温度、角速度），六轴全零视为总线无回应。
 *
 * @param imu 驱动状态。
 * @param raw 原始字节。
 * @param sample 输出样本。
 * @return 0 表示有效，-1 表示全零。
 */
static int decode_sample(drone_imu_t *imu, const unsigned char *raw, drone_imu_sample_t *sample)
{
    sample->accel_x = decode_word(raw);
    sample->accel_y = decode_word(raw + 2);
    sample->accel_z = decode_word(raw + 4);
    sample->temperature = decode_word(raw + 6);
    sample->gyro_x = decode_word(raw + 8);
    sample->gyro_y = decode_word(raw + 10);
    sample->gyro_z = decode_word(raw + 12);
    if (sample->accel_x == 0 && sample->accel_y == 0 && sample->accel_z == 0 &&
        sample->gyro_x == 0 && sample->gyro_y == 0 && sample->gyro_z == 0) {
        imu->ready = 0;
        if (imu->read_fail_zero != ~0u) ++imu->read_fail_zero;
        return -1;
    }
    return 0;
}

/**
 * @brief 识别 MPU 并配置量程、滤波器和时钟源。
 *
 * @details
 * 先读 WHO_AM_I，只接受 0x70、0x71、0x73、0x74；再执行软复位并等待 100 ms，
 * 随后唤醒并选择 PLL 时钟，关闭旁路，采样率 1000 Hz、DLPF 184 Hz（与原版一致），
 * 陀螺仪 ±2000 dps、加速度 ±4 g，并打开 FIFO（写满即停，避免帧错位）。
 *
 * @param imu 驱动状态，需已填好 transfer/delay/context。不能为空。
 * @return 0 表示成功，否则返回 DRONE_IMU_ERR_* 错误码。
 */
int drone_imu_init(drone_imu_t *imu)
{
    unsigned char identity = 0;
    if (!imu || !imu->transfer || !imu->delay) return -1;
    imu->ready = 0;
    if (read_registers(imu, 0x75, &identity, 1u) != 0) return DRONE_IMU_ERR_ID_READ;
    imu->who_am_i = identity;
    if (identity != 0x70 && identity != 0x71 && identity != 0x73 && identity != 0x74) return DRONE_IMU_ERR_ID_MISMATCH;
    if (write_register(imu, 0x6b, 0x80) != 0) return DRONE_IMU_ERR_REGISTER_WRITE;
    imu->delay(imu->context, 100u);
    if (write_register(imu, 0x6b, 0x01) != 0 || write_register(imu, 0x6c, 0x00) != 0 ||
        write_register(imu, 0x6a, 0x10) != 0 || write_register(imu, 0x19, 0x00) != 0 ||
        write_register(imu, 0x1a, MPU_CONFIG_VALUE) != 0 || write_register(imu, 0x1b, 0x18) != 0 ||
        write_register(imu, 0x1c, 0x08) != 0 || write_register(imu, 0x1d, MPU_ACCEL_CONFIG2_VALUE) != 0 ||
        write_register(imu, 0x23, MPU_FIFO_EN_VALUE) != 0 ||
        write_register(imu, 0x6a, MPU_USER_CTRL_VALUE | 0x04u) != 0) return DRONE_IMU_ERR_REGISTER_WRITE;
    imu->delay(imu->context, 10u);
    imu->ready = 1;
    return 0;
}

/**
 * @brief 一次性读出加速度、温度和角速度原始值。
 *
 * @details
 * 用单次 14 字节突发读取，保证六个轴来自同一采样时刻。若六轴全为 0，
 * 说明总线实际上没有回应（典型现象是 MISO 悬空），此时清除 ready 标志，
 * 让上层走重新初始化流程。
 *
 * @param imu 驱动状态。不能为空。
 * @param sample 输出原始样本。不能为空。
 * @return 0 表示成功，-1 表示未就绪、参数为空、传输失败或数据全零。
 */
int drone_imu_read(drone_imu_t *imu, drone_imu_sample_t *sample)
{
    unsigned char raw[14];
    if (!imu || !sample || !imu->ready) return -1;
    if (read_registers(imu, 0x3b, raw, sizeof(raw)) != 0) {
        imu->ready = 0;
        if (imu->read_fail_spi != ~0u) ++imu->read_fail_spi;
        return -1;
    }
    return decode_sample(imu, raw, sample);
}

int drone_imu_read_fifo(drone_imu_t *imu, drone_imu_sample_t *samples, unsigned int max_samples,
                        unsigned int *count)
{
    unsigned char raw[MPU_FIFO_FRAME];
    unsigned int bytes;
    unsigned int frames;
    unsigned int index;
    if (!count) return -1;
    *count = 0;
    if (!imu || !samples || !imu->ready) return -1;
    if (read_registers(imu, 0x72, raw, 2u) != 0) {
        imu->ready = 0;
        if (imu->read_fail_spi != ~0u) ++imu->read_fail_spi;
        return -1;
    }
    bytes = (((unsigned int)raw[0] & 0x1fu) << 8) | raw[1];
    if (bytes > MPU_FIFO_FULL_BYTES) {
        if (imu->fifo_overflows != ~0u) ++imu->fifo_overflows;
        if (write_register(imu, 0x6a, MPU_USER_CTRL_VALUE | 0x04u) != 0) {
            imu->ready = 0;
            if (imu->read_fail_spi != ~0u) ++imu->read_fail_spi;
            return -1;
        }
        return 0;
    }
    frames = bytes / MPU_FIFO_FRAME;
    if (frames > max_samples) frames = max_samples;
    for (index = 0; index < frames; ++index) {
        if (read_registers(imu, 0x74, raw, MPU_FIFO_FRAME) != 0) {
            imu->ready = 0;
            if (imu->read_fail_spi != ~0u) ++imu->read_fail_spi;
            return -1;
        }
        if (decode_sample(imu, raw, &samples[index]) != 0) return -1;
        *count = index + 1u;
    }
    return 0;
}

int drone_imu_check_config(drone_imu_t *imu)
{
    unsigned char config[3];
    unsigned char control[2];
    if (!imu || !imu->ready) return -1;
    if (read_registers(imu, 0x1a, config, sizeof(config)) == 0 &&
        read_registers(imu, 0x6a, control, sizeof(control)) == 0 &&
        config[0] == MPU_CONFIG_VALUE && config[1] == 0x18 && config[2] == 0x08 &&
        (control[0] & MPU_USER_CTRL_VALUE) == MPU_USER_CTRL_VALUE && (control[1] & 0x47u) == 0x01)
        return 0;
    imu->ready = 0;
    if (imu->config_lost != ~0u) ++imu->config_lost;
    return -1;
}