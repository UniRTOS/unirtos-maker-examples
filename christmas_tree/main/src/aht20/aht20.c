/*
 * AHT20 driver (software bit-bang I2C)
 *
 * Key steps:
 *   1. Pin mux + GPIO init (SCL/SDA both input + pull-up, emulating open drain)
 *   2. Bit timing primitives: SDA low/release, SCL low/release (wait for read-back high after release)
 *   3. Byte timing primitives: START / STOP / write byte (read ACK) / read byte (NACK on last byte)
 *   4. Write command: START + 0x70 + cmd [+ params] + STOP
 *   5. Read data frame: START + 0x71 + n bytes (ACK the first n-1, NACK the last) + STOP
 *   6. First power-on init: power-on wait -> soft reset 0xBA -> read status; if uncalibrated send 0xBE 0x08 0x00
 *   7. Trigger measurement: 0xAC 0x33 0x00 -> delay -> read 6 bytes -> poll the busy bit
 *   8. Convert raw 20-bit data to 0.1 degrees C / 0.1 %RH
 */

#include <string.h>

#include "aht20.h"
#include "config.h"
#include "event_manager.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_gpio.h"
#include "qosa_pinctrl.h"
#include "qosa_log.h"

#define QOS_LOG_TAG               LOG_TAG_DEMO

/* ---------- AHT20 protocol constants ---------- */
#define AHT20_ADDR_WRITE          0x70U      /* 7-bit 0x38, write address */
#define AHT20_ADDR_READ           0x71U      /* 7-bit 0x38, read address  */

#define AHT20_CMD_RESET           0xBAU      /* Soft reset              */
#define AHT20_CMD_CALIBRATE       0xBEU      /* Init/calibration        */
#define AHT20_CALIB_PARAM0        0x08U
#define AHT20_CALIB_PARAM1        0x00U
#define AHT20_CMD_MEASURE         0xACU      /* Trigger measurement     */
#define AHT20_MEASURE_PARAM0      0x33U
#define AHT20_MEASURE_PARAM1      0x00U

#define AHT20_STATUS_BUSY_MASK    0x80U      /* status bit7 = busy       */
#define AHT20_STATUS_CAL_MASK     0x08U      /* status bit3 = calibrated */

/* ---------- Timing constants ---------- */
#define AHT20_POWER_ON_DELAY_MS   40U
#define AHT20_RESET_DELAY_MS      20U
#define AHT20_CALIB_DELAY_MS      10U
#define AHT20_MEASURE_DELAY_MS    80U        /* Datasheet typical 75ms   */
#define AHT20_BUSY_POLL_MAX       5U
#define AHT20_BUSY_POLL_DELAY_MS  10U



/* ---------- State ---------- */
static bool s_bus_ready = false;   /* Whether pins/GPIO are initialized */
static bool s_chip_ready = false;  /* Whether reset + calibration done  */

static qosa_gpio_num_e s_scl_gpio = QOSA_GPIO_MAX;
static qosa_gpio_num_e s_sda_gpio = QOSA_GPIO_MAX;


/* ============================================================
 * Step 2: bit timing primitives
 *
 * Software I2C uses "open-drain emulation":
 *   drive low    = switch to output + drive low
 *   release high = switch to input + pull-up (pulled high by the resistor,
 *                  can still be pulled low by the slave)
 * ============================================================ */

/**
 * @brief Software I2C half-period delay (busy loop, count set by AHT20_BB_HALF_DELAY_LOOPS).
 */
static void bb_delay(void)
{
    volatile uint32_t i;

    for (i = 0U; i < AHT20_BB_HALF_DELAY_LOOPS; i++) {
        /* Bus timing delay. */
    }
}

/**
 * @brief Drive SDA low: switch to output direction and drive low.
 */
static void bb_sda_low(void)
{
    (void)qosa_gpio_set_direction(s_sda_gpio, QOSA_GPIO_DIRECTION_OUTPUT);
    (void)qosa_gpio_set_level(s_sda_gpio, QOSA_GPIO_LEVEL_LOW);
}

/**
 * @brief Release SDA: switch to input + pull-up (open-drain emulation; pulled high, slave may pull low).
 */
static void bb_sda_release(void)
{
    (void)qosa_gpio_set_direction(s_sda_gpio, QOSA_GPIO_DIRECTION_INPUT);
    (void)qosa_gpio_set_pull(s_sda_gpio, QOSA_GPIO_PULL_UP);
}

