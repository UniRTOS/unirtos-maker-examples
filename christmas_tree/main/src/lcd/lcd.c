#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"
#include "qosa_gpio.h"
#include "qosa_pinctrl.h"
#include "qosa_log.h"
#include "qosa_dev_eigen.h"
#include "qosa_spi.h"
#include "qosa_pwm.h"
#include "lcd.h"
#include "config.h"
#include "font.h"
#include "event_manager.h"
#include "ws2812.h"
#include "tree_img.h"
#include "snowflake_img.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

/* ============================================================
 * Snow animation tunables (centralized here for easy tweaking)
 * ============================================================ */
#define SNOW_FRAME_MS       150U  /* Frame interval (ms): smaller = faster animation */
#define SNOW_MAX_FLAKES     90U   /* Max small snow dots on screen at once */
#define SNOW_STEP_PX        1U    /* Small snow dot fall distance per frame (px) */
#define SNOW_SPAWN_PCT      45U   /* Chance (%) to spawn a new small dot per frame */
#define BIG_FLAKE_MAX       4U    /* Max big flakes (9x9) on screen at once */
#define BIG_FLAKE_SPAWN_PCT 10U   /* Chance (%) to spawn a new big flake per frame */
#define SNOW_SPAWN_TRIES    1U    /* Random retries to avoid overlap when spawning */
#define SNOW_GAP_PX         2U    /* Minimum gap between snow elements (px) */

static qosa_gpio_num_e s_gpio_dc;
static qosa_gpio_num_e s_gpio_rst;
static bool s_lcd_ready = false;
static bool s_bl_ready = false;
static bool s_display_on = false;
static uint8_t s_tx_buf[LCD_TX_BUF_SIZE];
/* Glyph expansion buffer lives in static storage to keep it off the task stack
 * (like s_tx_buf it is not thread-safe; LCD drawing is confined to one task) */
static uint16_t s_char_buf[FONT_MAX_WIDTH * 32]; /* Largest glyph: 32x32 title */

/**
 * @brief Send a block of raw bytes over SPI in polling mode.
 *
 * @param data Start of the data to send, must not be NULL.
 * @param len Number of bytes to send.
 * @return true on success, false on SPI write failure (error logged).
 */
/* Before sending, verify the RST pin (66) is still muxed as GPIO.
 * Confirmed root cause: qosa_spi_init(SPI0) (LED strip) remuxes pin 66 to
 * SPI0_SSn0, stealing the LCD RST GPIO8 function and holding the panel in
 * reset (black screen). The SPI0/SPI1 controllers are independent, so there
 * is no need to reapply clock/frame format -- only verify and restore the pin mux. */
static void lcd_ensure_rst_pinmux(void)
{
    qosa_uint8_t func = 0xFF;

    if (qosa_pin_get_func((qosa_pin_num_e)LCD_RST_PIN, &func) == QOSA_PINCTRL_SUCCESS &&
        func != LCD_RST_PIN_FUNC) {
        QLOGW("[tree] lcd: RST pin %d remuxed to %d, restore %d",
              LCD_RST_PIN, (int)func, LCD_RST_PIN_FUNC);
        (void)qosa_pin_set_func(LCD_RST_PIN, LCD_RST_PIN_FUNC);
        /* After restoring the mux, ensure RST drives high (out of reset) */
        (void)qosa_gpio_set_level(s_gpio_rst, QOSA_GPIO_LEVEL_HIGH);
    }
}

/**
 * @brief Send bytes over SPI, verifying and restoring the RST pin GPIO mux first.
 *
 * @param data Start of the data to send.
 * @param len Number of bytes.
 * @return true on success, false on SPI write failure (error logged).
 */
static bool lcd_spi_send(const uint8_t *data, uint32_t len)
{
    lcd_ensure_rst_pinmux();
    if (qosa_spi_write(LCD_SPI_PORT, (void *)data, len) != QOSA_SPI_SUCCESS) {
        QLOGE("[tree] lcd: spi write %u bytes failed", (unsigned int)len);
        return false;
    }
    return true;
}

/**
 * @brief Send one command plus its parameter bytes to the ST7789 (hardware CS).
 *
 * Timing: DC low for the command byte -> DC high for parameter bytes.
 * CS is driven automatically by SPI1 hardware NSS: low during each
 * qosa_spi_write(), high afterwards. The ST7789 latches bytes on the CS
 * rising edge, so toggling DC between the two writes is sufficient.
 *
 * @param cmd Command byte (e.g. 0x2A column address set).
 * @param data Start of parameter bytes, may be NULL when there are none.
 * @param len Number of parameter bytes; 0 sends only the command.
 * @return true when command and parameters were all sent, false on any SPI write failure.
 */
static bool st7789_write(uint8_t cmd, const uint8_t *data, uint32_t len)
{
    bool ok;

    qosa_gpio_set_level(s_gpio_dc, QOSA_GPIO_LEVEL_LOW);
    ok = lcd_spi_send(&cmd, 1);
    qosa_gpio_set_level(s_gpio_dc, QOSA_GPIO_LEVEL_HIGH);
    if (ok && len > 0) {
        ok = lcd_spi_send(data, len);
    }
    return ok;
}

/**
 * @brief Set the drawing window and send RAMWR (0x2C) to enter pixel-receive mode.
 *
 * Coordinates are offset by LCD_X_OFFSET / LCD_Y_OFFSET from config.h.
 * On success DC stays high so pixel bytes can be streamed directly (CS is
 * controlled per write by hardware); call st7789_end_pixels() when done.
 *
 * @param x0 Window start column (logical screen coordinates, inclusive).
 * @param y0 Window start row (logical screen coordinates, inclusive).
 * @param x1 Window end column (inclusive).
 * @param y1 Window end row (inclusive).
 * @return true when the window is set and pixels may be sent; false on command failure.
 */
static bool st7789_begin_pixels(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint16_t ox0 = x0 + LCD_X_OFFSET;
    uint16_t ox1 = x1 + LCD_X_OFFSET;
    uint16_t oy0 = y0 + LCD_Y_OFFSET;
    uint16_t oy1 = y1 + LCD_Y_OFFSET;
    uint8_t col[] = {(uint8_t)(ox0 >> 8), (uint8_t)ox0, (uint8_t)(ox1 >> 8), (uint8_t)ox1};
    uint8_t row[] = {(uint8_t)(oy0 >> 8), (uint8_t)oy0, (uint8_t)(oy1 >> 8), (uint8_t)oy1};
    uint8_t ramwr = 0x2C;

    if (!st7789_write(0x2A, col, sizeof(col)) || !st7789_write(0x2B, row, sizeof(row))) {
        return false;
    }
    qosa_gpio_set_level(s_gpio_dc, QOSA_GPIO_LEVEL_LOW);
    if (!lcd_spi_send(&ramwr, 1)) {
        return false;
    }
    qosa_gpio_set_level(s_gpio_dc, QOSA_GPIO_LEVEL_HIGH);
    return true;
}

