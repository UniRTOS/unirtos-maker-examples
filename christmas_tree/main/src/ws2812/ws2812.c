/*
 * WS2812 LED strip driver (240 LEDs, SPI 4-bit encoding) -- ported from led_mpu6500_demo.
 *
 * Encoding: each source bit expands to an SPI nibble (1->0xE=1110, 0->0x8=1000);
 * at SPI 3.25MHz each nibble takes 1.23us, matching the WS2812 T0H/T1H timing.
 * Frame layout: [reset 256B] [240 LEDs x 12B] [reset 256B].
 * Failure recovery: on transfer error, close and reopen the port and retry once.
 */
#include "ws2812.h"

#include <string.h>

#include "config.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"
#include "qosa_spi.h"
#include "qosa_pinctrl.h"
#include "qosa_gpio.h"
#include "qosa_log.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

/* ---------- Parameters (config.h takes precedence) ---------- */
#ifndef WS2812_LED_COUNT
#define WS2812_LED_COUNT   240U
#endif
#ifndef WS2812_DATA_PIN
#define WS2812_DATA_PIN    67
#endif
#ifndef WS2812_DATA_FUNC
#define WS2812_DATA_FUNC   1  /* SPI0_MOSI */
#endif
#ifndef WS2812_SPI_PORT
#define WS2812_SPI_PORT    QOSA_SPI_PORT0
#endif
#ifndef WS2812_SPI_CLK
#define WS2812_SPI_CLK     QOSA_SPI_CLK_3_25MHZ
#endif

#define WS_BYTES_PER_LED 12U  /* 3 colors x 4 SPI bytes */
#define WS_RESET_BYTES   256U /* Leading/trailing reset segments (>50us low) */
#define WS_FRAME_SIZE    (WS_RESET_BYTES + WS2812_LED_COUNT * WS_BYTES_PER_LED + WS_RESET_BYTES)

/* Byte -> 4 SPI bytes lookup table */
static uint8_t s_lut[256][4];
/* TX frame buffer; DMA requires word alignment */
static uint8_t s_frame[WS_FRAME_SIZE] __attribute__((aligned(4)));

static qosa_mutex_t s_lock = QOSA_NULL;
static bool s_ready = false;
static bool s_port_open = false;
#ifndef WS2812_BRIGHTNESS
#define WS2812_BRIGHTNESS 80U   /* Global brightness 0~255 */
#endif

static volatile bool s_strip_on = false;
static volatile ws_effect_e s_effect = WS_EFFECT_RAINBOW;
static volatile uint8_t s_brightness = WS2812_BRIGHTNESS;

/* ---------- Effect/key parameters (config.h takes precedence) ---------- */
#ifndef WS2812_CHASE_STEP_MS
#define WS2812_CHASE_STEP_MS 20U  /* Chase: interval per LED lit */
#endif
#ifndef WS2812_BLINK_PERIOD_MS
#define WS2812_BLINK_PERIOD_MS 500U /* Blink: half period (lit/dark each last this long) */
#endif
#ifndef WS2812_KEY_PIN
#define WS2812_KEY_PIN 50
#endif
#ifndef WS2812_KEY_PIN_FUNC
#define WS2812_KEY_PIN_FUNC 0 /* GPIO37 */
#endif
#ifndef WS2812_CYCLE_ON_POWER
#define WS2812_CYCLE_ON_POWER 1 /* Auto-advance to the next effect on off->on */
#endif
#ifndef WS2812_BREATH_PERIOD_MS
#define WS2812_BREATH_PERIOD_MS 3000U /* Breathing: one full bright/dark cycle */
#endif
#ifndef WS2812_COMET_TAIL
#define WS2812_COMET_TAIL 20U /* Comet tail length (LEDs) */
#endif
#ifndef WS2812_COMET_STEP_MS
#define WS2812_COMET_STEP_MS 25U /* Comet: step interval */
#endif
#ifndef WS2812_CANDY_SEG
#define WS2812_CANDY_SEG 8U /* Christmas colors: LEDs per segment */
#endif
#ifndef WS2812_CANDY_STEP_MS
#define WS2812_CANDY_STEP_MS 60U /* Christmas colors: scroll interval per LED */
#endif