/**
 * @brief Read the current SDA level.
 *
 * @return 1 for high, 0 for low.
 */
static uint8_t bb_sda_read(void)
{
    qosa_gpio_level_e level = QOSA_GPIO_LEVEL_LOW;

    (void)qosa_gpio_get_level(s_sda_gpio, &level);
    return (level == QOSA_GPIO_LEVEL_HIGH) ? 1U : 0U;
}

/**
 * @brief Read the current SCL level.
 *
 * @return 1 for high, 0 for low.
 */
static uint8_t bb_scl_read(void)
{
    qosa_gpio_level_e level = QOSA_GPIO_LEVEL_LOW;

    (void)qosa_gpio_get_level(s_scl_gpio, &level);
    return (level == QOSA_GPIO_LEVEL_HIGH) ? 1U : 0U;
}

/**
 * @brief Drive SCL low: switch to output direction and drive low.
 */
static void bb_scl_low(void)
{
    (void)qosa_gpio_set_direction(s_scl_gpio, QOSA_GPIO_DIRECTION_OUTPUT);
    (void)qosa_gpio_set_level(s_scl_gpio, QOSA_GPIO_LEVEL_LOW);
}

/**
 * @brief Release SCL: switch to input + pull-up, wait for it to go high with a timeout (slave clock stretching).
 *
 * Returns after AHT20_BB_SCL_TIMEOUT_LOOPS polls on timeout to avoid hanging.
 */
static void bb_scl_release(void)
{
    qosa_gpio_level_e level = QOSA_GPIO_LEVEL_LOW;
    uint32_t i;

    (void)qosa_gpio_set_direction(s_scl_gpio, QOSA_GPIO_DIRECTION_INPUT);
    (void)qosa_gpio_set_pull(s_scl_gpio, QOSA_GPIO_PULL_UP);

    for (i = 0U; i < AHT20_BB_SCL_TIMEOUT_LOOPS; i++) {
        if (qosa_gpio_get_level(s_scl_gpio, &level) != QOSA_GPIO_SUCCESS) {
            break;
        }
        if (level == QOSA_GPIO_LEVEL_HIGH) {
            break;
        }
    }
}

/* ============================================================
 * Step 3: byte/frame timing primitives
 * ============================================================ */

/**
 * @brief Send the I2C START condition: SDA falls while SCL is high.
 */
static void bb_start(void)
{
    bb_sda_release();
    bb_scl_release();
    bb_delay();

    bb_sda_low();
    bb_delay();

    bb_scl_low();
    bb_delay();
}

/**
 * @brief Send the I2C STOP condition: SDA rises while SCL is high.
 */
static void bb_stop(void)
{
    bb_sda_low();
    bb_delay();

    bb_scl_release();
    bb_delay();

    bb_sda_release();
    bb_delay();
}

/**
 * @brief Write one byte (MSB first) and read the slave acknowledge on the 9th clock.
 *
 * @param value Byte to write.
 * @return 0 for ACK, non-zero for NACK.
 */
static uint8_t bb_write_byte(uint8_t value)
{
    uint8_t i;
    uint8_t ack;

    for (i = 0U; i < 8U; i++) {
        if ((value & 0x80U) != 0U) {
            bb_sda_release();
        } else {
            bb_sda_low();
        }

        value = (uint8_t)(value << 1);
        bb_delay();

        bb_scl_release();
        bb_delay();

        bb_scl_low();
        bb_delay();
    }

    /* 9th clock: master releases SDA and reads the slave ACK */
    bb_sda_release();
    bb_delay();

    bb_scl_release();
    bb_delay();
    ack = bb_sda_read();
    bb_scl_low();
    bb_delay();

    return ack;
}

/**
 * @brief Read one byte (MSB first), sending ACK or NACK on the 9th clock.
 *
 * @param nack true to send NACK (last byte of a frame), false to send ACK and keep reading.
 * @return The byte read.
 */
static uint8_t bb_read_byte(bool nack)
{
    uint8_t i;
    uint8_t value = 0U;

    bb_sda_release();

    for (i = 0U; i < 8U; i++) {
        value = (uint8_t)(value << 1);

        bb_scl_release();
        bb_delay();
        value = (uint8_t)(value | bb_sda_read());

        bb_scl_low();
        bb_delay();
    }

    if (nack) {
        bb_sda_release();
    } else {
        bb_sda_low();
    }

    bb_delay();
    bb_scl_release();
    bb_delay();
    bb_scl_low();
    bb_delay();
    bb_sda_release();

    return value;
}

