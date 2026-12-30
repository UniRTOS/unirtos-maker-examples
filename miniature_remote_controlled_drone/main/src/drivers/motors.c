/**
 * @file motors.c
 * @brief 四路电机 PWM 驱动。
 *
 * @details
 * 用 26 MHz 时钟源驱动 PWM0 至 PWM3，占空比按归一化推力写入，因此
 * 1.0 对应常高电平、0.0 对应常低电平。编译期会检查引脚和通道配置：
 * 引脚越界、重复、与 IMU SPI 引脚冲突，或 PWM 通道冲突，都会直接 #error。
 *
 * 四路台架测试（MALL）采用非阻塞设计：启动后立即拉满，由主循环按系统计时
 * 到期停止，期间仍能响应上锁、急停和断链事件。
 */

#include "drivers/motors.h"
#include "board_config.h"
#include "qosa_pinctrl.h"
#include "qosa_pwm.h"
#include "qosa_sys.h"

#define DRONE_PIN_CONFLICTS_SPI(pin) ((pin) == BOARD_IMU_SPI_CS_PIN || (pin) == BOARD_IMU_SPI_MOSI_PIN || \
                                      (pin) == BOARD_IMU_SPI_MISO_PIN || (pin) == BOARD_IMU_SPI_SCK_PIN)
#if BOARD_MOTOR_RL_PIN <= 0 || BOARD_MOTOR_RR_PIN <= 0 || BOARD_MOTOR_FR_PIN <= 0 || BOARD_MOTOR_FL_PIN <= 0 || \
    BOARD_MOTOR_RL_PIN > 105 || BOARD_MOTOR_RR_PIN > 105 || BOARD_MOTOR_FR_PIN > 105 || BOARD_MOTOR_FL_PIN > 105 || \
    BOARD_MOTOR_RL_PIN == BOARD_MOTOR_RR_PIN || BOARD_MOTOR_RL_PIN == BOARD_MOTOR_FR_PIN || \
    BOARD_MOTOR_RL_PIN == BOARD_MOTOR_FL_PIN || BOARD_MOTOR_RR_PIN == BOARD_MOTOR_FR_PIN || \
    BOARD_MOTOR_RR_PIN == BOARD_MOTOR_FL_PIN || BOARD_MOTOR_FR_PIN == BOARD_MOTOR_FL_PIN || \
    DRONE_PIN_CONFLICTS_SPI(BOARD_MOTOR_RL_PIN) || DRONE_PIN_CONFLICTS_SPI(BOARD_MOTOR_RR_PIN) || \
    DRONE_PIN_CONFLICTS_SPI(BOARD_MOTOR_FR_PIN) || DRONE_PIN_CONFLICTS_SPI(BOARD_MOTOR_FL_PIN)
#error Invalid motor pin configuration
#endif
#if BOARD_MOTOR_RL_PWM_CHANNEL < 0 || BOARD_MOTOR_RR_PWM_CHANNEL < 0 || \
    BOARD_MOTOR_FR_PWM_CHANNEL < 0 || BOARD_MOTOR_FL_PWM_CHANNEL < 0 || \
    BOARD_MOTOR_RL_PWM_CHANNEL > 5 || BOARD_MOTOR_RR_PWM_CHANNEL > 5 || \
    BOARD_MOTOR_FR_PWM_CHANNEL > 5 || BOARD_MOTOR_FL_PWM_CHANNEL > 5 || \
    BOARD_MOTOR_RL_PWM_CHANNEL == BOARD_MOTOR_RR_PWM_CHANNEL || \
    BOARD_MOTOR_RL_PWM_CHANNEL == BOARD_MOTOR_FR_PWM_CHANNEL || \
    BOARD_MOTOR_RL_PWM_CHANNEL == BOARD_MOTOR_FL_PWM_CHANNEL || \
    BOARD_MOTOR_RR_PWM_CHANNEL == BOARD_MOTOR_FR_PWM_CHANNEL || \
    BOARD_MOTOR_RR_PWM_CHANNEL == BOARD_MOTOR_FL_PWM_CHANNEL || \
    BOARD_MOTOR_FR_PWM_CHANNEL == BOARD_MOTOR_FL_PWM_CHANNEL