/**
 * @brief Set the lighting effect mode (switchable at runtime; on/off toggles keep the mode).
 *
 * @param effect Effect mode; invalid values are ignored.
 */
void ws2812_set_effect(ws_effect_e effect)
{
    if (effect < WS_EFFECT_MAX) {
        s_effect = effect;
        if (LOG_WS2812_ENABLE) {
            static const char *const names[] = {"rainbow", "chase", "blink", "breathing", "comet", "candycane"};

            QLOGI("[tree] ws2812: effect -> %s", names[effect]);
        }
    }
}

/**
 * @brief Query the current lighting effect mode.
 *
 * @return The current mode.
 */
ws_effect_e ws2812_get_effect(void)
{
    return s_effect;
}

void ws2812_set_brightness(uint8_t brightness)
{
    s_brightness = (brightness == 0) ? 1 : brightness;
}

uint8_t ws2812_get_brightness(void)
{
    return s_brightness;
}

/**
 * @brief Build the byte-to-4-SPI-bytes encoding lookup table (1->0xE, 0->0x8).
 */
static void ws_build_lut(void)
{
    uint32_t b;

    for (b = 0; b < 256; b++) {
        uint32_t acc = 0;
        uint32_t i;

        for (i = 0; i < 8; i++) {
            acc = (acc << 4) | (((b >> (7 - i)) & 1U) ? 0xEU : 0x8U);
        }
        s_lut[b][0] = (uint8_t)(acc >> 24);
        s_lut[b][1] = (uint8_t)(acc >> 16);
        s_lut[b][2] = (uint8_t)(acc >> 8);
        s_lut[b][3] = (uint8_t)acc;
    }
}

/**
 * @brief Configure the SPI frame format: CPOL0/CPHA0, MSB first, 1-byte width, software NSS.
 */
static void ws_apply_frame_config(void)
{
    qosa_uint32_t mode  = QOSA_SPI_CLK_CPOL0_CPHA0;
    qosa_uint32_t order = QOSA_SPI_MSB_FIRST;
    qosa_uint32_t width = QOSA_SPI_WIDTH_1_BYTES;
    qosa_uint32_t nss   = QOSA_SPI_NSS_MASTER_SOFTWARE;

    (void)qosa_spi_ioctl(WS2812_SPI_PORT, QOSA_SPI_IOCTL_SET_CLK_POLARITY_PHASE, &mode);
    (void)qosa_spi_ioctl(WS2812_SPI_PORT, QOSA_SPI_IOCTL_SET_BIT_ORDER, &order);
    (void)qosa_spi_ioctl(WS2812_SPI_PORT, QOSA_SPI_IOCTL_SET_DATA_WIDTH, &width);
    (void)qosa_spi_ioctl(WS2812_SPI_PORT, QOSA_SPI_IOCTL_SET_NSS_MODE, &nss);
}

/**
 * @brief Mux the data pin to SPI MOSI and set maximum drive strength (cleaner edges on long wires).
 *
 * @return true on success, false on mux failure.
 */
static bool ws_mux_pin(void)
{
    pinctrl_option_t opt;

    if (qosa_pin_set_func((qosa_pin_num_e)WS2812_DATA_PIN, WS2812_DATA_FUNC) != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] ws2812: pin %d func %d mux failed", WS2812_DATA_PIN, WS2812_DATA_FUNC);
        return false;
    }
    memset(&opt, 0, sizeof(opt));
    opt.func = WS2812_DATA_FUNC;
    opt.pull = QOSA_PIN_PULL_NONE;
    opt.driver = QOSA_PIN_DRIVE_LEVEL_7;
    opt.smit = 0;
    if (qosa_pinctrl_set_option((qosa_pin_num_e)WS2812_DATA_PIN, opt) != QOSA_PINCTRL_SUCCESS) {
        QLOGW("[tree] ws2812: pin drive config failed");
    }
    return true;
}

