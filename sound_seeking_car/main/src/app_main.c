#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_gpio.h"
#include "qosa_dev_eigen.h"

#include "unirtos_app_init_registry.h"
#include "qosa_sdk_version.h"

#include "car_config.h"
#include "car/car_control.h"
#include "common/app_log.h"

/**
 * @file app_main.c
 * @brief 应用总入口：设置 GPIO 电压后启动循声控制。
 *
 * car_control_start() 会依次初始化：
 *   1. UART0：声源定位模块，接收声源角度帧；
 *   2. UART1：Arduino UNO 主板，下发单字节运动指令；
 *   3. 控制任务：唯一的运动状态机，自动循声与声源打断都在其中处理。
 */
/**
 * @brief 应用入口：设置 GPIO 电压后启动循声控制。
 *
 * 由 UniRTOS 初始化框架在启动阶段回调，重复调用不保证幂等，仅应由框架调用一次。
 *
 * @return void
 */
void unir_sound_car_init(void)
{
    APP_LOGI("[app] enter sound seeking car demo, sdk=%s", qosa_sdk_get_version());

    if (qosa_gpio_set_voltage(VOL_3_30V) != (qosa_gpio_error_e)QOSA_OK)
    {
        APP_LOGE("[app] failed to set GPIO voltage");
    }

    qosa_task_t car_control_task;
    if (qosa_task_create(&car_control_task, 8192, QOSA_PRIORITY_NORMAL, "car_control", car_control_start, NULL) != QOSA_OK)
    {
        APP_LOGE("[app] car control task start failed");
    }
}

UNIRTOS_APP_EXPORT(700, "unir_sound_car_demo", unir_sound_car_init);