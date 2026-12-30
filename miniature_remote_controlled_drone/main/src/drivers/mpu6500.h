/**
 * @file mpu6500.h
 * @brief MPU6500 系列寄存器级 SPI 驱动接口。
 *
 * @details
 * 只做三件事：识别芯片、配置量程与滤波器、突发读取原始样本。姿态解算、
 * 校准和轴向映射都在 flight 层完成，便于在主机上单元测试。
 *
 * 总线访问通过 drone_imu_transfer_t 回调注入，delay 同理，因此驱动本身
 * 不依赖任何平台头文件。
 */

#ifndef DRONE_MPU6500_H
#define DRONE_MPU6500_H

/** SPI 全双工传输回调，返回 0 表示成功。 */
typedef int (*drone_imu_transfer_t)(void *context, const unsigned char *tx, unsigned char *rx, unsigned int length);
/** 毫秒级延时回调，用于复位和量程切换后的等待。 */
typedef void (*drone_imu_delay_t)(void *context, unsigned int milliseconds);

/** 初始化阶段错误码，除 INVALID 外均对应一个具体的失败环节。 */
enum {
    DRONE_IMU_ERR_INVALID = -1,          /**< 参数为空或驱动未就绪 */
    DRONE_IMU_ERR_PIN_MUX = -2,          /**< SPI 引脚复用失败 */
    DRONE_IMU_ERR_SPI_INIT = -3,         /**< SPI 端口打开失败 */
    DRONE_IMU_ERR_SPI_MODE = -4,         /**< SPI 时钟极性/相位设置失败 */
    DRONE_IMU_ERR_ID_READ = -5,          /**< WHO_AM_I 读取失败 */
    DRONE_IMU_ERR_ID_MISMATCH = -6,      /**< WHO_AM_I 不是受支持的型号 */
    DRONE_IMU_ERR_REGISTER_WRITE = -7,   /**< 配置寄存器写入失败 */
    DRONE_IMU_ERR_SPI_NSS = -8,          /**< 软件片选初始化失败 */
};

/** IMU 驱动状态，含总线回调与最近的错误现场。 */
typedef struct {
    drone_imu_transfer_t transfer;       /**< SPI 传输回调，初始化前必须填好 */
    drone_imu_delay_t delay;             /**< 延时回调，初始化前必须填好 */
    void *context;                       /**< 回调上下文，通常指向本结构或总线对象 */
    int ready;                           /**< 1 表示已识别并配置完成 */
    int platform_error;                  /**< 最近一次平台 API 返回的原始错误码 */
    int failed_pin;                      /**< 出错引脚号，-1 表示未记录 */
    unsigned char failed_register;       /**< 出错寄存器地址 */
    unsigned char who_am_i;              /**< 读到的 WHO_AM_I 原始值 */
    unsigned int read_fail_spi;          /**< 采样时 SPI 传输失败次数 */
    unsigned int read_fail_zero;         /**< 采样六轴全零次数 */
    unsigned int config_lost;            /**< 配置寄存器回读不符次数（芯片被复位或总线出错） */
    unsigned int fifo_overflows;         /**< FIFO 写满后被清空的次数 */
} drone_imu_t;

/** 一次原始采样，加速度为 ±4 g，角速度为 ±2000 dps。 */
typedef struct {
    short accel_x;      /**< X 轴加速度原始值 */
    short accel_y;      /**< Y 轴加速度原始值 */
    short accel_z;      /**< Z 轴加速度原始值 */
    short temperature;  /**< 温度原始值 */
    short gyro_x;       /**< X 轴角速度原始值 */
    short gyro_y;       /**< Y 轴角速度原始值 */
    short gyro_z;       /**< Z 轴角速度原始值 */
} drone_imu_sample_t;

/**
 * @brief 识别 MPU 并配置量程、滤波器和时钟源。
 *
 * @param imu 驱动状态，需已填好 transfer/delay/context。不能为空。
 * @return 0 表示成功，否则返回 DRONE_IMU_ERR_* 错误码。
 */
int drone_imu_init(drone_imu_t *imu);

/**
 * @brief 一次性读出加速度、温度和角速度原始值。
 *
 * @param imu 驱动状态。不能为空。
 * @param sample 输出原始样本。不能为空。
 * @return 0 表示成功，-1 表示未就绪、参数为空、传输失败或数据全零。
 */
int drone_imu_read(drone_imu_t *imu, drone_imu_sample_t *sample);

/**
 * @brief 回读电源与量程配置，确认芯片未被掉电复位。
 *
 * @param imu 驱动状态。不能为空。
 * @return 0 表示一致；-1 表示不一致或传输失败，并清除 ready。
 */
int drone_imu_check_config(drone_imu_t *imu);

/**
 * @brief 从 FIFO 读出自上次以来的 1 kHz 样本。
 *
 * @param imu 驱动状态。不能为空。
 * @param samples 输出数组。
 * @param max_samples 数组容量，多余样本留到下次读取。
 * @param count 输出实际样本数。
 * @return 0 表示成功（FIFO 写满时清空并返回 0 个样本），-1 表示传输失败或数据全零。
 */
int drone_imu_read_fifo(drone_imu_t *imu, drone_imu_sample_t *samples, unsigned int max_samples,
                        unsigned int *count);

#endif