/*
 * Application logic: subscribes to light/PIR events via event_manager,
 * fully decoupled from the sensor modules -- sensors only publish events,
 * this module decides whether the LED strip is on.
 *
 * Rule: light voltage > STRIP_LIGHT_ON_MV (bright environment) or a person
 *       detected -> strip on; neither condition met -> strip off.
 * Callbacks run in the sensor task context and only set state + call
 * ws2812_set_on (lightweight).
 */
#include "app_logic.h"

#include "config.h"
#include "event_manager.h"
#include "ws2812.h"
#include "qosa_def.h"
#include "qosa_log.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

#ifndef STRIP_LIGHT_ON_MV
#define STRIP_LIGHT_ON_MV 1700 /* Light voltage threshold: above this counts as a bright environment */
#endif
#ifndef STRIP_DIM_MV
#define STRIP_DIM_MV 1500 /* Lower voltage bound of the brightness mapping */
#endif
#ifndef STRIP_FULL_MV
#define STRIP_FULL_MV 2000 /* Upper voltage bound of the brightness mapping */
#endif
#ifndef STRIP_DIM_BRIGHTNESS
#define STRIP_DIM_BRIGHTNESS 80 /* Brightness at the lower voltage bound */
#endif
#ifndef STRIP_FULL_BRIGHTNESS
#define STRIP_FULL_BRIGHTNESS 255 /* Brightness at the upper voltage bound (WS2812 max is 255) */
#endif

static bool s_bright = false;   /* Latest light verdict: bright */
static bool s_person = false;   /* Latest PIR state */
static bool s_have_light = false; /* Whether any light event has been received */

/**
 * @brief Refresh the strip on/off state from the latest light/PIR state (act only on change).
 */
static void app_logic_refresh(void)
{
    bool want = (s_have_light && s_bright) || s_person;

    if (want != ws2812_is_on()) {
        ws2812_set_on(want);
        QLOGI("[tree] logic: strip %s (bright=%d person=%d)",
              want ? "on" : "off", (int)s_bright, (int)s_person);
    }
}

/**
 * @brief Light event callback: update the bright/dark verdict and refresh the strip.
 *
 * @param id Event ID.
 * @param data Pointer to event_light_level_t.
 */
static void on_light(event_id_e id, const void *data)
{
    const event_light_level_t *evt = (const event_light_level_t *)data;

    (void)id;
    if (evt != QOSA_NULL) {
        int mv = evt->volt_mv;
        uint8_t brightness;

        s_have_light = true;
        s_bright = (mv > STRIP_LIGHT_ON_MV);
        /* Map voltage [DIM_MV, FULL_MV] linearly to brightness [DIM, FULL], clamped at both ends */
        if (mv <= STRIP_DIM_MV) {
            brightness = STRIP_DIM_BRIGHTNESS;
        } else if (mv >= STRIP_FULL_MV) {
            brightness = STRIP_FULL_BRIGHTNESS;
        } else {
            brightness = (uint8_t)(STRIP_DIM_BRIGHTNESS +
                (mv - STRIP_DIM_MV) * (STRIP_FULL_BRIGHTNESS - STRIP_DIM_BRIGHTNESS) /
                (STRIP_FULL_MV - STRIP_DIM_MV));
        }
        if (brightness != ws2812_get_brightness()) {
            ws2812_set_brightness(brightness);
            if (LOG_WS2812_ENABLE) {
                QLOGI("[tree] logic: brightness %u (mv=%d)", (unsigned int)brightness, mv);
            }
        }
        app_logic_refresh();
    }
}

/**
 * @brief PIR event callback: update the person state and refresh the strip.
 *
 * @param id Event ID.
 * @param data Pointer to event_pir_state_t.
 */
static void on_pir(event_id_e id, const void *data)
{
    const event_pir_state_t *evt = (const event_pir_state_t *)data;

    (void)id;
    if (evt != QOSA_NULL) {
        s_person = evt->present;
        app_logic_refresh();
    }
}

/**
 * @brief Initialize the app logic: subscribe to light/PIR events (callbacks drive the strip).
 *
 * Called by the boot task before the sensor tasks start.
 */
void app_logic_init(void)
{
    (void)event_subscribe(EVT_LIGHT_LEVEL, on_light);
    (void)event_subscribe(EVT_PIR_CHANGED, on_pir);
    QLOGI("[tree] logic: subscribed light/pir (threshold=%d mV)", STRIP_LIGHT_ON_MV);
}