/* ============================================================
 * Step 1: pin mux + GPIO init
 * ============================================================ */
/**
 * @brief Configure the software I2C bus: look up default pin configs, mux to GPIO, init as input with pull-up.
 *
 * Idempotent; on success the bus is released to the idle state.
 *
 * @return true when the bus is ready, false if any step fails (error logged).
 */
static bool aht20_configure_bus(void)
{
    qosa_pinctrl_error_e pin_err;
    qosa_gpio_error_e gpio_err;
    qosa_pin_cfg_t scl_cfg;
    qosa_pin_cfg_t sda_cfg;

    if (s_bus_ready) {
        return true;
    }

    memset(&scl_cfg, 0, sizeof(scl_cfg));
    memset(&sda_cfg, 0, sizeof(sda_cfg));

    /* 1) Look up default pin configs (obtain gpio_num and gpio_func) */
    if (qosa_get_pin_default_cfg((qosa_uint8_t)AHT20_BB_SCL_PIN, &scl_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] aht20: SCL default pin config lookup failed: pin=%d", (int)AHT20_BB_SCL_PIN);
        return false;
    }

    if (qosa_get_pin_default_cfg((qosa_uint8_t)AHT20_BB_SDA_PIN, &sda_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] aht20: SDA default pin config lookup failed: pin=%d", (int)AHT20_BB_SDA_PIN);
        return false;
    }

    s_scl_gpio = scl_cfg.gpio_num;
    s_sda_gpio = sda_cfg.gpio_num;

    /* 2) Mux to GPIO function (function numbers come from config.h) */
    pin_err = qosa_pin_set_func((qosa_pin_num_e)AHT20_BB_SCL_PIN, AHT20_BB_SCL_PIN_FUNC);
    if (pin_err != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] aht20: SCL pin mux failed: %d", (int)pin_err);
        return false;
    }

    pin_err = qosa_pin_set_func((qosa_pin_num_e)AHT20_BB_SDA_PIN, AHT20_BB_SDA_PIN_FUNC);
    if (pin_err != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] aht20: SDA pin mux failed: %d", (int)pin_err);
        return false;
    }

    /* 3) GPIO init: input + pull-up (open-drain idle state) */
    gpio_err = qosa_gpio_init(s_scl_gpio, QOSA_GPIO_DIRECTION_INPUT, QOSA_GPIO_PULL_UP, QOSA_GPIO_LEVEL_HIGH);
    if (gpio_err != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] aht20: SCL GPIO init failed: %d", (int)gpio_err);
        return false;
    }

    gpio_err = qosa_gpio_init(s_sda_gpio, QOSA_GPIO_DIRECTION_INPUT, QOSA_GPIO_PULL_UP, QOSA_GPIO_LEVEL_HIGH);
    if (gpio_err != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] aht20: SDA GPIO init failed: %d", (int)gpio_err);
        return false;
    }

    /* 4) Release the bus to the idle state */
    bb_scl_release();
    bb_sda_release();
    bb_delay();

    s_bus_ready = true;
    QLOGI("[tree] aht20: bit-bang I2C ready: SCL pin=%d gpio=%d SDA pin=%d gpio=%d",
          (int)AHT20_BB_SCL_PIN, (int)s_scl_gpio, (int)AHT20_BB_SDA_PIN, (int)s_sda_gpio);
    QLOGI("[tree] aht20: idle levels: SCL=%d SDA=%d", (int)bb_scl_read(), (int)bb_sda_read());
    return true;
}

/* ============================================================
 * Step 4: write command (command byte + optional parameters)
 * ============================================================ */
/**
 * @brief Write a command to the AHT20: START + write address + command byte + params + STOP.
 *
 * @param cmd Command byte (e.g. 0xAC to trigger a measurement).
 * @param params Parameter byte array, may be NULL when there are none.
 * @param param_len Number of parameter bytes.
 * @param name Command name, used only in NACK logs.
 * @return true when every byte was ACKed, false if any byte was NACKed.
 */
static bool aht20_write_command(uint8_t cmd, const uint8_t *params, uint32_t param_len, const char *name)
{
    uint32_t i;

    bb_start();
    if (bb_write_byte(AHT20_ADDR_WRITE) != 0U) {
        bb_stop();
        if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: %s address NACK", name);
        return false;
    }

    if (bb_write_byte(cmd) != 0U) {
        bb_stop();
        if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: %s command NACK", name);
        return false;
    }

    for (i = 0U; i < param_len; i++) {
        if (bb_write_byte(params[i]) != 0U) {
            bb_stop();
            if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: %s param[%d] NACK", name, (int)i);
            return false;
        }
    }

    bb_stop();
    return true;
}

