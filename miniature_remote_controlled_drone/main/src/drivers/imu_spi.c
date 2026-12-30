/**
 * @file imu_spi.c
 * @brief IMU SPI0 总线与软件片选实现。
 *
 * @details
 * 本板的硬件 NSS 在引脚 66 上始终不拉低 NCS，导致 MPU 读回 0xFF 或 0x00。
 * 因此 SPI 初始化完成后必须把该引脚重新复用为 GPIO 功能并手工驱动：
 * 每次寄存器访问前拉低、访问结束立即拉高，形成完整的片选周期。
 *
 * 传输层通过回调注入给 MPU 驱动，MPU 层因此不依赖具体总线实现，主机测试
 * 可以用假的传输函数替换。
 */

#include "drivers/imu_spi.h"
#include "board_config.h"
#include "qosa_gpio.h"
#include "qosa_pinctrl.h"
#include "qosa_spi.h"
#include "qosa_sys.h"

#if BOARD_IMU_SPI_CS_PIN <= 0 || BOARD_IMU_SPI_MOSI_PIN <= 0 || BOARD_IMU_SPI_MISO_PIN <= 0 || BOARD_IMU_SPI_SCK_PIN <= 0 || \
    BOARD_IMU_SPI_CS_PIN > 105 || BOARD_IMU_SPI_MOSI_PIN > 105 || BOARD_IMU_SPI_MISO_PIN > 105 || BOARD_IMU_SPI_SCK_PIN > 105 || \
    BOARD_IMU_SPI_CS_PIN == BOARD_IMU_SPI_MOSI_PIN || BOARD_IMU_SPI_CS_PIN == BOARD_IMU_SPI_MISO_PIN || \
    BOARD_IMU_SPI_CS_PIN == BOARD_IMU_SPI_SCK_PIN || BOARD_IMU_SPI_MOSI_PIN == BOARD_IMU_SPI_MISO_PIN || \
    BOARD_IMU_SPI_MOSI_PIN == BOARD_IMU_SPI_SCK_PIN || BOARD_IMU_SPI_MISO_PIN == BOARD_IMU_SPI_SCK_PIN
#error Invalid IMU SPI pin configuration
#endif

static int port_open;
static int cs_gpio_ready;

/* Must run after qosa_spi_init(): hardware NSS on pin 66 never asserted NCS on this board. */
/**
 * @brief 把片选脚切换为 GPIO 输出并保持空闲高电平。
 *
 * @details
 * 板级硬件 NSS 在引脚 66 上始终不拉低，因此 SPI 初始化后必须重新把该引脚
 * 复用成 GPIO 功能并手工驱动。已经初始化过时只刷新电平，避免重复初始化。
 *
 * @param imu IMU 状态，用于记录平台错误码。不能为空。
 * @return 0 表示片选就绪，-1 表示引脚复用或 GPIO 操作失败。
 */
static int cs_gpio_setup(drone_imu_t *imu)
{
    int result = (int)qosa_pin_set_func((qosa_pin_num_e)BOARD_IMU_SPI_CS_PIN, BOARD_IMU_SPI_CS_PIN_FUNC);
    if (result == QOSA_PINCTRL_SUCCESS) {
        result = cs_gpio_ready ?
            (int)qosa_gpio_set_level((qosa_gpio_num_e)BOARD_IMU_SPI_CS_GPIO, QOSA_GPIO_LEVEL_HIGH) :
            (int)qosa_gpio_init((qosa_gpio_num_e)BOARD_IMU_SPI_CS_GPIO, QOSA_GPIO_DIRECTION_OUTPUT,
                                QOSA_GPIO_PULL_NONE, QOSA_GPIO_LEVEL_HIGH);
        if (result == QOSA_GPIO_SUCCESS) {
            cs_gpio_ready = 1;
            return 0;
        }
    }
    imu->platform_error = result;
    imu->failed_pin = BOARD_IMU_SPI_CS_PIN;
    return -1;
}

/**
 * @brief 在软件片选窗口内完成一次 SPI 全双工传输。
 *
 * @details
 * 传输前拉低片选、传输后立即拉高，保证单次寄存器访问是一个完整的片选周期。
 * 片选复位失败也必须报错，否则下一次访问会从错误的总线状态开始。
 *
 * @param context IMU 状态指针，可为空（此时不记录错误码）。
 * @param tx 发送缓冲区，不能为空。
 * @param rx 接收缓冲区，不能为空。
 * @param length 本次传输字节数。
 * @return 0 表示成功，-1 表示端口未打开、片选失败或 SPI 传输失败。
 */
static int spi_transfer(void *context, const unsigned char *tx, unsigned char *rx, unsigned int length)
{
    drone_imu_t *imu = context;
    int result;
    if (!port_open || !cs_gpio_ready) return -1;
    result = (int)qosa_gpio_set_level((qosa_gpio_num_e)BOARD_IMU_SPI_CS_GPIO, QOSA_GPIO_LEVEL_LOW);
    if (result != QOSA_GPIO_SUCCESS) {
        if (imu) imu->platform_error = result;
        return -1;
    }
    result = (int)qosa_spi_write_read((qosa_spi_port_e)BOARD_IMU_SPI_PORT, rx, (void *)tx, length);
    {
        int cs_result = (int)qosa_gpio_set_level((qosa_gpio_num_e)BOARD_IMU_SPI_CS_GPIO, QOSA_GPIO_LEVEL_HIGH);
        if (cs_result != QOSA_GPIO_SUCCESS) {
            if (imu) imu->platform_error = cs_result;
            return -1;
        }
    }
    if (result != QOSA_SPI_SUCCESS && imu) imu->platform_error = result;
    return result == QOSA_SPI_SUCCESS ? 0 : -1;
}