/**
 * @brief End a pixel transfer.
 *
 * With hardware NSS, CS already went high after the last spi_write.
 * Kept to pair with st7789_begin_pixels() in case software CS returns later.
 */
static void st7789_end_pixels(void)
{
}

/**
 * @brief Perform the ST7789 hardware reset and register init sequence.
 *
 * Sequence taken from the Waveshare Arduino example (LCD_Driver.cpp):
 * reset -> scan direction/pixel format -> porch/gate/VCOM/voltage/gamma
 * registers -> inversion on (0x21) -> sleep out (0x11).
 * Display on (0x29) is deliberately deferred to lcd_display_on() to avoid
 * showing random GRAM content at power-up.
 *
 * @return true when all register writes succeeded, false if any failed.
 */
static bool st7789_init(void)
{
    static const uint8_t madctl[] = {LCD_MADCTL};
    static const uint8_t colmod[] = {0x05};
    static const uint8_t b2[] = {0x0B, 0x0B, 0x00, 0x33, 0x35};
    static const uint8_t b7[] = {0x11};
    static const uint8_t bb[] = {0x35};
    static const uint8_t c0[] = {0x2C};
    static const uint8_t c2[] = {0x01};
    static const uint8_t c3[] = {0x0D};
    static const uint8_t c4[] = {0x20};
    static const uint8_t c6[] = {0x13};
    static const uint8_t d0[] = {0xA4, 0xA1};
    static const uint8_t d6[] = {0xA1};
    static const uint8_t e0[] = {0xF0, 0x06, 0x0B, 0x0A, 0x09, 0x26, 0x29,
                                 0x33, 0x41, 0x18, 0x16, 0x15, 0x29, 0x2D};
    static const uint8_t e1[] = {0xF0, 0x04, 0x08, 0x08, 0x07, 0x03, 0x28,
                                 0x32, 0x40, 0x3B, 0x19, 0x18, 0x2A, 0x2E};
    bool ok = true;

    QLOGI("[tree] lcd: panel reset + init sequence start");
    qosa_task_sleep_ms(100); /* Allow some power-on settling time before reset */
    qosa_gpio_set_level(s_gpio_rst, QOSA_GPIO_LEVEL_LOW);
    qosa_task_sleep_ms(LCD_RESET_LOW_MS);
    qosa_gpio_set_level(s_gpio_rst, QOSA_GPIO_LEVEL_HIGH);
    qosa_task_sleep_ms(LCD_RESET_RECOVERY_MS);

    ok = ok && st7789_write(0x36, madctl, sizeof(madctl));
    ok = ok && st7789_write(0x3A, colmod, sizeof(colmod));
    ok = ok && st7789_write(0xB2, b2, sizeof(b2));
    ok = ok && st7789_write(0xB7, b7, sizeof(b7));
    ok = ok && st7789_write(0xBB, bb, sizeof(bb));
    ok = ok && st7789_write(0xC0, c0, sizeof(c0));
    ok = ok && st7789_write(0xC2, c2, sizeof(c2));
    ok = ok && st7789_write(0xC3, c3, sizeof(c3));
    ok = ok && st7789_write(0xC4, c4, sizeof(c4));
    ok = ok && st7789_write(0xC6, c6, sizeof(c6));
    ok = ok && st7789_write(0xD0, d0, sizeof(d0));
    ok = ok && st7789_write(0xD6, d6, sizeof(d6));
    ok = ok && st7789_write(0xE0, e0, sizeof(e0));
    ok = ok && st7789_write(0xE1, e1, sizeof(e1));
    ok = ok && st7789_write(0x21, QOSA_NULL, 0); /* Display inversion on (required by this panel) */
    ok = ok && st7789_write(0x11, QOSA_NULL, 0); /* Sleep out */
    if (!ok) {
        return false;
    }
    /* Display on (0x29) deferred to lcd_display_on() to avoid showing random GRAM content */
    qosa_task_sleep_ms(120);
    QLOGI("[tree] lcd: panel init sequence done (madctl=0x%02x)", (unsigned int)LCD_MADCTL);
    return true;
}

/**
 * @brief Set the mux function number of a physical pin.
 *
 * @param pin Physical pin number (see LCD_*_PIN in config.h).
 * @param func Function number (0=GPIO, 1=SPI1, 5=PWM0, etc.; see LCD_*_PIN_FUNC in config.h).
 * @return true on success, false on failure (error logged).
 */
static bool lcd_set_pin_func(uint8_t pin, uint8_t func)
{
    if (qosa_pin_set_func(pin, func) != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] lcd: pin %d func %d set failed", (int)pin, (int)func);
        return false;
    }
    return true;
}

/**
 * @brief Initialize a physical pin as push-pull output GPIO and record its GPIO number.
 *
 * qosa_get_pin_default_cfg() maps the physical pin number to a GPIO number;
 * the initial level is high (RST idles high).
 *
 * @param pin Physical pin number.
 * @param gpio Output parameter; receives the GPIO number on success.
 * @param name Pin name string, used only in error logs (e.g. "CS").
 * @return true when lookup and init both succeeded, false if either failed.
 */
static bool lcd_output_gpio(uint8_t pin, qosa_gpio_num_e *gpio, const char *name)
{
    qosa_pin_cfg_t pin_cfg;

    if (qosa_get_pin_default_cfg((qosa_uint8_t)pin, &pin_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] lcd: %s pin %d lookup failed", name, (int)pin);
        return false;
    }
    *gpio = (qosa_gpio_num_e)pin_cfg.gpio_num;
    if (qosa_gpio_init(*gpio, QOSA_GPIO_DIRECTION_OUTPUT, QOSA_GPIO_PULL_NONE,
                       QOSA_GPIO_LEVEL_HIGH) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] lcd: %s gpio %d init failed", name, (int)*gpio);
        return false;
    }
    return true;
}

/**
 * @brief Initialize the SPI controller used by the LCD.
 *
 * Configured as: master transmit polling mode, LCD_SPI_CLK rate, CPOL0/CPHA0,
 * hardware NSS (chip select driven by the SPI1_CS pin around each write).
 *
 * @return true when SPI init and both ioctl configs succeeded, false if any failed.
 */
