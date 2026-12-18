/*
 * AHT20 temperature/humidity sensor driver (software bit-bang I2C).
 * Pin macros are defined in config.h (physical PIN number + mux function);
 * fallback defaults are provided here.
 */
#ifndef __AHT20_H__
#define __AHT20_H__

#include <stdint.h>
#include <stdbool.h>

#include "config.h"

/* Software I2C pins (module physical PIN numbers) and mux function numbers */
#ifndef AHT20_BB_SCL_PIN
#define AHT20_BB_SCL_PIN              57
#endif
#ifndef AHT20_BB_SDA_PIN
#define AHT20_BB_SDA_PIN              58
#endif
#ifndef AHT20_BB_SCL_PIN_FUNC
#define AHT20_BB_SCL_PIN_FUNC         4
#endif
#ifndef AHT20_BB_SDA_PIN_FUNC
#define AHT20_BB_SDA_PIN_FUNC         4
#endif

/* Busy-loop count per half SCL period (GPIO API overhead already limits the rate to tens of kHz) */
#ifndef AHT20_BB_HALF_DELAY_LOOPS
#define AHT20_BB_HALF_DELAY_LOOPS     50U
#endif

/* Max polls waiting for SCL to go high after release (clock stretching) */
#ifndef AHT20_BB_SCL_TIMEOUT_LOOPS
#define AHT20_BB_SCL_TIMEOUT_LOOPS    1000U
#endif

typedef struct {
    int32_t  temperature_tenths;  /* 0.1 degrees C, range -400 ~ 850 */
    uint32_t humidity_tenths;     /* 0.1 %RH, range 0 ~ 1000         */
    uint8_t  raw[6];              /* Raw frame: status + humidity/temperature */
} aht20_sample_t;

/**
 * @brief Initialize the software I2C bus and perform sensor soft reset + calibration.
 *
 * @return true when the sensor is ready, false on bus or sensor init failure.
 */
bool aht20_init(void);

/**
 * @brief Perform one full measurement (auto-initializes if needed; re-resets on the next call after a failure).
 *
 * @param out Output sample (0.1 degrees C / 0.1 %RH plus raw frame), must not be NULL.
 * @return true when the measurement succeeded and values are in range, false on failure.
 */
bool aht20_read(aht20_sample_t *out);

/**
 * @brief Create the periodic sampling task (reads every 3 seconds and publishes a sensor sample event, created only once).
 */
void aht20_app_start(void);

#endif /* __AHT20_H__ */