/**
 * @brief Before sending, verify the pin mux was not stolen by a platform subsystem; restore if changed.
 */
static void ws_ensure_pinmux(void)
{
    qosa_uint8_t func = 0xFF;

    if (qosa_pin_get_func((qosa_pin_num_e)WS2812_DATA_PIN, &func) == QOSA_PINCTRL_SUCCESS &&
        func != WS2812_DATA_FUNC) {
        QLOGW("[tree] ws2812: pin remuxed %d -> restore %d", (int)func, WS2812_DATA_FUNC);
        (void)qosa_pin_set_func((qosa_pin_num_e)WS2812_DATA_PIN, WS2812_DATA_FUNC);
    }
}

/**
 * @brief Close (if open) and re-initialize the SPI port.
 *
 * @return true on success, false on pin mux or port init failure.
 */
static bool ws_spi_reopen(void)
{
    if (s_port_open) {
        (void)qosa_spi_deinit(WS2812_SPI_PORT);
        s_port_open = false;
    }
    if (!ws_mux_pin()) {
        return false;
    }
    if (qosa_spi_init(WS2812_SPI_PORT, QOSA_SPI_TRANSMIT_DMA, WS2812_SPI_CLK) != QOSA_SPI_SUCCESS) {
        return false;
    }
    s_port_open = true;
    ws_apply_frame_config();
    return true;
}

/**
 * @brief Send the frame buffer; on failure reopen the port and retry once.
 *
 * @param phase Call-phase label used in error logs.
 * @return true on success (including a successful retry).
 */
static bool ws_spi_send(const char *phase)
{
    ws_ensure_pinmux();
    if (qosa_spi_write(WS2812_SPI_PORT, s_frame, WS_FRAME_SIZE) == QOSA_SPI_SUCCESS) {
        return true;
    }
    QLOGE("[tree] ws2812: spi write failed (%s), reopening", phase);
    if (!ws_spi_reopen()) {
        QLOGE("[tree] ws2812: spi reopen failed (%s)", phase);
        return false;
    }
    if (qosa_spi_write(WS2812_SPI_PORT, s_frame, WS_FRAME_SIZE) != QOSA_SPI_SUCCESS) {
        QLOGE("[tree] ws2812: spi retry failed (%s)", phase);
        return false;
    }
    QLOGI("[tree] ws2812: spi recovered (%s)", phase);
    return true;
}

/**
 * @brief Initialize the strip driver: mutex, encoding table, pin mux + drive strength, SPI port, reset frame.
 *
 * Idempotent.
 *
 * @return true when ready, false if any step fails (error logged).
 */
bool ws2812_init(void)
{
    if (s_ready) {
        return true;
    }
    if (s_lock == QOSA_NULL && qosa_mutex_create(&s_lock) != QOSA_OK) {
        QLOGE("[tree] ws2812: mutex create failed");
        return false;
    }
    ws_build_lut();
    memset(s_frame, 0, sizeof(s_frame));
    if (!ws_spi_reopen()) {
        QLOGE("[tree] ws2812: spi init failed");
        return false;
    }
    s_ready = true;
    if (!ws_spi_send("init-reset")) {
        s_ready = false;
        return false;
    }
    QLOGI("[tree] ws2812: ready pin=%d func=%d leds=%u frame=%uB",
          WS2812_DATA_PIN, WS2812_DATA_FUNC, (unsigned int)WS2812_LED_COUNT,
          (unsigned int)WS_FRAME_SIZE);
    return true;
}

/**
 * @brief Send one frame of RGB data (converted to GRB and 4-bit encoded internally, mutex-protected).
 *
 * @param rgb RGB888 array, 3 bytes per LED.
 * @param count LED count, clamped to WS2812_LED_COUNT; missing LEDs are filled black.
 * @return true on success, false when not initialized / invalid arguments / SPI failure.
 */
