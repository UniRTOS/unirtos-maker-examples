/*
 * Light sensor sampling (ADC0): periodically read and log the voltage
 * (period configured by LIGHT_PERIOD_MS in config.h).
 * Future extensions (e.g. auto backlight / lighting control) can build on
 * light_sensor_read or extend this task.
 */
#include "light_sensor.h"

#include "config.h"
#include "event_manager.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_adc.h"
#include "qosa_log.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

/* ---------- Tunable parameters ---------- */
#define LIGHT_TASK_STACK_SIZE 2048U

/* Fallback sampling period: LIGHT_PERIOD_MS in config.h takes precedence */
#ifndef LIGHT_PERIOD_MS
#define LIGHT_PERIOD_MS 200U
#endif

static qosa_task_t s_light_task = QOSA_NULL;
static bool s_adc_ready = false;

/**
 * @brief Initialize the ADC0 range (runs only once).
 *
 * @return true when the range was set successfully.
 */
static bool light_adc_init(void)
{
    qosa_adc_aux_scale_e scale = LIGHT_ADC_SCALE;

    if (s_adc_ready) {
        return true;
    }
    if (qosa_adc_ioctl(LIGHT_ADC_CHANNEL, QOSA_ADC_IOCTL_SET_SCALE, &scale) != QOSA_ADC_SUCCESS) {
        QLOGE("[tree] light: ADC scale set failed");
        return false;
    }
    s_adc_ready = true;
    QLOGI("[tree] light: ADC%d ready (scale=%d)", (int)LIGHT_ADC_CHANNEL, (int)scale);
    return true;
}

/**
 * @brief Read the light sensor voltage once (ADC0, mV); initializes the range on first call.
 *
 * @param volt_mv Output voltage, must not be NULL.
 * @return true on success; false on NULL argument, range setup failure, or ADC read failure.
 */
bool light_sensor_read(int *volt_mv)
{
    if (volt_mv == QOSA_NULL || !light_adc_init()) {
        return false;
    }
    if (qosa_adc_get_volt(LIGHT_ADC_CHANNEL, volt_mv) != QOSA_ADC_SUCCESS) {
        if (LOG_LIGHT_ENABLE) QLOGW("[tree] light: ADC read failed");
        return false;
    }
    return true;
}

/**
 * @brief Sampling task body: read and log the ADC0 voltage every LIGHT_PERIOD_MS.
 *
 * @param argv Unused.
 */
static void light_task_entry(void *argv)
{
    int volt;

    (void)argv;

    while (1) {
        if (light_sensor_read(&volt)) {
            event_light_level_t evt;

            evt.volt_mv = volt;
            event_publish(EVT_LIGHT_LEVEL, &evt);
            if (LOG_LIGHT_ENABLE) QLOGI("[tree] light: %d mV", volt);
        }
        qosa_task_sleep_ms(LIGHT_PERIOD_MS);
    }
}

/**
 * @brief Create the light sampling task (period LIGHT_PERIOD_MS, created only once).
 *
 * On creation failure an error is logged and the state stays retryable.
 */
void light_sensor_app_start(void)
{
    int ret;

    if (s_light_task != QOSA_NULL) {
        return;
    }
    ret = qosa_task_create(&s_light_task, LIGHT_TASK_STACK_SIZE, QOSA_PRIORITY_NORMAL,
                           "light", light_task_entry, QOSA_NULL);
    if (ret != QOSA_OK) {
        QLOGE("[tree] light: task create failed: %d", ret);
        s_light_task = QOSA_NULL;
    }
}