/**
 * @brief 提供给 MPU 驱动使用的毫秒级延时。
 *
 * @details 复位和量程切换后需要等待芯片内部稳定，这里直接让出任务。
 *
 * @param context 回调上下文，未使用。
 * @param milliseconds 等待毫秒数。
 */
static void spi_delay(void *context, unsigned int milliseconds)
{
    (void)context;
    (void)qosa_task_sleep_ms(milliseconds);
}

/**
 * @brief 关闭 SPI 端口并把片选恢复到空闲高电平。
 *
 * @details 可重复调用。片选先拉高再关总线，避免关闭过程中 IMU 被误触发。
 *
 * @param imu IMU 状态，可为空；非空时清除 ready 标志。
 */
void drone_imu_spi_close(drone_imu_t *imu)
{
    if (imu) imu->ready = 0;
    if (cs_gpio_ready)
        (void)qosa_gpio_set_level((qosa_gpio_num_e)BOARD_IMU_SPI_CS_GPIO, QOSA_GPIO_LEVEL_HIGH);
    if (port_open) {
        (void)qosa_spi_deinit((qosa_spi_port_e)BOARD_IMU_SPI_PORT);
        port_open = 0;
    }
}

/**
 * @brief 配置 SPI 引脚与模式，随后初始化 MPU。
 *
 * @details
 * 顺序为：关闭旧端口 → 复用 MOSI/MISO/SCK → 打开 SPI0 → 设置 CPOL0/CPHA0 →
 * 把 NSS 交给软件控制 → 建立片选 GPIO → 调用 drone_imu_init()。任一阶段失败
 * 都会写回阶段错误码、出错引脚和平台错误号，便于串口日志定位。
 *
 * @param imu 输出驱动状态和错误信息。不能为空。
 * @return 0 表示 MPU 就绪，否则返回 DRONE_IMU_ERR_* 阶段错误码。
 */
int drone_imu_spi_open(drone_imu_t *imu)
{
    static const int pins[] = { BOARD_IMU_SPI_MOSI_PIN, BOARD_IMU_SPI_MISO_PIN, BOARD_IMU_SPI_SCK_PIN };
    static const unsigned char functions[] = { BOARD_IMU_SPI_MOSI_PIN_FUNC, BOARD_IMU_SPI_MISO_PIN_FUNC,
                                               BOARD_IMU_SPI_SCK_PIN_FUNC };
    qosa_uint32_t mode = QOSA_SPI_CLK_CPOL0_CPHA0;
    qosa_uint32_t nss = QOSA_SPI_NSS_MASTER_SOFTWARE;
    int result;
    unsigned int index;
    if (!imu) return -1;
    drone_imu_spi_close(imu);
    imu->platform_error = 0;
    imu->failed_pin = -1;
    imu->failed_register = 0;
    imu->who_am_i = 0;
    for (index = 0; index < sizeof(pins) / sizeof(pins[0]); ++index) {
        result = (int)qosa_pin_set_func((qosa_pin_num_e)pins[index], functions[index]);
        if (result != QOSA_PINCTRL_SUCCESS) {
            imu->platform_error = result;
            imu->failed_pin = pins[index];
            return DRONE_IMU_ERR_PIN_MUX;
        }
    }
    result = (int)qosa_spi_init((qosa_spi_port_e)BOARD_IMU_SPI_PORT, QOSA_SPI_TRANSMIT_POLLING,
                                QOSA_SPI_CLK_812_5KHZ);
    if (result != QOSA_SPI_SUCCESS) {
        imu->platform_error = result;
        return DRONE_IMU_ERR_SPI_INIT;
    }
    port_open = 1;
    result = (int)qosa_spi_ioctl((qosa_spi_port_e)BOARD_IMU_SPI_PORT, QOSA_SPI_IOCTL_SET_CLK_POLARITY_PHASE, &mode);
    if (result != QOSA_SPI_SUCCESS) {
        imu->platform_error = result;
        drone_imu_spi_close(imu);
        return DRONE_IMU_ERR_SPI_MODE;
    }
    result = (int)qosa_spi_ioctl((qosa_spi_port_e)BOARD_IMU_SPI_PORT, QOSA_SPI_IOCTL_SET_NSS_MODE, &nss);
    if (result != QOSA_SPI_SUCCESS) {
        imu->platform_error = result;
        drone_imu_spi_close(imu);
        return DRONE_IMU_ERR_SPI_NSS;
    }
    if (cs_gpio_setup(imu) != 0) {
        drone_imu_spi_close(imu);
        return DRONE_IMU_ERR_SPI_NSS;
    }
    imu->transfer = spi_transfer;
    imu->delay = spi_delay;
    imu->context = imu;
    result = drone_imu_init(imu);
    if (result != 0) {
        drone_imu_spi_close(imu);
        return result;
    }
    return 0;
}