/* ============================================================
 * Step 5: read data frame
 *   ACK the first len-1 bytes, NACK the last one, then STOP
 * ============================================================ */
/**
 * @brief Read a data frame from the AHT20: START + read address + len bytes + STOP.
 *
 * ACK the first len-1 bytes, NACK the last one.
 *
 * @param buf Receive buffer, at least len bytes.
 * @param len Number of bytes to read, non-zero.
 * @return true when the read completed, false on invalid arguments or read-address NACK.
 */
static bool aht20_read_frame(uint8_t *buf, uint32_t len)
{
    uint32_t i;

    if (buf == NULL || len == 0U) {
        return false;
    }

    bb_start();
    if (bb_write_byte(AHT20_ADDR_READ) != 0U) {
        bb_stop();
        if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: read address NACK");
        return false;
    }

    for (i = 0U; i + 1U < len; i++) {
        buf[i] = bb_read_byte(false);
    }
    buf[len - 1U] = bb_read_byte(true);
    bb_stop();
    return true;
}

/* ============================================================
 * Step 6: power-on init -- soft reset + calibration
 * ============================================================ */
/**
 * @brief Ensure the sensor is ready: power-on wait -> soft reset 0xBA -> read status -> calibrate if needed.
 *
 * Idempotent; returns immediately when already ready.
 *
 * @return true when the sensor is reset and calibrated, false if any step fails.
 */
static bool aht20_ensure_ready(void)
{
    static const uint8_t calib_params[2] = {AHT20_CALIB_PARAM0, AHT20_CALIB_PARAM1};
    uint8_t status = 0U;

    if (s_chip_ready) {
        return true;
    }

    if (!aht20_configure_bus()) {
        return false;
    }

    qosa_task_sleep_ms(AHT20_POWER_ON_DELAY_MS);

    if (!aht20_write_command(AHT20_CMD_RESET, NULL, 0U, "reset")) {
        return false;
    }
    qosa_task_sleep_ms(AHT20_RESET_DELAY_MS);

    if (!aht20_read_frame(&status, 1U)) {
        return false;
    }

    if ((status & AHT20_STATUS_CAL_MASK) == 0U) {
        if (!aht20_write_command(AHT20_CMD_CALIBRATE, calib_params, sizeof(calib_params), "calibrate")) {
            return false;
        }
        qosa_task_sleep_ms(AHT20_CALIB_DELAY_MS);
    }

    QLOGI("[tree] aht20: ready, status=0x%02X", status);
    s_chip_ready = true;
    return true;
}

/* ============================================================
 * Steps 7 + 8: trigger measurement, read frame, convert
 * ============================================================ */
/**
 * @brief Trigger one measurement and convert: 0xAC command -> delay -> poll busy -> read 6 bytes -> convert.
 *
 * Humidity raw/2^20*100, temperature raw/2^20*200-50, scaled x10 to output 0.1 units.
 *
 * @param out Output sample (0.1 degrees C / 0.1 %RH plus raw frame).
 * @return true when the measurement succeeded and values are in range, false on failure or out of range.
 */
