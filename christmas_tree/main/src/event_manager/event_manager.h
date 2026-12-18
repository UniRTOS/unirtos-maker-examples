#ifndef EVENT_MANAGER_H
#define EVENT_MANAGER_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Event manager (modeled on the QuecPython solution-wearable EventMesh):
 * modules are decoupled via "event ID + data"; producers publish, consumers subscribe.
 * publish dispatches synchronously: callbacks run in the publisher's task context
 * and must only do lightweight work (post to a queue / set a flag / call a switch API);
 * they must not block or perform slow IO.
 */

/* Event IDs */
typedef enum {
    EVT_SENSOR_SAMPLE = 0, /* Temperature/humidity sample, data = event_sensor_sample_t* */
    EVT_LIGHT_LEVEL,       /* Light sensor voltage, data = event_light_level_t* */
    EVT_PIR_CHANGED,       /* PIR state change, data = event_pir_state_t* */
    EVT_MAX
} event_id_e;

/* Event payloads */
typedef struct {
    int32_t  temperature_tenths; /* 0.1 degrees C */
    uint32_t humidity_tenths;    /* 0.1 %RH */
    bool     valid;              /* false = sampling failed */
} event_sensor_sample_t;

typedef struct {
    int volt_mv; /* Light sensor ADC voltage */
} event_light_level_t;

typedef struct {
    bool present; /* true = person detected */
} event_pir_state_t;

/**
 * @brief Event callback prototype.
 *
 * @param id Event ID.
 * @param data Event payload pointer (type depends on the event); valid only during the callback.
 */
typedef void (*event_cb_t)(event_id_e id, const void *data);

/**
 * @brief Initialize the event manager (clears the subscription table). May be called repeatedly.
 *
 * @return true when ready.
 */
bool event_manager_init(void);

/**
 * @brief Subscribe to an event (at most EVENT_MAX_SUBSCRIBERS subscribers per event).
 *
 * @param id Event ID.
 * @param cb Callback, must not be NULL; subscribing the same callback twice is ignored.
 * @return true on success, false on invalid arguments or a full subscription table.
 */
bool event_subscribe(event_id_e id, event_cb_t cb);

/**
 * @brief Publish an event synchronously: invoke all subscribed callbacks in order.
 *
 * Returns silently when there are no subscribers.
 *
 * @param id Event ID.
 * @param data Event payload, may be NULL (parameterless events).
 */
void event_publish(event_id_e id, const void *data);

#endif /* EVENT_MANAGER_H */
