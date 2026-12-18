/*
 * Event manager implementation: static subscription table + synchronous dispatch.
 * Modeled on the QuecPython solution-wearable EventMesh (subscribe/publish).
 * Subscriptions only happen during boot (the boot task starts modules serially);
 * the table is read-only at runtime, so no locking is needed. Add a mutex if
 * runtime dynamic subscription is ever supported.
 */
#include "event_manager.h"

#include "qosa_def.h"
#include "qosa_log.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

#define EVENT_MAX_SUBSCRIBERS 4U

static event_cb_t s_subscribers[EVT_MAX][EVENT_MAX_SUBSCRIBERS];

/**
 * @brief Initialize the event manager: clear the subscription table. May be called repeatedly.
 *
 * @return true when ready.
 */
bool event_manager_init(void)
{
    uint32_t i;
    uint32_t j;

    for (i = 0; i < EVT_MAX; i++) {
        for (j = 0; j < EVENT_MAX_SUBSCRIBERS; j++) {
            s_subscribers[i][j] = QOSA_NULL;
        }
    }
    QLOGI("[tree] event: manager ready");
    return true;
}

/**
 * @brief Subscribe to an event (at most EVENT_MAX_SUBSCRIBERS per event, duplicates ignored).
 *
 * @param id Event ID.
 * @param cb Callback, must not be NULL.
 * @return true on success (or already subscribed), false on invalid arguments or a full table.
 */
bool event_subscribe(event_id_e id, event_cb_t cb)
{
    uint32_t j;

    if (id >= EVT_MAX || cb == QOSA_NULL) {
        return false;
    }
    for (j = 0; j < EVENT_MAX_SUBSCRIBERS; j++) {
        if (s_subscribers[id][j] == cb) {
            return true; /* Already subscribed */
        }
    }
    for (j = 0; j < EVENT_MAX_SUBSCRIBERS; j++) {
        if (s_subscribers[id][j] == QOSA_NULL) {
            s_subscribers[id][j] = cb;
            return true;
        }
    }
    QLOGE("[tree] event: subscribe table full (id=%d)", (int)id);
    return false;
}

/**
 * @brief Publish an event synchronously: invoke all subscribed callbacks in the publisher's task context.
 *
 * Returns silently when there are no subscribers.
 *
 * @param id Event ID.
 * @param data Event payload, may be NULL.
 */
void event_publish(event_id_e id, const void *data)
{
    uint32_t j;

    if (id >= EVT_MAX) {
        return;
    }
    for (j = 0; j < EVENT_MAX_SUBSCRIBERS; j++) {
        if (s_subscribers[id][j] != QOSA_NULL) {
            s_subscribers[id][j](id, data);
        }
    }
}