#error Invalid motor PWM channel configuration
#endif

#define DRONE_PWM_CLOCK_HZ 26000000u

static const int pins[DRONE_MOTOR_COUNT] = {
    BOARD_MOTOR_RL_PIN, BOARD_MOTOR_RR_PIN, BOARD_MOTOR_FR_PIN, BOARD_MOTOR_FL_PIN
};
static const unsigned char channels[DRONE_MOTOR_COUNT] = {
    BOARD_MOTOR_RL_PWM_CHANNEL, BOARD_MOTOR_RR_PWM_CHANNEL,
    BOARD_MOTOR_FR_PWM_CHANNEL, BOARD_MOTOR_FL_PWM_CHANNEL
};
static const unsigned char pin_functions[DRONE_MOTOR_COUNT] = {
    BOARD_MOTOR_RL_PIN_FUNC, BOARD_MOTOR_RR_PIN_FUNC, BOARD_MOTOR_FR_PIN_FUNC, BOARD_MOTOR_FL_PIN_FUNC
};
static unsigned int opened_count;
static unsigned int period;
static unsigned int test_all_started_ms;
static int test_all_active;

/**
 * @brief 关闭已打开的四路电机 PWM 并结束台架测试。
 *
 * @details
 * 按打开顺序的逆序关闭通道，保证部分打开时也能安全退出；
 * 同时清除 MALL 台架测试标记。
 */
void drone_motors_close(void)
{
    test_all_active = 0;
    while (opened_count > 0u) {
        --opened_count;
        (void)qosa_pwm_disable(channels[opened_count]);
    }
}

/**
 * @brief 复用电机引脚并初始化四路零占空比 PWM。
 *
 * @details
 * 每路依次执行：引脚复用 → PWM 配置 → 以 0 占空比使能。任一步失败都会
 * 关闭已成功的通道并返回失败。周期由 26 MHz 时钟除以预分频再除以频率得到，
 * 周期小于 2 个计数时参数无意义，直接拒绝。
 *
 * @return 0 表示四路全部就绪，-1 表示配置非法或平台调用失败。
 */
int drone_motors_open(void)
{
    unsigned int index;
    qosa_pwm_info_t info = { 0 };
    if (!BOARD_MOTOR_OUTPUT_ENABLED || opened_count != 0u || BOARD_MOTOR_PWM_FREQUENCY_HZ <= 0 ||
        BOARD_MOTOR_PWM_PRESCALER < 1 || BOARD_MOTOR_PWM_PRESCALER > 256) return -1;
    period = (DRONE_PWM_CLOCK_HZ / BOARD_MOTOR_PWM_PRESCALER) / BOARD_MOTOR_PWM_FREQUENCY_HZ;
    if (period < 2u) return -1;
    info.total_one_cycle_duration = period;
    info.pwm_psc = BOARD_MOTOR_PWM_PRESCALER;
    info.clk_src = QOSA_FCLK_SEL_26M;
    for (index = 0; index < DRONE_MOTOR_COUNT; ++index) {
        if (qosa_pin_set_func((qosa_pin_num_e)pins[index], pin_functions[index]) != QOSA_PINCTRL_SUCCESS) {
            drone_motors_close();
            return -1;
        }
        if (qosa_pwm_config(channels[index], &info) != QOSA_PWM_SUCESS) {
            drone_motors_close();
            return -1;
        }
        ++opened_count;
        if (qosa_pwm_enable(channels[index], 0u) != QOSA_PWM_SUCESS) {
            drone_motors_close();
            return -1;
        }
    }
    return 0;
}

/**
 * @brief 按归一化推力更新四路 PWM 占空比。
 *
 * @details
 * 先整体校验再整体写入：任一通道越界都会关闭全部通道，避免四路不一致。
 * 占空比 = 推力 * 周期，因此 1.0 对应常高电平、0.0 对应常低电平。
 *
 * @param motors 按 RL、RR、FR、FL 排列的推力数组，取值 [0, 1]。不能为空。
 * @return 0 表示写入成功，-1 表示参数为空、通道未全部打开或 PWM 故障。
 */