static bool aht20_measure(aht20_sample_t *out)
{
    static const uint8_t measure_params[2] = {AHT20_MEASURE_PARAM0, AHT20_MEASURE_PARAM1};
    uint8_t  rx_buf[6] = {0};
    uint32_t humidity_raw;
    uint32_t temperature_raw;
    uint32_t poll;
    bool     done = false;

    if (!aht20_write_command(AHT20_CMD_MEASURE, measure_params, sizeof(measure_params), "measure")) {
        return false;
    }

    qosa_task_sleep_ms(AHT20_MEASURE_DELAY_MS);

    for (poll = 0U; poll < AHT20_BUSY_POLL_MAX; poll++) {
        if (!aht20_read_frame(rx_buf, sizeof(rx_buf))) {
            return false;
        }
        if ((rx_buf[0] & AHT20_STATUS_BUSY_MASK) == 0U) {
            done = true;
            break;
        }
        qosa_task_sleep_ms(AHT20_BUSY_POLL_DELAY_MS);
    }

    if (!done) {
        if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: measurement still busy, status=0x%02X", rx_buf[0]);
        return false;
    }

    /* byte0 = status; byte1..byte3[7:4] = humidity 20-bit; byte3[3:0]..byte5 = temperature 20-bit */
    humidity_raw = ((uint32_t)rx_buf[1] << 12) |
                   ((uint32_t)rx_buf[2] << 4) |
                   ((uint32_t)rx_buf[3] >> 4);

    temperature_raw = (((uint32_t)rx_buf[3] & 0x0FU) << 16) |
                      ((uint32_t)rx_buf[4] << 8) |
                      (uint32_t)rx_buf[5];

    /* RH% = raw/2^20*100, T(degC) = raw/2^20*200-50, then scaled x10 */
    out->humidity_tenths = (humidity_raw * 1000U) >> 20;
    out->temperature_tenths = (int32_t)((temperature_raw * 2000U) >> 20) - 500;
    memcpy(out->raw, rx_buf, sizeof(out->raw));

    if (out->humidity_tenths > 1000U ||
        out->temperature_tenths < -400 ||
        out->temperature_tenths > 850) {
        if (LOG_AHT20_ENABLE) {
            QLOGW("[tree] aht20: sample out of range: %02X %02X %02X %02X %02X %02X",
                  rx_buf[0], rx_buf[1], rx_buf[2], rx_buf[3], rx_buf[4], rx_buf[5]);
        }
        return false;
    }

    return true;
}

/* ============================================================
 * Public API
 * ============================================================ */
/**
 * @brief Initialize the software I2C bus and perform sensor soft reset + calibration.
 *
 * @return true when the sensor is ready, false on init failure.
 */
bool aht20_init(void)
{
    return aht20_ensure_ready();
}

/**
 * @brief Perform one full measurement (auto-initializes if needed; re-resets on the next call after a failure).
 *
 * @param out Output sample, must not be NULL.
 * @return true on success, false on failure.
 */
bool aht20_read(aht20_sample_t *out)
{
    if (out == NULL) {
        return false;
    }

    if (!aht20_ensure_ready() || !aht20_measure(out)) {
        s_chip_ready = false;   /* Re-reset + calibrate on the next call after a failure */
        return false;
    }
    return true;
}

/* ============================================================
 * Sampling task: read every 3 seconds and publish to the message queue
 * (the LCD task blocks on receive)
 * ============================================================ */
#define AHT20_TASK_STACK_SIZE 2048U
#define AHT20_TASK_PERIOD_MS  3000U

static qosa_task_t s_aht20_task = QOSA_NULL;

/**
 * @brief Sampling task body: periodically read the AHT20 and publish sample events.
 *
 * On read failure a valid=false event is still published so the LCD shows -- promptly.
 *
 * @param argv Unused.
 */
static void aht20_task_entry(void *argv)
{
    aht20_sample_t sample;
    event_sensor_sample_t evt;

    (void)argv;

    if (!aht20_init()) {
        QLOGE("[tree] aht20: init failed, will retry in loop");
    }

    while (1) {
        if (aht20_read(&sample)) {
            evt.temperature_tenths = sample.temperature_tenths;
            evt.humidity_tenths = sample.humidity_tenths;
            evt.valid = true;
            if (LOG_AHT20_ENABLE) {
                QLOGI("[tree] aht20: T=%d.%d C RH=%u.%u %%",
                      (int)(sample.temperature_tenths / 10), (int)(sample.temperature_tenths % 10),
                      (unsigned int)(sample.humidity_tenths / 10U), (unsigned int)(sample.humidity_tenths % 10U));
            }
        } else {
            evt.temperature_tenths = 0;
            evt.humidity_tenths = 0;
            evt.valid = false;
            if (LOG_AHT20_ENABLE) QLOGW("[tree] aht20: read failed");
        }
        event_publish(EVT_SENSOR_SAMPLE, &evt);
        qosa_task_sleep_ms(AHT20_TASK_PERIOD_MS);
    }
}

/**
 * @brief Create the periodic sampling task (reads and publishes a temp/humidity event every 3 seconds, created only once).
 *
 * On creation failure an error is logged and the state stays retryable.
 */
void aht20_app_start(void)
{
    int ret;

    if (s_aht20_task != QOSA_NULL) {
        return;
    }
    ret = qosa_task_create(&s_aht20_task, AHT20_TASK_STACK_SIZE, QOSA_PRIORITY_NORMAL, "aht20",
                           aht20_task_entry, QOSA_NULL);
    if (ret != QOSA_OK) {
        QLOGE("[tree] aht20: task create failed: %d", ret);
        s_aht20_task = QOSA_NULL;
    }
}