bool ws2812_show(const uint8_t *rgb, uint16_t count)
{
    uint32_t pos;
    uint16_t i;
    bool ok;

    if (!s_ready || rgb == QOSA_NULL) {
        return false;
    }
    if (count > WS2812_LED_COUNT) {
        count = WS2812_LED_COUNT;
    }
    qosa_mutex_lock(s_lock, QOSA_WAIT_FOREVER);

    memset(s_frame, 0, WS_RESET_BYTES);
    pos = WS_RESET_BYTES;
    for (i = 0; i < count; i++) {
        /* Input is RGB; WS2812 wire order is GRB */
        memcpy(&s_frame[pos], s_lut[rgb[i * 3 + 1]], 4); pos += 4;
        memcpy(&s_frame[pos], s_lut[rgb[i * 3 + 0]], 4); pos += 4;
        memcpy(&s_frame[pos], s_lut[rgb[i * 3 + 2]], 4); pos += 4;
    }
    /* Fill remaining LEDs black when count is short, avoiding stale colors */
    if (count < WS2812_LED_COUNT) {
        memset(&s_frame[pos], 0, WS_RESET_BYTES + WS2812_LED_COUNT * WS_BYTES_PER_LED - pos);
    }
    ok = ws_spi_send("show");
    qosa_mutex_unlock(s_lock);
    return ok;
}

/**
 * @brief Strip on/off switch (thread-safe). The off->on edge auto-advances to the next effect per WS2812_CYCLE_ON_POWER.
 *
 * @param on true = on, false = off.
 */
void ws2812_set_on(bool on)
{
#if WS2812_CYCLE_ON_POWER
    /* Off->on edge: auto-advance to the next effect (the key can still switch manually anytime) */
    if (on && !s_strip_on) {
        s_effect = (ws_effect_e)(((int)s_effect + 1) % (int)WS_EFFECT_MAX);
        if (LOG_WS2812_ENABLE) {
            static const char *const names[] = {"rainbow", "chase", "blink",
                                                "breathing", "comet", "candycane"};

            QLOGI("[tree] ws2812: power-on cycle -> %s", names[s_effect]);
        }
    }
#endif
    s_strip_on = on;
    if (LOG_WS2812_ENABLE) {
        QLOGI("[tree] ws2812: %s", on ? "on" : "off");
    }
}

/**
 * @brief Query the current strip on/off state.
 *
 * @return true when on.
 */
bool ws2812_is_on(void)
{
    return s_strip_on;
}

/* ============================================================
 * Effect task: rainbow (HSV color wheel spread across the strip) + scrolling
 * (phase increases over time so colors flow along the strip).
 * Speed/frame rate are controlled by macros in config.h.
 * ============================================================ */
#ifndef WS2812_FRAME_MS
#define WS2812_FRAME_MS   30U   /* Render frame interval */
#endif
#ifndef WS2812_HUE_STEP
#define WS2812_HUE_STEP   2U    /* Hue advance per frame (scroll speed) */
#endif
#ifndef WS2812_HUE_SPREAD
#define WS2812_HUE_SPREAD 256U  /* Hue range covered by the whole strip (256 = full rainbow) */
#endif


#define WS_TASK_STACK_SIZE 4096U

static qosa_task_t s_ws_task = QOSA_NULL;
static uint8_t s_rgb[WS2812_LED_COUNT * 3];

/* Phase accumulates in 8.8 fixed point: advances HUE_STEP_X256/256 hue per frame,
 * supporting sub-1 steps so motion stays smooth without jumps at high frame rates */
#ifndef WS2812_HUE_STEP_X256
#define WS2812_HUE_STEP_X256 128U /* 0.5 hue/frame */
#endif

/**
 * @brief HSV to RGB (h:0~255 maps the full color wheel, s/v:0~255).
 *
 * Six-sector linear interpolation, pure integer math.
 *
 * @param h Hue.
 * @param s Saturation.
 * @param v Value.
 * @param r Output red component.
 * @param g Output green component.
 * @param b Output blue component.
 */