static bool lcd_spi_init(void)
{
    qosa_spi_frame_format_e mode = QOSA_SPI_CLK_CPOL0_CPHA0;
    qosa_spi_nss_mode_e nss = QOSA_SPI_NSS_MASTER_HARDWARE;
    int ret;

    ret = qosa_spi_init(LCD_SPI_PORT, QOSA_SPI_TRANSMIT_POLLING, LCD_SPI_CLK);
    if (ret != QOSA_SPI_SUCCESS) {
        QLOGE("[tree] lcd: spi init failed: 0x%x", (unsigned int)ret);
        return false;
    }
    ret = qosa_spi_ioctl(LCD_SPI_PORT, QOSA_SPI_IOCTL_SET_CLK_POLARITY_PHASE, &mode);
    if (ret != QOSA_SPI_SUCCESS) {
        QLOGE("[tree] lcd: spi set mode failed: 0x%x", (unsigned int)ret);
        return false;
    }
    ret = qosa_spi_ioctl(LCD_SPI_PORT, QOSA_SPI_IOCTL_SET_NSS_MODE, &nss);
    if (ret != QOSA_SPI_SUCCESS) {
        QLOGE("[tree] lcd: spi set nss failed: 0x%x", (unsigned int)ret);
        return false;
    }
    QLOGI("[tree] lcd: SPI ready (polling, CPOL0/CPHA0, hardware NSS)");
    return true;
}

/**
 * @brief Configure the backlight PWM channel and keep it off.
 *
 * PWM is configured from the clock source/prescaler/period in config.h
 * (default 1 kHz); initial duty is 0 and the channel is disabled immediately
 * so the backlight stays dark during init.
 *
 * @return true when PWM was configured, false on failure (error logged).
 */
static bool lcd_backlight_init(void)
{
    qosa_pwm_info_t info = {0};

    info.high_one_cycle_duration = 0;
    info.total_one_cycle_duration = LCD_BL_PWM_PERIOD;
    info.pwm_psc = LCD_BL_PWM_PSC;
    info.clk_src = LCD_BL_PWM_CLK_SRC;
    if (qosa_pwm_config(LCD_BL_PWM_SEL, &info) != QOSA_PWM_SUCESS) {
        QLOGE("[tree] lcd: backlight PWM%d config failed", LCD_BL_PWM_SEL);
        return false;
    }
    (void)qosa_pwm_disable(LCD_BL_PWM_SEL);
    QLOGI("[tree] lcd: backlight PWM%d ready (psc=%d period=%d)", LCD_BL_PWM_SEL, LCD_BL_PWM_PSC, LCD_BL_PWM_PERIOD);
    return true;
}

/**
 * @brief Initialize the LCD module: voltage domain, pin mux, control GPIOs, backlight PWM, SPI and panel.
 *
 * Display and backlight stay off afterwards; draw the first frame, then call
 * lcd_display_on() or lcd_set_backlight() to light up, avoiding random GRAM.
 * May be called repeatedly (idempotent). Backlight PWM failure does not block
 * init (only the backlight becomes unavailable).
 *
 * @return true when the LCD is ready (or already was), false if a critical step fails.
 */
bool lcd_init(void)
{
    if (s_lcd_ready) {
        return true;
    }

    /* The ST7789 module uses 3.3V logic; switch the module GPIO power domain */
    if (qosa_gpio_set_voltage(VOL_3_30V) != QOSA_GPIO_SUCCESS) {
        QLOGW("[tree] lcd: set GPIO voltage 3.3V failed");
    }

    if (!lcd_set_pin_func(LCD_SCLK_PIN, LCD_SCLK_PIN_FUNC) ||
        !lcd_set_pin_func(LCD_MOSI_PIN, LCD_MOSI_PIN_FUNC) ||
        !lcd_set_pin_func(LCD_CS_PIN, LCD_CS_PIN_FUNC) ||
        !lcd_set_pin_func(LCD_DC_PIN, LCD_DC_PIN_FUNC) ||
        !lcd_set_pin_func(LCD_RST_PIN, LCD_RST_PIN_FUNC) ||
        !lcd_set_pin_func(LCD_BL_PIN, LCD_BL_PIN_FUNC)) {
        return false;
    }

    if (!lcd_output_gpio(LCD_DC_PIN, &s_gpio_dc, "DC") ||
        !lcd_output_gpio(LCD_RST_PIN, &s_gpio_rst, "RST")) {
        return false;
    }
    QLOGI("[tree] lcd: gpio ready dc=%d rst=%d (CS=SPI1 hardware)", (int)s_gpio_dc, (int)s_gpio_rst);

    s_bl_ready = lcd_backlight_init();

    if (!lcd_spi_init()) {
        return false;
    }
    if (!st7789_init()) {
        QLOGE("[tree] lcd: ST7789 init sequence failed");
        return false;
    }

    s_lcd_ready = true;
    QLOGI("[tree] lcd: ready %dx%d offset=(%d,%d)", LCD_WIDTH, LCD_HEIGHT, LCD_X_OFFSET, LCD_Y_OFFSET);
    return true;
}

/**
 * @brief Turn the display on (send 0x29) without affecting backlight brightness.
 *
 * No-op when not initialized or already on; failures are logged.
 */
void lcd_display_on(void)
{
    if (s_lcd_ready && !s_display_on) {
        s_display_on = st7789_write(0x29, QOSA_NULL, 0);
        if (s_display_on) {
            QLOGI("[tree] lcd: display on");
        } else {
            QLOGE("[tree] lcd: display on failed");
        }
    }
}

/**
 * @brief Turn the display off (send 0x28) without affecting the backlight PWM state.
 *
 * No-op when not initialized or already off; failures are logged.
 */
void lcd_display_off(void)
{
    if (s_lcd_ready && s_display_on) {
        if (st7789_write(0x28, QOSA_NULL, 0)) {
            s_display_on = false;
            QLOGI("[tree] lcd: display off");
        } else {
            QLOGE("[tree] lcd: display off failed");
        }
    }
}

/**
 * @brief Set backlight brightness in percent.
 *
 * The first non-zero value also turns the display on (anti-garbage sequencing).
 * If backlight PWM init failed, only the display-on logic runs and the
 * brightness setting is ignored.
 *
 * @param percent Brightness percent, 0 = off, 100 = brightest; values above 100 are treated as 100.
 */
void lcd_set_backlight(uint8_t percent)
{
    if (percent > 0) {
        lcd_display_on();
    }
    if (!s_bl_ready) {
        return;
    }
    if (percent > 100) {
        percent = 100;
    }
    if (LOG_LCD_ENABLE) QLOGI("[tree] lcd: backlight %u%%", (unsigned int)percent);
    if (percent == 0) {
        (void)qosa_pwm_disable(LCD_BL_PWM_SEL);
    } else {
        (void)qosa_pwm_enable(LCD_BL_PWM_SEL, (qosa_uint32_t)percent * LCD_BL_PWM_PERIOD / 100U);
    }
}

