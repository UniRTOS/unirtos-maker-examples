#ifndef APP_LOGIC_H
#define APP_LOGIC_H

/**
 * @brief Initialize the application logic: subscribe to light/PIR events to drive the strip.
 *
 * Rule: light voltage > STRIP_LIGHT_ON_MV or a person detected -> strip on; otherwise off.
 * Called by the boot task before event_manager consumers and the sensor tasks start.
 */
void app_logic_init(void);

#endif /* APP_LOGIC_H */
