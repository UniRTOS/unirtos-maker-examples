/**
 * @file drone_cloud_config.h
 * @brief 阿里云 IoT MQTT 连接与 Topic 配置。
 *
 * @details
 * 包含服务器地址、三元组、上下行 Topic、保活与重连参数。三元组可以通过
 * 本地不纳入版本管理的 cloud_credentials.local.h 覆盖，便于不同设备使用
 * 各自的密钥。
 *
 * Topic 命名遵循阿里云物模型的自定义 Topic 规则：
 * /productKey/deviceName/user/get 为下行，user/update 为上行。
 */

#ifndef DRONE_CLOUD_CONFIG_H
#define DRONE_CLOUD_CONFIG_H

#include "qosa_def.h"

#if defined(__has_include)
#if __has_include("cloud_credentials.local.h")
#include "cloud_credentials.local.h"
#endif
#endif

#ifndef CAR_CLOUD_SERVER_ADDR
#define CAR_CLOUD_SERVER_ADDR          ""
#endif
#define CAR_CLOUD_SERVER_PORT          (1883)
#ifndef CAR_CLOUD_PRODUCT_KEY
#define CAR_CLOUD_PRODUCT_KEY          ""
#endif
#ifndef CAR_CLOUD_DEVICE_NAME
#define CAR_CLOUD_DEVICE_NAME          "drone_dev"
#endif
#ifndef CAR_CLOUD_DEVICE_SECRET
#define CAR_CLOUD_DEVICE_SECRET        ""
#endif
#define CAR_CLOUD_CLIENT_ID_RAW        CAR_CLOUD_PRODUCT_KEY "." CAR_CLOUD_DEVICE_NAME
#define CAR_CLOUD_TOPIC_DOWNLINK       "/" CAR_CLOUD_PRODUCT_KEY "/" CAR_CLOUD_DEVICE_NAME "/user/get"
#define CAR_CLOUD_TOPIC_UPLINK         "/" CAR_CLOUD_PRODUCT_KEY "/" CAR_CLOUD_DEVICE_NAME "/user/update"
#define CAR_CLOUD_TASK_STACK_SIZE      (8192)
#define CAR_CLOUD_TASK_PRIO            QOSA_PRIORITY_NORMAL
#define CAR_CLOUD_MSGQ_DEPTH           (32)
#define CAR_CLOUD_SIM_ID               (0)
#define CAR_CLOUD_PDP_CID              (1)
#define CAR_CLOUD_KEEP_ALIVE_S         (60)
#define CAR_CLOUD_DELIVERY_TIME_S      (5)
#define CAR_CLOUD_DELIVERY_CNT         (3)
#define CAR_CLOUD_BOOT_DELAY_S         (3)
#define CAR_CLOUD_RETRY_DELAY_S        (30)
#define CAR_CLOUD_EVENT_WAIT_MS        (2000)
#define CAR_CLOUD_CONNECT_TIMEOUT_MS   (60000)
#define CAR_CLOUD_TOPIC_MAX            (128)
#define CAR_CLOUD_PUBLISH_MAX          (512)
#define CAR_CLOUD_RX_PAYLOAD_MAX       (1024)
#define CAR_CLOUD_ONLINE_JSON_MAX      (192)

#endif