/**
 * @brief Write a block of RGB565 pixels into a screen rectangle.
 *
 * Pixels are row-major (row 0 first); they are converted to the ST7789
 * high-byte-first wire order and sent over SPI in LCD_TX_BUF_SIZE chunks.
 *
 * @param x Top-left column (logical screen coordinates).
 * @param y Top-left row (logical screen coordinates).
 * @param w Region width (pixels), non-zero and x+w must not exceed LCD_WIDTH.
 * @param h Region height (pixels), non-zero and y+h must not exceed LCD_HEIGHT.
 * @param pixels RGB565 pixel array, at least w*h entries, must not be NULL.
 * @return true when all pixels were sent; false when not initialized, invalid arguments, or SPI failure.
 */
bool lcd_draw(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *pixels)
{
    uint32_t total;
    uint32_t done = 0;
    bool ok = true;
    qosa_time_t start_ms = 0;

    if (!s_lcd_ready || pixels == QOSA_NULL || w == 0 || h == 0 ||
        x + w > LCD_WIDTH || y + h > LCD_HEIGHT) {
        if (LOG_LCD_ENABLE) {
            QLOGW("[tree] lcd: draw rejected (ready=%d x=%u y=%u w=%u h=%u)",
                  (int)s_lcd_ready, (unsigned int)x, (unsigned int)y,
                  (unsigned int)w, (unsigned int)h);
        }
        return false;
    }
    if (LOG_LCD_ENABLE) {
        start_ms = qosa_get_system_time_milliseconds();
        QLOGD("[tree] lcd: draw (%u,%u) %ux%u start", (unsigned int)x, (unsigned int)y,
          (unsigned int)w, (unsigned int)h);
    }
    if (!st7789_begin_pixels(x, y, x + w - 1, y + h - 1)) {
        QLOGE("[tree] lcd: draw set window failed");
        return false;
    }
    total = (uint32_t)w * h;
    while (ok && done < total) {
        uint32_t n = total - done;
        uint32_t i;

        if (n > LCD_TX_BUF_SIZE / 2) {
            n = LCD_TX_BUF_SIZE / 2;
        }
        /* ST7789 requires RGB565 high byte first */
        for (i = 0; i < n; i++) {
            s_tx_buf[2 * i] = (uint8_t)(pixels[done + i] >> 8);
            s_tx_buf[2 * i + 1] = (uint8_t)pixels[done + i];
        }
        ok = lcd_spi_send(s_tx_buf, n * 2);
        done += n;
    }
    st7789_end_pixels();
    if (ok) {
        if (LOG_LCD_ENABLE) {
            QLOGD("[tree] lcd: refresh %u px done in %u ms", (unsigned int)total,
                  (unsigned int)(qosa_get_system_time_milliseconds() - start_ms));
        }
    } else {
        QLOGE("[tree] lcd: refresh failed after %u/%u px", (unsigned int)done, (unsigned int)total);
    }
    return ok;
}

/**
 * @brief Fill a screen rectangle with a single RGB565 color.
 *
 * The TX buffer is filled with the target color once, then resent in chunks;
 * the caller does not need to provide a pixel array.
 *
 * @param x Top-left column (logical screen coordinates).
 * @param y Top-left row (logical screen coordinates).
 * @param w Region width (pixels), non-zero and x+w must not exceed LCD_WIDTH.
 * @param h Region height (pixels), non-zero and y+h must not exceed LCD_HEIGHT.
 * @param color RGB565 color (e.g. 0xF800 red, 0x07E0 green, 0x001F blue).
 * @return true when the fill completed; false when not initialized, invalid arguments, or SPI failure.
 */
bool lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    uint32_t total;
    uint32_t done = 0;
    bool ok = true;
    uint32_t i;
    qosa_time_t start_ms;

    if (!s_lcd_ready || w == 0 || h == 0 ||
        x + w > LCD_WIDTH || y + h > LCD_HEIGHT) {
        if (LOG_LCD_ENABLE) {
            QLOGW("[tree] lcd: fill rejected (ready=%d x=%u y=%u w=%u h=%u)",
                  (int)s_lcd_ready, (unsigned int)x, (unsigned int)y,
                  (unsigned int)w, (unsigned int)h);
        }
        return false;
    }
    start_ms = qosa_get_system_time_milliseconds();
    if (LOG_LCD_ENABLE) {
        QLOGD("[tree] lcd: fill (%u,%u) %ux%u color=0x%04x start", (unsigned int)x, (unsigned int)y,
              (unsigned int)w, (unsigned int)h, (unsigned int)color);
    }
    if (!st7789_begin_pixels(x, y, x + w - 1, y + h - 1)) {
        QLOGE("[tree] lcd: fill set window failed");
        return false;
    }
    for (i = 0; i < LCD_TX_BUF_SIZE / 2; i++) {
        s_tx_buf[2 * i] = (uint8_t)(color >> 8);
        s_tx_buf[2 * i + 1] = (uint8_t)color;
    }
    total = (uint32_t)w * h;
    while (ok && done < total) {
        uint32_t n = total - done;

        if (n > LCD_TX_BUF_SIZE / 2) {
            n = LCD_TX_BUF_SIZE / 2;
        }
        ok = lcd_spi_send(s_tx_buf, n * 2);
        done += n;
    }
    st7789_end_pixels();
    if (ok) {
        if (LOG_LCD_ENABLE) {
            QLOGD("[tree] lcd: refresh %u px done in %u ms", (unsigned int)total,
                  (unsigned int)(qosa_get_system_time_milliseconds() - start_ms));
        }
    } else {
        QLOGE("[tree] lcd: refresh failed after %u/%u px", (unsigned int)done, (unsigned int)total);
    }
    return ok;
}

/**
 * @brief Fill the whole screen with one color (clear).
 *
 * Equivalent to lcd_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, color).
 *
 * @param color RGB565 color; pass 0x0000 for black.
 * @return true when the clear completed; false when not initialized or SPI failure.
 */
bool lcd_clear(uint16_t color)
{
    return lcd_fill(0, 0, LCD_WIDTH, LCD_HEIGHT, color);
}

/**
 * @brief Draw one character at (x,y) (height 24, width per glyph: CJK 24 / digits 12).
 *
 * Looks up the glyph bitmap, expands it pixel by pixel into RGB565 (static
 * buffer, off the task stack), then sends it via lcd_draw.
 *
 * @param x Top-left column of the character.
 * @param y Top-left row of the character.
 * @param ch Unicode code point.
 * @param fg Foreground (stroke) color.
 * @param bg Background color.
 * @return true on success; false when the glyph is missing, invalid arguments, or SPI failure.
 */
