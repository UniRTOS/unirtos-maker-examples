#ifndef LIGHT_SENSOR_H
#define LIGHT_SENSOR_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Read the light sensor voltage once (ADC0, mV).
 *
 * @param volt_mv Output voltage.
 * @return true on success, false on ADC read failure.
 */
bool light_sensor_read(int *volt_mv);

/**
 * @brief Create the light sampling task (period from LIGHT_PERIOD_MS in config.h, default 200ms, created only once).
 */
void light_sensor_app_start(void);

#endif /* LIGHT_SENSOR_H */
