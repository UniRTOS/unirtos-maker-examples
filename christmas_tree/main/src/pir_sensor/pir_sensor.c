/*
 * HC-SR501 PIR motion sensor module: OUT high = person present, low = nobody.
 * Periodically samples the level and updates the global g_pir_person_present
 * for other modules (e.g. lighting logic) to query.
 * Pin / mux function / sampling period are configured in config.h.
 */
#include "pir_sensor.h"

#include "config.h"
#include "event_manager.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_gpio.h"
#include "qosa_pinctrl.h"
#include "qosa_log.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

/* ---------- Tunable parameters ---------- */
#define PIR_TASK_STACK_SIZE 2048U

/* Fallback sampling period: PIR_PERIOD_MS in config.h takes precedence */
#ifndef PIR_PERIOD_MS
#define PIR_PERIOD_MS 200U
#endif

volatile bool g_pir_person_present = false;

static qosa_task_t s_pir_task = QOSA_NULL;
static qosa_gpio_num_e s_pir_gpio = QOSA_GPIO_MAX;
static bool s_pin_ready = false;

/**
 * @brief Initialize the PIR pin: look up the default config, mux to GPIO, input without pulls.
 *
 * Idempotent; HC-SR501 OUT is push-pull, so no pull resistor is needed.
 *
 * @return true when the pin is ready, false if any step fails (error logged).
 */
bool pir_sensor_init(void)
{
    qosa_pin_cfg_t pin_cfg;

    if (s_pin_ready) {
        return true;
    }
    if (qosa_get_pin_default_cfg((qosa_uint8_t)PIR_OUT_PIN, &pin_cfg) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] pir: pin %d lookup failed", (int)PIR_OUT_PIN);
        return false;
    }
    s_pir_gpio = (qosa_gpio_num_e)pin_cfg.gpio_num;
    if (qosa_pin_set_func(PIR_OUT_PIN, PIR_OUT_PIN_FUNC) != QOSA_PINCTRL_SUCCESS) {
        QLOGE("[tree] pir: pin %d func %d set failed", (int)PIR_OUT_PIN, (int)PIR_OUT_PIN_FUNC);
        return false;
    }
    /* HC-SR501 OUT is push-pull; the input needs no pull-up/down */
    if (qosa_gpio_init(s_pir_gpio, QOSA_GPIO_DIRECTION_INPUT, QOSA_GPIO_PULL_NONE,
                       QOSA_GPIO_LEVEL_LOW) != QOSA_GPIO_SUCCESS) {
        QLOGE("[tree] pir: gpio %d init failed", (int)s_pir_gpio);
        return false;
    }
    s_pin_ready = true;
    QLOGI("[tree] pir: ready pin=%d gpio=%d", (int)PIR_OUT_PIN, (int)s_pir_gpio);
    return true;
}

/**
 * @brief Sampling task body: read the OUT level every PIR_PERIOD_MS and update the global state.
 *
 * Logs once per state flip (high = person, low = nobody) to avoid log flooding.
 *
 * @param argv Unused.
 */
static void pir_task_entry(void *argv)
{
    (void)argv;

    if (!pir_sensor_init()) {
        QLOGE("[tree] pir: init failed, task exits");
        s_pir_task = QOSA_NULL;
        qosa_task_delete(QOSA_NULL);
        return;
    }

    while (1) {
        qosa_gpio_level_e level = QOSA_GPIO_LEVEL_LOW;

        if (qosa_gpio_get_level(s_pir_gpio, &level) == QOSA_GPIO_SUCCESS) {
            bool present = (level == QOSA_GPIO_LEVEL_HIGH);

            if (present != g_pir_person_present) {
                event_pir_state_t evt;

                g_pir_person_present = present;
                evt.present = present;
                event_publish(EVT_PIR_CHANGED, &evt);
                if (LOG_PIR_ENABLE) QLOGI("[tree] pir: %s", present ? "person detected" : "person left");
            }
        } else {
            if (LOG_PIR_ENABLE) QLOGW("[tree] pir: level read failed");
        }
        qosa_task_sleep_ms(PIR_PERIOD_MS);
    }
}

/**
 * @brief Create the PIR sampling task (period PIR_PERIOD_MS, created only once).
 *
 * On creation failure an error is logged and the state stays retryable.
 */
void pir_sensor_app_start(void)
{
    int ret;

    if (s_pir_task != QOSA_NULL) {
        return;
    }
    ret = qosa_task_create(&s_pir_task, PIR_TASK_STACK_SIZE, QOSA_PRIORITY_NORMAL,
                           "pir", pir_task_entry, QOSA_NULL);
    if (ret != QOSA_OK) {
        QLOGE("[tree] pir: task create failed: %d", ret);
        s_pir_task = QOSA_NULL;
    }
}