bool lcd_draw_char(uint16_t x, uint16_t y, uint32_t ch, uint16_t fg, uint16_t bg)
{
    const font_glyph_t *glyph = font_get(ch);
    uint32_t width;
    uint32_t row_bytes;
    uint32_t i;

    if (glyph == QOSA_NULL) {
        if (LOG_LCD_ENABLE) QLOGW("[tree] lcd: glyph U+%04X not in font", (unsigned int)ch);
        return false;
    }
    width = glyph->width;
    row_bytes = (width + 7) / 8;
    for (i = 0; i < width * glyph->height; i++) {
        uint32_t row = i / width;
        uint32_t col = i % width;
        uint8_t bits = glyph->bitmap[row * row_bytes + (col >> 3)];
        s_char_buf[i] = (bits & (0x80U >> (col & 7))) ? fg : bg;
    }
    return lcd_draw(x, y, (uint16_t)width, glyph->height, s_char_buf);
}

/**
 * @brief Decode one code point from a UTF-8 sequence.
 *
 * @param s Pointer to the first byte of the sequence.
 * @param cp Output parameter receiving the decoded Unicode code point.
 * @return Bytes consumed; 1 for invalid sequences (skip one byte).
 */
static uint32_t utf8_next(const char *s, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;

    if (p[0] < 0x80) {
        *cp = p[0];
        return 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
              ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *cp = p[0];
    return 1;
}

/**
 * @brief Draw one line of UTF-8 text from (x,y), advancing by each glyph's actual width.
 *
 * CJK/symbols advance 24, digits/dash advance 12 (compact, no gaps).
 * Missing characters render as a space with a warning; drawing stops and
 * returns false at the right edge.
 *
 * @param x Starting column.
 * @param y Starting row.
 * @param utf8 UTF-8 string.
 * @param fg Foreground color.
 * @param bg Background color.
 * @return true when the whole line was drawn; false on any character SPI failure or clipping.
 */
bool lcd_draw_string(uint16_t x, uint16_t y, const char *utf8, uint16_t fg, uint16_t bg)
{
    const char *s = utf8;
    uint16_t cx = x;
    bool ok = true;

    if (utf8 == QOSA_NULL) {
        return false;
    }
    while (*s != '\0') {
        uint32_t cp;
        const font_glyph_t *glyph;
        uint16_t w;

        s += utf8_next(s, &cp);
        glyph = font_get(cp);
        w = (glyph != QOSA_NULL) ? glyph->width : FONT_MAX_WIDTH;
        if (cx + w > LCD_WIDTH) {
            if (LOG_LCD_ENABLE) QLOGW("[tree] lcd: string clipped at x=%u", (unsigned int)cx);
            return false;
        }
        if (!lcd_draw_char(cx, y, cp, fg, bg)) {
            /* Missing characters are replaced with a space to keep layout; abort on SPI failure */
            if (glyph == QOSA_NULL) {
                ok = lcd_draw_char(cx, y, ' ', fg, bg) && ok;
            } else {
                return false;
            }
        }
        cx += w;
    }
    return ok;
}
/**
 * @brief Compute the rendered pixel width of a UTF-8 string with the current font (sum of proportional widths).
 *
 * @param utf8 UTF-8 string; NULL counts as 0.
 * @return Pixel width; missing characters count as a space.
 */
uint16_t lcd_string_width(const char *utf8)
{
    const char *s = utf8;
    uint16_t w = 0;

    if (utf8 == QOSA_NULL) {
        return 0;
    }
    while (*s != '\0') {
        uint32_t cp;
        const font_glyph_t *glyph;

        s += utf8_next(s, &cp);
        glyph = font_get(cp);
        w += (glyph != QOSA_NULL) ? glyph->width : font_get(' ')->width;
    }
    return w;
}

/**
 * @brief Draw one line of ASCII text with the 28px title glyphs (title characters only).
 *
 * @param x Starting column.
 * @param y Starting row.
 * @param text ASCII text.
 * @param fg Foreground color.
 * @param bg Background color.
 * @return true when everything was drawn; false on missing glyphs or clipping/failure.
 */
static bool lcd_draw_title(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg)
{
    uint16_t cx = x;

    while (*text != '\0') {
        const font_glyph_t *glyph = font28_get((uint8_t)*text);
        uint32_t width;
        uint32_t row_bytes;
        uint32_t i;

        if (glyph == QOSA_NULL) {
            if (LOG_LCD_ENABLE) QLOGW("[tree] lcd: title glyph '%c' missing", *text);
            return false;
        }
        width = glyph->width;
        row_bytes = (width + 7) / 8;
        for (i = 0; i < width * glyph->height; i++) {
            uint32_t row = i / width;
            uint32_t col = i % width;
            uint8_t bits = glyph->bitmap[row * row_bytes + (col >> 3)];
            s_char_buf[i] = (bits & (0x80U >> (col & 7))) ? fg : bg;
        }
        if (!lcd_draw(cx, y, (uint16_t)width, glyph->height, s_char_buf)) {
            return false;
        }
        cx += (uint16_t)width;
        text++;
    }
    return true;
}

/**
 * @brief Compute the rendered width of 32-row title text.
 *
 * @param text ASCII title text.
 * @return Pixel width.
 */
static uint16_t lcd_title_width(const char *text)
{
    uint16_t w = 0;

    while (*text != '\0') {
        const font_glyph_t *glyph = font28_get((uint8_t)*text);

        w += (glyph != QOSA_NULL) ? glyph->width : 0;
        text++;
    }
    return w;
}

/**
 * @brief Draw an arbitrary-size monochrome bitmap (row-major, (w+7)/8 bytes per row, MSB leftmost).
 *
 * Expands and sends one row at a time as RGB565, reusing the static glyph
 * buffer (single-task drawing convention).
 *
 * @param x Top-left column.
 * @param y Top-left row.
 * @param w Bitmap width (pixels), bounded by the static buffer capacity per row.
 * @param h Bitmap height (pixels).
 * @param bitmap Bitmap data, h * ((w+7)/8) bytes.
 * @param fg Foreground color (set pixels).
 * @param bg Background color.
 * @return true on success; false on invalid arguments or SPI failure.
 */
bool lcd_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint8_t *bitmap, uint16_t fg, uint16_t bg)
{
    uint16_t row_bytes = (w + 7) / 8;
    uint16_t row;
    uint16_t col;

    if (bitmap == QOSA_NULL || w == 0 || h == 0 || w > FONT_MAX_WIDTH * 32) {
        return false;
    }
    for (row = 0; row < h; row++) {
        const uint8_t *src = bitmap + (uint32_t)row * row_bytes;

        for (col = 0; col < w; col++) {
            s_char_buf[col] = (src[col >> 3] & (0x80U >> (col & 7))) ? fg : bg;
        }
        if (!lcd_draw(x, y + row, w, 1, s_char_buf)) {
            return false;
        }
    }
    return true;
}