static void ws_hsv(uint8_t h, uint8_t s, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint8_t region = h / 43;
    uint8_t rem = (h - region * 43) * 6;
    uint8_t p = 0;
    uint8_t q = (uint8_t)((v * (255 - ((s * rem) >> 8))) >> 8);
    uint8_t t = (uint8_t)((v * (255 - ((s * (255 - rem)) >> 8))) >> 8);

    switch (region) {
    case 0:  *r = v; *g = t; *b = p; break;
    case 1:  *r = q; *g = v; *b = p; break;
    case 2:  *r = p; *g = v; *b = t; break;
    case 3:  *r = p; *g = q; *b = v; break;
    case 4:  *r = t; *g = p; *b = v; break;
    default: *r = v; *g = p; *b = q; break;
    }
}

/**
 * @brief Effect task body: while on, render the rainbow each frame and advance the phase
 *        (colors scroll); while off, clear the strip once then poll the switch at low rate.
 *
 * @param argv Unused.
 */
/* ---------- Mode-switch key (interrupt) ---------- */
static qosa_gpio_num_e s_key_gpio = QOSA_GPIO_MAX;
static volatile uint32_t s_key_last_ms = 0;

/**
 * @brief Key interrupt callback: cycle the effect mode after software debounce.
 *
 * The ISR only increments the enum (lightweight); the mode is remembered in
 * s_effect -- turning the strip off/on keeps the mode, resuming the last effect.
 *
 * @param argv Unused.
 */
static void ws_key_isr(void *argv)
{
    uint32_t now = qosa_get_system_tick_cnt();

    (void)argv;
    /* Debounce: ignore triggers <300ms after the last one (tick approximated as ms; hardware debounce also enabled) */
    if (now - s_key_last_ms < 300U) {
        return;
    }
    s_key_last_ms = now;
    s_effect = (ws_effect_e)(((int)s_effect + 1) % (int)WS_EFFECT_MAX);
}

/**
 * @brief Initialize the key pin: GPIO input with pull-up + falling-edge interrupt (press connects to ground).
 *
 * @return true when configured successfully.
 */
static bool ws_key_init(void)
{
    qosa_pin_cfg_t pin_cfg;
    qosa_int_cfg_t int_cfg;

    if (qosa_get_pin_default_cfg((qosa_uint8_t)WS2812_KEY_PIN, &pin_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] ws2812: key pin %d lookup failed", WS2812_KEY_PIN);
        return false;
    }
    s_key_gpio = (qosa_gpio_num_e)pin_cfg.gpio_num;
    if (qosa_pin_set_func(WS2812_KEY_PIN, WS2812_KEY_PIN_FUNC) != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] ws2812: key pin mux failed");
        return false;
    }
    if (qosa_gpio_init(s_key_gpio, QOSA_GPIO_DIRECTION_INPUT, QOSA_GPIO_PULL_UP,
                       QOSA_GPIO_LEVEL_HIGH) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] ws2812: key gpio init failed");
        return false;
    }
    memset(&int_cfg, 0, sizeof(int_cfg));
    int_cfg.gpio_num = s_key_gpio;
    int_cfg.gpio_debounce = QOSA_GPIO_DEBOUNCE_EN;
    int_cfg.gpio_pull = QOSA_GPIO_PULL_UP;
    int_cfg.interrupt_cb = ws_key_isr;
    int_cfg.user_ctx = QOSA_NULL;
    if (qosa_interrupt_register(&int_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] ws2812: key isr register failed");
        return false;
    }
    if (qosa_interrupt_enable(s_key_gpio, QOSA_GPIO_TRIGGER_FALLING_EDGE) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] ws2812: key isr enable failed");
        return false;
    }
    QLOGI("[tree] ws2812: key ready pin=%d gpio=%d (falling edge)",
          WS2812_KEY_PIN, (int)s_key_gpio);
    return true;
}

