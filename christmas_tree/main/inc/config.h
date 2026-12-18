#ifndef CONFIG_H
#define CONFIG_H

/* =====================================================================
 * ST7789 LCD hardware configuration (1.54-inch 240x240, EG800ZCN_LA)
 *
 * This file centralizes all hardware-related macros of the LCD module;
 * lcd.h provides #ifndef fallback defaults, and definitions here take
 * precedence. Rewiring or swapping the panel only requires editing this file.
 * ===================================================================== */

/* ---------------- Physical pin numbers ----------------
 * Module physical pin numbers (not GPIO numbers), passed to qosa_pin_set_func().
 * When changed, update the matching *_PIN_FUNC function numbers below. */
#define LCD_MOSI_PIN 63 /* SPI data out (master -> panel), wire to panel SDA/SDI */
#define LCD_SCLK_PIN 49 /* SPI clock, wire to panel SCL/SCK */
#define LCD_CS_PIN   64 /* Chip select, driven automatically by hardware SPI1_CS, active low, wire to panel CS */
#define LCD_DC_PIN   25 /* Data/command select: low = command byte, high = parameter or pixel, wire to panel DC/RS */
#define LCD_RST_PIN  66 /* Hardware reset, active low, wire to panel RES/RST */
#define LCD_BL_PIN   62 /* Backlight, PWM output for brightness, wire to panel BLK/BL */

/* ---------------- Pin mux function numbers ----------------
 * func argument of qosa_pin_set_func(): 0=GPIO, 1=SPI1, 5=PWM0.
 * The function number must match the pin in the chip pin-mux table,
 * otherwise the peripheral produces no output. */
#define LCD_MOSI_PIN_FUNC 1 /* Pin 63 muxed as SPI1_MOSI */
#define LCD_SCLK_PIN_FUNC 1 /* Pin 49 muxed as SPI1_SCLK */
#define LCD_CS_PIN_FUNC   1 /* Pin 64 muxed as SPI1_CS (hardware chip select, auto low/high around each spi_write) */
#define LCD_DC_PIN_FUNC   0 /* Pin 23 muxed as GPIO */
#define LCD_RST_PIN_FUNC  0 /* Pin 66 muxed as GPIO */
#define LCD_BL_PIN_FUNC   5 /* Pin 62 muxed as PWM0 */

/* Backlight PWM channel number; must match the PWM peripheral selected by LCD_BL_PIN_FUNC */
#define LCD_BL_PWM_SEL 0

/* ---------------- SPI and reset timing ---------------- */
#define LCD_SPI_PORT          QOSA_SPI_PORT1     /* SPI controller port; must match the MOSI/SCLK pin mux functions */
#define LCD_SPI_CLK           QOSA_SPI_CLK_26MHZ /* SPI clock rate; higher speeds up refresh, too high causes artifacts/data loss */
#define LCD_RESET_LOW_MS      20                 /* Reset low hold time (ms); too short leaves reset incomplete */
#define LCD_RESET_RECOVERY_MS 120                /* Wait after reset release (ms); too short may fail register writes */

/* ---------------- Panel geometry ----------------
 * Logical resolution and GRAM mapping. Adjust these macros when the image
 * is shifted/mirrored or edges are missing. */
#define LCD_WIDTH    240  /* Logical width (pixels); bounds checks and lcd_clear range */
#define LCD_HEIGHT   240  /* Logical height (pixels) */
#define LCD_MADCTL   0x00 /* 0x36 scan direction: bit7 MY row mirror / bit6 MX column mirror / bit5 MV row-column swap.
                           * 0x00 native portrait; 0x60 (MV|MX) landscape; 0xC0 (MY|MX) rotated 180 degrees.
                           * If width/height differ after rotation, swap LCD_WIDTH/HEIGHT accordingly. */
#define LCD_X_OFFSET 0    /* Column start offset: added to all column coordinates when writing GRAM.
                           * Some 240x240 panels have 240x320 GRAM and need an offset (commonly 0 or 80).
                           * Adjust when a strip is missing/extra on the left or right edge. */
#define LCD_Y_OFFSET 0    /* Row start offset: same as above, applied to row coordinates. Adjust for missing top/bottom edges. */

/* ---------------- Backlight PWM ----------------
 * PWM frequency = clock source / (prescaler+1) / period.
 * Default 26MHz/(25+1)/1000 = 1kHz: near the lower audible band with no visible flicker.
 * Duty = lcd_set_backlight(percent) * LCD_BL_PWM_PERIOD / 100. */
#define LCD_BL_PWM_CLK_SRC QOSA_FCLK_SEL_26M /* PWM counter clock source */
#define LCD_BL_PWM_PSC     25                /* Prescaler: actual division is PSC+1 */
#define LCD_BL_PWM_PERIOD  1000              /* Counts per PWM period; also the base for brightness conversion */

/* =====================================================================
 * AHT20 temperature/humidity sensor (software bit-bang I2C)
 * ===================================================================== */