/* ============================================================
 * LCD display task: subscribes to temp/humidity events and posts them to an
 * internal queue; the task waits on the queue with a timeout and drives the
 * snow animation in the gaps (keeping the single-task drawing convention).
 * ============================================================ */
#define LCD_TASK_STACK_SIZE 4096U
#define LCD_SAMPLE_Q_DEPTH  4U

static qosa_msgq_t s_sample_q = QOSA_NULL;

/**
 * @brief Temp/humidity event callback: post the sample to the LCD internal queue (non-blocking, drop when full).
 *
 * Runs in the aht20 task context and only performs one queue post.
 *
 * @param id Event ID.
 * @param data Pointer to event_sensor_sample_t.
 */
static void lcd_on_sample(event_id_e id, const void *data)
{
    const event_sensor_sample_t *evt = (const event_sensor_sample_t *)data;

    (void)id;
    if (s_sample_q != QOSA_NULL && evt != QOSA_NULL) {
        if (qosa_msgq_release(s_sample_q, sizeof(*evt), (qosa_uint8_t *)evt, QOSA_NO_WAIT) != QOSA_OK) {
            QLOGW("[tree] lcd: sample queue full, dropped");
        }
    }
}

/**
 * @brief Wait for one sample with a timeout: 1 = received, 0 = timeout (keep animating), -1 = error.
 *
 * @param out Output sample.
 * @param timeout_ms Timeout in milliseconds.
 * @return As above.
 */
static int lcd_sample_wait(event_sensor_sample_t *out, uint32_t timeout_ms)
{
    int ret;

    if (s_sample_q == QOSA_NULL) {
        return -1;
    }
    ret = qosa_msgq_wait(s_sample_q, (qosa_uint8_t *)out, sizeof(*out), timeout_ms);
    if (ret == QOSA_OK) {
        return 1;
    }
    if (ret == QOSA_ERROR_MSGQ_TIMEOUT_ERR) {
        return 0;
    }
    return -1;
}

static qosa_task_t s_lcd_task = QOSA_NULL;

/**
 * @brief Draw a 1~3 digit value centered in the 3-slot digit container (clear first to avoid ghosts).
 *
 * @param vx Container start column.
 * @param y Row start.
 * @param digits Digit string (1~3 characters, "--" on failure).
 */
static void lcd_draw_value(uint16_t vx, uint16_t y, const char *digits)
{
    uint16_t n = 0;
    uint16_t dx;
    uint16_t i;

    while (digits[n] != '\0') {
        n++;
    }
    dx = vx + (3U - n) * (FONT_DIGIT_WIDTH / 2);
    lcd_fill(vx, y, 3 * FONT_DIGIT_WIDTH, FONT_HEIGHT, 0x0000);
    for (i = 0; i < n; i++) {
        lcd_draw_char(dx + i * FONT_DIGIT_WIDTH, y, (uint8_t)digits[i], 0xFFFF, 0x0000);
    }
}

/**
 * @brief Format a sample value into a 1~3 digit display string ("--" on failure).
 *
 * @param value Integer display value (temperature degC / humidity %).
 * @param valid Whether the sample is valid.
 * @param max Valid upper bound (99 for temperature, 100 for humidity).
 * @param out Output buffer, at least 4 bytes.
 */
static void lcd_format_value(int value, bool valid, int max, char *out)
{
    if (!valid || value < 0 || value > max) {
        out[0] = '-'; out[1] = '-'; out[2] = '\0';
        return;
    }
    if (value < 10) {
        out[0] = (char)('0' + value); out[1] = '\0';
    } else if (value < 100) {
        out[0] = (char)('0' + value / 10); out[1] = (char)('0' + value % 10); out[2] = '\0';
    } else {
        out[0] = '1'; out[1] = '0'; out[2] = '0'; out[3] = '\0';
    }
}

/* ============================================================
 * Snow animation: randomly spawn snow above the Christmas tree area, fall
 * vertically, disappear at the tree bottom. Advanced by the LCD task in the
 * gaps between queue-wait timeouts (single-task drawing, no races).
 * ============================================================ */


/* Tree drawing area (matches the lcd_draw_bitmap arguments in lcd_task_entry) */
#define SNOW_AREA_X      20U
#define SNOW_AREA_Y      60U
#define SNOW_AREA_W      TREE_IMG_WIDTH
#define SNOW_AREA_BOTTOM (SNOW_AREA_Y + TREE_IMG_HEIGHT)

typedef struct {
    uint16_t x;
    uint16_t y;
    bool active;
} snow_flake_t;

static snow_flake_t s_snow[SNOW_MAX_FLAKES];
static uint32_t s_snow_rng = 0x5EED2026U;

/* xorshift32: lightweight PRNG, avoids depending on libc rand */
/**
 * @brief xorshift32 pseudo-random number (for the snow animation, no libc rand dependency).
 *
 * @return 32-bit pseudo-random number.
 */
static uint32_t snow_rand(void)
{
    uint32_t x = s_snow_rng;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_snow_rng = x;
    return x;
}

/* ---- Big flakes (9x9 six-arm lines): up to 4 on screen, spawned per-frame by chance, falling at random x ---- */


typedef struct {
    uint16_t x;      /* Top-left corner */
    uint16_t y;
    bool active;
} big_flake_t;

static big_flake_t s_big_flakes[BIG_FLAKE_MAX];

/* Composed frame buffer: a monochrome copy of the tree area (1 = white).
 * Each frame is composed in memory then pushed as a whole, so the screen
 * never shows an "erased but not yet redrawn" intermediate state -- flicker
 * is eliminated by design. */
static uint8_t s_scene[TREE_IMG_HEIGHT * TREE_IMG_ROW_BYTES];

/**
 * @brief Set one pixel white in the composed scene buffer (out-of-bounds ignored).
 *
 * @param tx Column within the tree area.
 * @param ty Row within the tree area.
 */
static void scene_set(uint16_t tx, uint16_t ty)
{
    if (tx < TREE_IMG_WIDTH && ty < TREE_IMG_HEIGHT) {
        s_scene[ty * TREE_IMG_ROW_BYTES + (tx >> 3)] |= (uint8_t)(0x80U >> (tx & 7));
    }
}

/* Spawn-area overlap prevention: new snow is rectangle-intersection tested
 * against existing snow within the top spawn band; on overlap retry with a
 * new random x, and give up spawning this frame when retries run out. */