/**
 * @brief Effect task body: render according to the current mode (rainbow/chase/blink/...).
 *
 * The key interrupt cycles and remembers the mode; turning off only blanks the
 * strip without changing the mode, so turning on resumes the last effect.
 *
 * @param argv Unused.
 */
static void ws_task_entry(void *argv)
{
    uint16_t phase = 0;      /* Rainbow phase, 8.8 fixed point */
    uint16_t chase_pos = 0;  /* Chase: position lit so far */
    bool blink_lit = false;  /* Blink: currently lit/dark */
    uint32_t blink_last = 0;
    uint16_t breath_phase = 0; /* Breathing phase, 0~65535 triangle wave */
    uint8_t breath_hue = 0;    /* Breathing current hue */
    uint16_t comet_pos = 0;    /* Comet head position */
    uint16_t candy_off = 0;    /* Christmas colors scroll offset */
    ws_effect_e last_effect = WS_EFFECT_MAX;
    bool was_on = false;

    (void)argv;

    if (!ws2812_init()) {
        QLOGE("[tree] ws2812: init failed, task exits");
        s_ws_task = QOSA_NULL;
        qosa_task_delete(QOSA_NULL);
        return;
    }
    (void)ws_key_init(); /* Key failure does not block the light effects */

    while (1) {
        if (ws2812_is_on()) {
            ws_effect_e eff = s_effect;
            uint16_t i;

            if (eff != last_effect) {
                /* Effect switched: reset that effect's animation state */
                chase_pos = 0;
                blink_lit = false;
                blink_last = 0;
                breath_phase = 0;
                comet_pos = 0;
                candy_off = 0;
                memset(s_rgb, 0, sizeof(s_rgb));
                last_effect = eff;
            }

            if (eff == WS_EFFECT_RAINBOW) {
                for (i = 0; i < WS2812_LED_COUNT; i++) {
                    uint8_t h = (uint8_t)((phase >> 8) +
                                          (uint32_t)i * WS2812_HUE_SPREAD / WS2812_LED_COUNT);

                    ws_hsv(h, 255, s_brightness,
                           &s_rgb[i * 3], &s_rgb[i * 3 + 1], &s_rgb[i * 3 + 2]);
                }
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                phase = (uint16_t)(phase + WS2812_HUE_STEP_X256);
                qosa_task_sleep_ms(WS2812_FRAME_MS);
            } else if (eff == WS_EFFECT_CHASE) {
                /* Light LEDs one by one from the start (rainbow colors); clear and restart when all lit */
                uint8_t h = (uint8_t)((uint32_t)chase_pos * 256U / WS2812_LED_COUNT);

                ws_hsv(h, 255, s_brightness,
                       &s_rgb[chase_pos * 3], &s_rgb[chase_pos * 3 + 1], &s_rgb[chase_pos * 3 + 2]);
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                chase_pos++;
                if (chase_pos >= WS2812_LED_COUNT) {
                    chase_pos = 0;
                    memset(s_rgb, 0, sizeof(s_rgb));
                }
                qosa_task_sleep_ms(WS2812_CHASE_STEP_MS);
            } else if (eff == WS_EFFECT_BREATHING) {
                /* Triangle-wave brightness: 0->peak->0 per cycle; change hue at each cycle end */
                uint16_t tri = (breath_phase < 32768U) ? (breath_phase >> 7)
                                                       : ((65535U - breath_phase) >> 7);
                uint8_t v = (uint8_t)(((uint32_t)tri * s_brightness) / 511U);

                for (i = 0; i < WS2812_LED_COUNT; i++) {
                    ws_hsv(breath_hue, 255, v,
                           &s_rgb[i * 3], &s_rgb[i * 3 + 1], &s_rgb[i * 3 + 2]);
                }
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                {
                    uint32_t step = (uint32_t)65536U * WS2812_FRAME_MS / WS2812_BREATH_PERIOD_MS;

                    if (step == 0) {
                        step = 1;
                    }
                    if ((uint32_t)breath_phase + step >= 65536U) {
                        breath_hue = (uint8_t)(breath_hue + 40U); /* Change hue */
                    }
                    breath_phase = (uint16_t)(breath_phase + step);
                }
                qosa_task_sleep_ms(WS2812_FRAME_MS);
            } else if (eff == WS_EFFECT_COMET) {
                /* Bright head + exponentially fading tail (halved per LED), everything else black */
                uint16_t k;

                memset(s_rgb, 0, sizeof(s_rgb));
                for (k = 0; k < WS2812_COMET_TAIL && k <= comet_pos; k++) {
                    uint16_t idx = comet_pos - k;
                    uint8_t v = (uint8_t)(s_brightness >> (k / 3)); /* Halve every 3 LEDs */

                    if (v == 0) {
                        break;
                    }
                    ws_hsv((uint8_t)((uint32_t)comet_pos * 256U / WS2812_LED_COUNT), 255, v,
                           &s_rgb[idx * 3], &s_rgb[idx * 3 + 1], &s_rgb[idx * 3 + 2]);
                }
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                comet_pos++;
                if (comet_pos >= WS2812_LED_COUNT) {
                    comet_pos = 0;
                }
                qosa_task_sleep_ms(WS2812_COMET_STEP_MS);
            } else if (eff == WS_EFFECT_CANDYCANE) {
                /* Red/green/white three-segment cycle, scrolling with the offset */
                static const uint8_t candy[3][3] = {{255, 0, 0}, {0, 255, 0}, {255, 255, 255}};

                for (i = 0; i < WS2812_LED_COUNT; i++) {
                    uint8_t seg = (uint8_t)(((i + candy_off) / WS2812_CANDY_SEG) % 3U);
                    uint32_t c;

                    for (c = 0; c < 3; c++) {
                        s_rgb[i * 3 + c] = (uint8_t)(((uint32_t)candy[seg][c] * s_brightness) / 255U);
                    }
                }
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                candy_off++;
                qosa_task_sleep_ms(WS2812_CANDY_STEP_MS);
            } else { /* BLINK: whole strip alternates lit/dark in one color */
                uint32_t now = qosa_get_system_tick_cnt();

                if (now - blink_last >= WS2812_BLINK_PERIOD_MS) {
                    blink_last = now;
                    blink_lit = !blink_lit;
                    if (blink_lit) {
                        for (i = 0; i < WS2812_LED_COUNT; i++) {
                            ws_hsv((uint8_t)(phase >> 8), 255, s_brightness,
                                   &s_rgb[i * 3], &s_rgb[i * 3 + 1], &s_rgb[i * 3 + 2]);
                        }
                        phase = (uint16_t)(phase + 32U * 256U); /* Change hue on each lit phase */
                    } else {
                        memset(s_rgb, 0, sizeof(s_rgb));
                    }
                    (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                }
                qosa_task_sleep_ms(20);
            }
            was_on = true;
        } else {
            if (was_on) {
                memset(s_rgb, 0, sizeof(s_rgb));
                (void)ws2812_show(s_rgb, WS2812_LED_COUNT);
                was_on = false;
                last_effect = WS_EFFECT_MAX; /* Reset animation state when turned on again; the mode is kept */
            }
            qosa_task_sleep_ms(100);
        }
    }
}

/**
 * @brief Create the strip effect task and key interrupt (created only once).
 *
 * On creation failure an error is logged and the state stays retryable.
 */
void ws2812_app_start(void)
{
    int ret;

    if (s_ws_task != QOSA_NULL) {
        return;
    }
    ret = qosa_task_create(&s_ws_task, WS_TASK_STACK_SIZE, QOSA_PRIORITY_NORMAL,
                           "ws2812", ws_task_entry, QOSA_NULL);
    if (ret != QOSA_OK) {
        QLOGE("[tree] ws2812: task create failed: %d", ret);
        s_ws_task = QOSA_NULL;
    }
}