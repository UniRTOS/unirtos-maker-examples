//QOSA core definition header
#include "qosa_def.h"
//Include QOSA system API header
#include "qosa_sys.h"
//Include QOSA log system header file
#include "qosa_log.h"

//Define log information
#define QOS_LOG_TAG   LOG_TAG_DEMO

#include "lcd.h"
#include "aht20.h"
#include "light_sensor.h"
#include "pir_sensor.h"
#include "ws2812.h"
#include "event_manager.h"
#include "app_logic.h"
#include "qosa_dev_eigen.h"
#include "unirtos_app_init_registry.h"

/* Boot task stack: only sets voltage domain/queues and spawns subtasks; 1KB is enough */
#define CHRISTMAS_TREE_BOOT_TASK_STACK_SIZE 1024

static qosa_task_t g_boot_task = QOSA_NULL;

/**
 * @brief Boot task: switch voltage domain, create message queues, spawn the
 *        sampling/display tasks, then delete itself.
 *
 * Hardware operations are kept out of the system ordered-init callback
 * to avoid blocking the boot flow.
 *
 * @param argv Unused.
 */
static void christmas_tree_boot_task(void *argv)
{
    (void)argv;

    QLOGI("[tree] main: boot task start");

    /* AHT20 and LCD both use 3.3V logic; switch the GPIO power domain */
    if (qosa_gpio_set_voltage(VOL_3_30V) != QOSA_GPIO_SUCCESS) {
        QLOGW("[tree] main: set GPIO voltage 3.3V failed");
    }

    if (event_manager_init()) {
        app_logic_init(); /* Subscribe the app logic first, then start the tasks */
        lcd_app_start();
        aht20_app_start();
        light_sensor_app_start();
        pir_sensor_app_start();
        ws2812_app_start(); /* Strip on/off is driven by app_logic from light/PIR events */
        QLOGI("[tree] main: tasks started");
    } else {
        QLOGE("[tree] main: event manager init failed, abort");
    }

    g_boot_task = QOSA_NULL;
}

/**
 * @brief Application init entry: only creates the boot task and returns immediately.
 *
 * UNIRTOS_APP_EXPORT is a system ordered-init callback and should not do
 * hardware init directly; the actual init runs asynchronously in the boot task.
 */
void unir_christmas_tree_init(void)
{
    if (g_boot_task == QOSA_NULL) {
        int ret = qosa_task_create(&g_boot_task, CHRISTMAS_TREE_BOOT_TASK_STACK_SIZE,
                                   QOSA_PRIORITY_NORMAL, "tree_boot",
                                   christmas_tree_boot_task, QOSA_NULL);
        if (ret != QOSA_OK) {
            QLOGE("[tree] main: boot task create failed: %d", ret);
            g_boot_task = QOSA_NULL;
        }
    }
}
UNIRTOS_APP_EXPORT(700, "unir_christmas_tree_demo", unir_christmas_tree_init);
