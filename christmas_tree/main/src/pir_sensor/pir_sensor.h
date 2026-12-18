#ifndef PIR_SENSOR_H
#define PIR_SENSOR_H

#include <stdbool.h>

/* Current PIR state (true = person detected). Updated periodically by the
 * sampling task; other modules read only. Single-byte bool reads/writes are
 * atomic on this platform, so no locking is needed. */
extern volatile bool g_pir_person_present;

/**
 * @brief Initialize the PIR pin (muxed as GPIO input) and start sampling.
 *
 * @return true when the pin was configured successfully, false on failure.
 */
bool pir_sensor_init(void);

/**
 * @brief Create the PIR sampling task (period from PIR_PERIOD_MS in config.h, created only once).
 */
void pir_sensor_app_start(void);

#endif /* PIR_SENSOR_H */