int drone_motors_write(const float motors[DRONE_MOTOR_COUNT])
{
    unsigned int index;
    if (!motors || opened_count != DRONE_MOTOR_COUNT) return -1;
    for (index = 0; index < DRONE_MOTOR_COUNT; ++index) {
        if (!(motors[index] >= 0.0f && motors[index] <= 1.0f)) {
            drone_motors_close();
            return -1;
        }
    }
    for (index = 0; index < DRONE_MOTOR_COUNT; ++index) {
        if (qosa_pwm_enable(channels[index], (unsigned int)(motors[index] * period)) != QOSA_PWM_SUCESS) {
            drone_motors_close();
            return -1;
        }
    }
    return 0;
}

/**
 * @brief 单路满占空比台架测试。
 *
 * @details
 * 只拉高指定的一路，保持 BOARD_MOTOR_TEST_PULSE_MS 后归零。函数是阻塞的，
 * 期间主循环停摆，因此不建议在飞控运行中使用。
 *
 * @param motor_index 电机数组下标，范围 [0, DRONE_MOTOR_COUNT)。
 * @return 0 表示测试完成且已归零，-1 表示通道未就绪或写入失败。
 * @note 调用方必须先确认已上锁，并拆除全部桨叶。
 */
int drone_motors_test_single(unsigned int motor_index)
{
    float test_motors[DRONE_MOTOR_COUNT] = { 0 };
    if (opened_count != DRONE_MOTOR_COUNT || motor_index >= DRONE_MOTOR_COUNT) return -1;
    test_motors[motor_index] = 1.0f;
    if (drone_motors_write(test_motors) != 0) return -1;
    (void)qosa_task_sleep_ms(BOARD_MOTOR_TEST_PULSE_MS);
    test_motors[motor_index] = 0.0f;
    return drone_motors_write(test_motors);
}

/**
 * @brief 启动四路满占空比台架测试。
 *
 * @details
 * 立即写入四路 1.0 并记录起始时间，后续由 drone_motors_test_all_tick()
 * 到期停止。非阻塞设计让主循环可以继续处理上锁、急停和串口命令。
 *
 * @param now_ms 启动时刻的系统毫秒时间。
 * @return 0 表示已启动，-1 表示已有测试在运行或写入失败。
 * @note 调用方必须先确认已上锁，并拆除全部桨叶。
 */
int drone_motors_test_all_start(unsigned int now_ms)
{
    const float full[DRONE_MOTOR_COUNT] = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (test_all_active || drone_motors_write(full) != 0) return -1;
    test_all_started_ms = now_ms;
    test_all_active = 1;
    return 0;
}

/**
 * @brief 查询四路台架测试是否正在进行。
 *
 * @return 1 表示正在测试，0 表示空闲。
 */
int drone_motors_test_all_active(void)
{
    return test_all_active;
}

/**
 * @brief 提前结束四路台架测试并写入零占空比。
 *
 * @details 无论是否在测试中，重复调用都安全。
 *
 * @return 0 表示已停止或本就空闲，-1 表示写零失败。
 */
int drone_motors_test_all_stop(void)
{
    const float stopped[DRONE_MOTOR_COUNT] = { 0 };
    if (!test_all_active) return 0;
    test_all_active = 0;
    return drone_motors_write(stopped);
}

/**
 * @brief 检查四路台架测试是否到期并停止。
 *
 * @details
 * 使用无符号差值比较，系统计时回绕时仍然正确。主循环必须持续调用，
 * 否则满占空比输出不会自动结束。
 *
 * @param now_ms 当前系统毫秒时间。
 * @return 1 表示本次到期并已停止，0 表示未到期或未在测试，-1 表示停止失败。
 */
int drone_motors_test_all_tick(unsigned int now_ms)
{
    if (!test_all_active || now_ms - test_all_started_ms < 2000u) return 0;
    return drone_motors_test_all_stop() == 0 ? 1 : -1;
}