#ifndef WS2812_H
#define WS2812_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Initialize the WS2812 strip driver (SPI 4-bit encoding, pin mux + drive strength + port).
 *
 * @return true when ready, false on init failure (error logged).
 */
bool ws2812_init(void);

/**
 * @brief Send one frame of RGB data to the strip (converted to GRB and 4-bit encoded internally).
 *
 * @param rgb RGB888 array, 3 bytes per LED, at least count*3 bytes.
 * @param count LED count, clamped to WS2812_LED_COUNT.
 * @return true on success, false when not initialized / invalid arguments / SPI failure.
 */
bool ws2812_show(const uint8_t *rgb, uint16_t count);

/**
 * @brief Strip effect on/off switch: true = start the colorful animation, false = turn the strip off.
 *
 * Thread-safe, callable from any task; the effect task starts/stops rendering accordingly.
 *
 * @param on true = on, false = off.
 */
void ws2812_set_on(bool on);

/**
 * @brief Query the current strip on/off state.
 *
 * @return true when on.
 */
bool ws2812_is_on(void);

/* Lighting effect modes */
typedef enum {
    WS_EFFECT_RAINBOW = 0, /* Flowing rainbow */
    WS_EFFECT_CHASE,       /* Chase: light LEDs one by one from the start */
    WS_EFFECT_BLINK,       /* Whole-strip blink */
    WS_EFFECT_BREATHING,   /* Breathing: whole-strip brightness ramp, hue changes each cycle */
    WS_EFFECT_COMET,       /* Comet: bright head + fading tail moving along the strip */
    WS_EFFECT_CANDYCANE,   /* Christmas red/green/white segments scrolling */
    WS_EFFECT_MAX
} ws_effect_e;

/**
 * @brief Set the lighting effect mode (switchable at runtime; the mode survives on/off toggles).
 *
 * @param effect Effect mode.
 */
void ws2812_set_effect(ws_effect_e effect);

/**
 * @brief Query the current lighting effect mode.
 *
 * @return The current mode.
 */
ws_effect_e ws2812_get_effect(void);

/**
 * @brief Set the global strip brightness (adjustable at runtime, takes effect on the next frame).
 *
 * @param brightness Brightness 0~255; 0 is treated as the minimum visible level 1.
 */
void ws2812_set_brightness(uint8_t brightness);

/**
 * @brief Query the current global strip brightness.
 *
 * @return Brightness 0~255.
 */
uint8_t ws2812_get_brightness(void);

/**
 * @brief Create the strip effect task and the mode-switch key interrupt (created only once).
 */
void ws2812_app_start(void);

#endif /* WS2812_H */