/* Whether a small dot occupies the top spawn band at this x (x distance within the gap and y still in the band) */
/**
 * @brief Check whether a small dot already occupies the given x in the top spawn band (overlap prevention).
 *
 * @param x Candidate spawn column.
 * @return true when occupied; retry at another position.
 */
static bool snow_top_blocked(uint16_t x)
{
    uint16_t i;

    for (i = 0; i < SNOW_MAX_FLAKES; i++) {
        if (s_snow[i].active &&
            s_snow[i].y < SNOW_AREA_Y + SNOWFLAKE_H + SNOW_GAP_PX) {
            uint16_t dx = (s_snow[i].x > x) ? (s_snow[i].x - x) : (x - s_snow[i].x);

            if (dx <= SNOW_GAP_PX) {
                return true;
            }
        }
    }
    return false;
}

/* Whether a big flake occupies the top spawn band (9x9 bounding box + gap intersection) */
/**
 * @brief Check whether a candidate big-flake position overlaps existing snow in the top spawn band (bbox + gap).
 *
 * @param x Candidate big-flake top-left column.
 * @return true on overlap; retry at another position.
 */
static bool big_top_blocked(uint16_t x)
{
    uint16_t i;

    for (i = 0; i < BIG_FLAKE_MAX; i++) {
        if (s_big_flakes[i].active &&
            s_big_flakes[i].y < SNOW_AREA_Y + SNOWFLAKE_H + SNOW_GAP_PX) {
            /* x interval [x, x+9) intersects [fx-gap, fx+9+gap) */
            if (x + SNOWFLAKE_W + SNOW_GAP_PX > s_big_flakes[i].x &&
                s_big_flakes[i].x + SNOWFLAKE_W + SNOW_GAP_PX > x) {
                return true;
            }
        }
    }
    /* Against small dots at the top: the dot falls inside the flake bbox + gap */
    for (i = 0; i < SNOW_MAX_FLAKES; i++) {
        if (s_snow[i].active &&
            s_snow[i].y < SNOW_AREA_Y + SNOWFLAKE_H + SNOW_GAP_PX &&
            s_snow[i].x + SNOW_GAP_PX >= x &&
            s_snow[i].x < x + SNOWFLAKE_W + SNOW_GAP_PX) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Advance one snow frame: update dot/flake positions -> compose in memory (tree + snow) -> push as a whole.
 *
 * Each frame transfers a fixed 80x120 monochrome bitmap expanded to RGB565
 * (sent row by row, ~1ms at 26MHz); no per-pixel erase/write, no flicker states.
 */
static void snow_step(void)
{
    uint16_t i;
    uint16_t row;
    uint16_t col;

    /* 1) Spawn/advance small dots (retry x on overlap; skip spawning this frame when retries run out) */
    if ((snow_rand() % 100U) < SNOW_SPAWN_PCT) {
        for (i = 0; i < SNOW_MAX_FLAKES; i++) {
            if (!s_snow[i].active) {
                uint16_t t;

                for (t = 0; t < SNOW_SPAWN_TRIES; t++) {
                    uint16_t nx = SNOW_AREA_X + (snow_rand() % SNOW_AREA_W);

                    if (!snow_top_blocked(nx) && !big_top_blocked(nx)) {
                        s_snow[i].x = nx;
                        s_snow[i].y = SNOW_AREA_Y;
                        s_snow[i].active = true;
                        break;
                    }
                }
                break;
            }
        }
    }
    for (i = 0; i < SNOW_MAX_FLAKES; i++) {
        if (!s_snow[i].active) {
            continue;
        }
        s_snow[i].y += SNOW_STEP_PX;
        if (s_snow[i].y >= SNOW_AREA_BOTTOM) {
            s_snow[i].active = false;
        }
    }

    /* 2) Spawn/advance big flakes (retry x on overlap; skip spawning this frame when retries run out) */
    if ((snow_rand() % 100U) < BIG_FLAKE_SPAWN_PCT) {
        for (i = 0; i < BIG_FLAKE_MAX; i++) {
            if (!s_big_flakes[i].active) {
                uint16_t t;

                for (t = 0; t < SNOW_SPAWN_TRIES; t++) {
                    uint16_t nx = SNOW_AREA_X +
                        (snow_rand() % (SNOW_AREA_W - SNOWFLAKE_W + 1));

                    if (!big_top_blocked(nx)) {
                        s_big_flakes[i].x = nx;
                        s_big_flakes[i].y = SNOW_AREA_Y;
                        s_big_flakes[i].active = true;
                        break;
                    }
                }
                break;
            }
        }
    }
    for (i = 0; i < BIG_FLAKE_MAX; i++) {
        if (!s_big_flakes[i].active) {
            continue;
        }
        s_big_flakes[i].y += 1;
        if (s_big_flakes[i].y + SNOWFLAKE_H >= SNOW_AREA_BOTTOM) {
            s_big_flakes[i].active = false;
        }
    }

    /* 3) Compose in memory: tree base bitmap + snow dots + flake lines */
    memcpy(s_scene, tree_img_bitmap, sizeof(s_scene));
    for (i = 0; i < SNOW_MAX_FLAKES; i++) {
        if (s_snow[i].active) {
            scene_set(s_snow[i].x - SNOW_AREA_X, s_snow[i].y - SNOW_AREA_Y);
        }
    }
    for (i = 0; i < BIG_FLAKE_MAX; i++) {
        uint16_t fr;
        uint16_t fc;

        if (!s_big_flakes[i].active) {
            continue;
        }
        for (fr = 0; fr < SNOWFLAKE_H; fr++) {
            uint16_t bits = ((uint16_t)snowflake_bitmap[fr * SNOWFLAKE_ROW_BYTES] << 8) |
                            snowflake_bitmap[fr * SNOWFLAKE_ROW_BYTES + 1];

            for (fc = 0; fc < SNOWFLAKE_W; fc++) {
                if (bits & (0x100U >> fc)) {
                    scene_set(s_big_flakes[i].x - SNOW_AREA_X + fc,
                              s_big_flakes[i].y - SNOW_AREA_Y + fr);
                }
            }
        }
    }

    /* 4) Push the whole frame: expand RGB565 row by row, one window per row (120 row commands, no intermediate state) */
    for (row = 0; row < TREE_IMG_HEIGHT; row++) {
        const uint8_t *src = s_scene + row * TREE_IMG_ROW_BYTES;

        for (col = 0; col < TREE_IMG_WIDTH; col++) {
            s_char_buf[col] = (src[col >> 3] & (0x80U >> (col & 7))) ? 0xFFFF : 0x0000;
        }
        (void)lcd_draw(SNOW_AREA_X, SNOW_AREA_Y + row, TREE_IMG_WIDTH, 1, s_char_buf);
    }
}

/**
 * @brief Draw the Light row: redraw label + state (on + sun / off), full-row coverage without ghosts.
 *
 * The label stays resident and is never erased (small-width writes could
 * occasionally drop glyphs and lose the colon); the clear region starts
 * after the label's rendered width + 2px and extends to the unit column's right edge.
 *
 * @param x0 Label start column.
 * @param ux Unit column start (sun icon position).
 * @param y Row start.
 * @param on true = strip lit.
 */
static void lcd_draw_light_state(uint16_t x0, uint16_t ux, uint16_t y, bool on)
{
    /* The label stays resident. The state region is fixed at [x0+66=178, unit column right edge).
     * Both on/off are drawn from 178 (inside the clear region): off is 36px wide;
     * right-aligning it to ux=204 would start at 168 and overwrite the label's
     * colon (169~174) -- that was the root cause of the vanishing colon and the
     * leftover 'o' on off->on transitions. */
    uint16_t sx = x0 + 66;

    lcd_fill(sx, y, ux + FONT_MAX_WIDTH - sx, FONT_HEIGHT, 0x0000);
    if (on) {
        lcd_draw_string(sx, y, "on", 0xFFFF, 0x0000);
        lcd_draw_char(ux, y, 0x2600, 0xFFFF, 0x0000); /* Sun icon */
    } else {
        lcd_draw_string(sx, y, "off", 0xFFFF, 0x0000);
    }
}

/**
 * @brief LCD task body: draw the static UI, block on messages, redraw containers only when values change.
 *
 * Layout (240x240): title "Christmas" (32px) centered in the top-right area,
 * shifted left by two glyph widths; the Christmas tree is centered in the
 * left half (0~120); the three rows Temp/Hum/Light are evenly spaced below
 * the title with fixed value/unit column alignment; Light shows on + sun.
 *
 * @param argv Unused.
 */
static void lcd_task_entry(void *argv)
{
    /* Right column shifted left by one glyph width (12): labels 112, value containers 172, units 204 (204+24=228, 12px right margin) */
    const uint16_t x0 = 112;
    const uint16_t vx = 172;
    const uint16_t ux = 204;
    const uint16_t y1 = 88;
    const uint16_t y2 = 136;
    const uint16_t y3 = 184;
    char prev1[4] = "--";
    char prev2[4] = "--";
    bool prev_light = ws2812_is_on(); /* Match the first-screen drawing to avoid a redundant redraw on the first loop */

    (void)argv;

    QLOGI("[tree] lcd task: init start");
    if (!lcd_init()) {
        QLOGE("[tree] lcd task: init failed, task exits");
        s_lcd_task = QOSA_NULL;
        return;
    }
    lcd_set_backlight(80);
    lcd_clear(0x0000);
    /* Title: centered in the top-right area then shifted left two glyph widths (2x16=32px), y=16 */
    lcd_draw_title(120 + (120 - lcd_title_width("Christmas")) / 2 - 2 * 16, 16,
                   "Christmas", 0xFFFF, 0x0000);
    /* Christmas tree: horizontally centered in the left half (0~120), vertically centered on screen */
    lcd_draw_bitmap((120 - TREE_IMG_WIDTH) / 2, (LCD_HEIGHT - TREE_IMG_HEIGHT) / 2,
                    TREE_IMG_WIDTH, TREE_IMG_HEIGHT, tree_img_bitmap, 0xFFFF, 0x0000);
    /* Right-column labels and fixed units */
    lcd_draw_string(x0, y1, "Temp:", 0xFFFF, 0x0000);
    lcd_draw_string(x0, y2, "Hum:", 0xFFFF, 0x0000);

    lcd_draw_char(ux, y1, 0x2103, 0xFFFF, 0x0000); /* Degree Celsius */
    lcd_draw_char(ux, y2, '%', 0xFFFF, 0x0000);
    /* Light row: label drawn once and kept resident; the state region refreshes with the strip switch */
    lcd_draw_string(x0, y3, "Light:", 0xFFFF, 0x0000);
    lcd_draw_light_state(x0, ux, y3, ws2812_is_on());
    lcd_draw_value(vx, y1, "--");
    lcd_draw_value(vx, y2, "--");
    QLOGI("[tree] lcd task: static UI ready, waiting for samples");

    while (1) {
        event_sensor_sample_t msg;
        char cur1[4];
        char cur2[4];
        int got = lcd_sample_wait(&msg, SNOW_FRAME_MS);

        if (got < 0) {
            QLOGE("[tree] lcd task: queue wait failed, task exits");
            break;
        }
        /* Check the strip switch each frame; redraw the Light row only on change */
        if (ws2812_is_on() != prev_light) {
            prev_light = ws2812_is_on();
            lcd_draw_light_state(x0, ux, y3, prev_light);
        }
        if (got == 0) {
            snow_step(); /* Wait-timeout frame: advance the snow animation */
            continue;
        }
        lcd_format_value((int)(msg.temperature_tenths / 10), msg.valid, 99, cur1);
        lcd_format_value((int)(msg.humidity_tenths / 10U), msg.valid, 100, cur2);

        if (cur1[0] != prev1[0] || cur1[1] != prev1[1] || cur1[2] != prev1[2]) {
            lcd_draw_value(vx, y1, cur1);
            prev1[0] = cur1[0]; prev1[1] = cur1[1]; prev1[2] = cur1[2];
        }
        if (cur2[0] != prev2[0] || cur2[1] != prev2[1] || cur2[2] != prev2[2]) {
            lcd_draw_value(vx, y2, cur2);
            prev2[0] = cur2[0]; prev2[1] = cur2[1]; prev2[2] = cur2[2];
        }
    }
}

/**
 * @brief Create the LCD display task: create the sample queue, subscribe to temp/humidity events, start the task (once).
 *
 * On queue creation failure an error is logged and startup is aborted.
 */
void lcd_app_start(void)
{
    int ret;

    if (s_lcd_task != QOSA_NULL) {
        return;
    }
    if (s_sample_q == QOSA_NULL &&
        qosa_msgq_create(&s_sample_q, sizeof(event_sensor_sample_t), LCD_SAMPLE_Q_DEPTH) != QOSA_OK) {
        QLOGE("[tree] lcd: sample queue create failed");
        s_sample_q = QOSA_NULL;
        return;
    }
    (void)event_subscribe(EVT_SENSOR_SAMPLE, lcd_on_sample);
    ret = qosa_task_create(&s_lcd_task, LCD_TASK_STACK_SIZE, QOSA_PRIORITY_NORMAL, "lcd_ui",
                           lcd_task_entry, QOSA_NULL);
    if (ret != QOSA_OK) {
        QLOGE("[tree] lcd task: create failed: %d", ret);
        s_lcd_task = QOSA_NULL;
    }
}