#define AHT20_BB_SCL_PIN      57 /* CAM_I2C_SCL pin, wire to AHT20 SCL */
#define AHT20_BB_SDA_PIN      58 /* CAM_I2C_SDA pin, wire to AHT20 SDA */
#define AHT20_BB_SCL_PIN_FUNC 4  /* Pin 57 func 4 = GPIO18 (software I2C uses GPIO) */
#define AHT20_BB_SDA_PIN_FUNC 4  /* Pin 58 func 4 = GPIO19 */

/* Software I2C half-period busy-loop count: larger = slower and more robust */
#define AHT20_BB_HALF_DELAY_LOOPS  50U
/* Max polls waiting for SCL to go high after release (clock stretching); give up on timeout to avoid hanging */
#define AHT20_BB_SCL_TIMEOUT_LOOPS 1000U

/* =====================================================================
 * Light sensor module (ADC sampling)
 * ===================================================================== */
#define LIGHT_ADC_CHANNEL QOSA_ADC0_CHANNEL /* Light sensor output wired to ADC0 */
/* ADC range: LEVEL_0 no divider, max 1.6V; LEVEL_1 1/2 divider, max 3.2V;
 * LEVEL_2 1/4 divider, max 3.3V. Raise the range if the sensor output exceeds 1.6V */
#define LIGHT_ADC_SCALE   QOSA_ADC_SCALE_LEVEL_1

/* Voltage sampling/logging period (ms): smaller = faster refresh, more logs */
#define LIGHT_PERIOD_MS   2000U

/* =====================================================================
 * HC-SR501 PIR motion sensor (OUT high = person present)
 * ===================================================================== */
#define PIR_OUT_PIN      22 /* MAIN_CTS pin, wire to HC-SR501 OUT */
#define PIR_OUT_PIN_FUNC 0  /* Pin 22 func 0 = GPIO1 (input sampling) */

/* Level sampling period (ms): HC-SR501 output holds for seconds */
#define PIR_PERIOD_MS    200U

/* =====================================================================
 * Per-task data log switches (1=on 0=off; only gate I/W/D data logs, E-level errors always log)
 * ===================================================================== */
#define LOG_AHT20_ENABLE 0 /* Temperature/humidity sample data logs */
#define LOG_LIGHT_ENABLE 1 /* Light sensor voltage data logs */
#define LOG_LCD_ENABLE   0 /* LCD init/write data logs */
#define LOG_PIR_ENABLE   0 /* PIR state logs */
#define LOG_WS2812_ENABLE 0 /* LED strip on/off and state logs */

/* =====================================================================
 * WS2812 LED strip (240 LEDs, SPI0 4-bit encoding)
 * ===================================================================== */
#define WS2812_LED_COUNT   240U  /* Number of LEDs on the strip */
#define WS2812_DATA_PIN    67    /* I2C_SCL pin, wire to strip DIN */
#define WS2812_DATA_FUNC   1     /* Pin 67 func 1 = SPI0_MOSI */
#define WS2812_SPI_PORT    QOSA_SPI_PORT0
#define WS2812_SPI_CLK     QOSA_SPI_CLK_3_25MHZ /* Timing base for 4-bit encoding; do not change casually */

/* Effect speed controls */
#define WS2812_FRAME_MS    16U   /* Render frame interval (ms): ~60fps, smaller = smoother */
#define WS2812_HUE_STEP_X256 128U /* Hue advance per frame x256 (8.8 fixed point): 128 = 0.5 hue/frame, scroll speed */
#define WS2812_HUE_SPREAD  256U  /* Hue range covered by the strip: 256 = full rainbow, smaller = wider color bands */
#define WS2812_BRIGHTNESS  10U   /* Global brightness 0~255 */

/* Chase: interval (ms) per LED lit, smaller = faster */
#define WS2812_CHASE_STEP_MS   20U
/* Blink: half period (ms), lit and dark each last this long */
#define WS2812_BLINK_PERIOD_MS 500U
/* Effect-switch key: pin number + mux function (50 func 0 = GPIO37, press connects to ground) */
#define WS2812_KEY_PIN      50
#define WS2812_KEY_PIN_FUNC 0

/* Auto-advance to next effect on strip off->on: 1=on 0=off (keep last effect) */
#define WS2812_CYCLE_ON_POWER 1

/* Breathing: one full bright/dark cycle (ms) */
#define WS2812_BREATH_PERIOD_MS 3000U
/* Comet: tail length (LEDs) / step interval (ms) */
#define WS2812_COMET_TAIL     20U
#define WS2812_COMET_STEP_MS  25U
/* Christmas red/green/white: LEDs per segment / scroll interval per LED (ms) */
#define WS2812_CANDY_SEG      8U
#define WS2812_CANDY_STEP_MS  60U

/* =====================================================================
 * Application logic (app_logic)
 * ===================================================================== */
/* Strip turns on when light voltage > this threshold (mV) or a person is detected; otherwise off */
#define STRIP_LIGHT_ON_MV 1500

/* Brightness maps linearly from light voltage: 1000mV->10, 2000mV->255, clamped at both ends */
#define STRIP_DIM_MV          1000
#define STRIP_FULL_MV         2000
#define STRIP_DIM_BRIGHTNESS  10
#define STRIP_FULL_BRIGHTNESS 255

#endif /* CONFIG_H */
