/**
 * @file drone_cloud.c
 * @brief 阿里云 IoT MQTT 通道实现。
 *
 * @details
 * 结构分为三层：
 *   - 连接管理：cloud_open / cloud_connect / cloud_subscribe 组成一个由事件
 *     驱动的连接状态机，OPEN、CONNECT、SUBACK 依次成功后通道才算就绪；
 *   - 事件转投：MQTT 回调只把事件放进队列，业务处理全部在云通道任务中完成，
 *     避免在协议栈上下文中做耗时操作；
 *   - 发送通道：业务层调用 car_cloud_publish() 把消息异步入队，由云通道任务
 *     真正发出，链路断开时直接丢弃而不是堆积内存。
 *
 * 未使能 CONFIG_QCM_MQTT_FUNC 时，文件末尾会编译出四个桩函数，保证上层调用
 * 始终可链接，只是返回失败。
 */

#include <string.h>

#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_log.h"
#include "drone_log.h"

#include "drone_cloud.h"
#include "drone_cloud_config.h"

#include "qcm_mqtt.h"
#include "qcm_mqtt_config.h"
#include "qcm_sha1.h"
#include "qcm_utils.h"
#include "qosa_rtc.h"

#ifdef CONFIG_QCM_MQTT_FUNC

/* 事件队列元素类型：MQTT 回调转投的事件，或业务层提交的发送请求。 */
typedef enum
{
    CLOUD_Q_EVENT = 0, /*!< MQTT 事件（evt_arg 由 MQTT 层分配，由本模块释放） */
    CLOUD_Q_PUBLISH,   /*!< 业务层提交的发送请求（topic/payload 为堆内存副本） */
} cloud_q_kind_e;

/**
 * @struct cloud_q_item_t
 * @brief 云通道任务队列元素。
 */
typedef struct
{
    cloud_q_kind_e kind;     /*!< 元素类型 */
    int            event_id; /*!< MQTT 事件 ID，仅 CLOUD_Q_EVENT 有效 */
    void          *evt_arg;  /*!< MQTT 事件参数，仅 CLOUD_Q_EVENT 有效 */
    char          *topic;    /*!< 目标 Topic，仅 CLOUD_Q_PUBLISH 有效 */
    char          *payload;  /*!< 载荷，仅 CLOUD_Q_PUBLISH 有效 */
} cloud_q_item_t;

/**
 * @struct cloud_ctx_t
 * @brief 云通道运行时上下文。
 */
typedef struct
{
    qosa_uint8_t      client_idx;                   /*!< MQTT 客户端句柄 */
    qosa_bool_t       client_created;               /*!< 客户端是否已创建 */
    qosa_bool_t       connected;                    /*!< 是否已 CONNECT 成功 */
    qosa_mutex_t      connected_mutex;
    int               msg_id;                       /*!< MQTT 报文标识 */
    qosa_msgq_t       msgq;                         /*!< 事件/发送请求队列 */
    car_cloud_rx_cb_t rx_cb;                        /*!< 下行报文回调 */
    char              client_id[QOSA_ARRAY_BYTE_512]; /*!< 拼接后的 ClientId */
    char              username[QOSA_ARRAY_BYTE_128];  /*!< 用户名 */
    char              password[QOSA_ARRAY_BYTE_128];  /*!< 签名密码 */
} cloud_ctx_t;

static cloud_ctx_t g_cloud_ctx = {0};

/**
 * @brief 在互斥保护下更新 MQTT 连接状态。
 *
 * @details 连接标志会被业务任务读取，因此写入必须持锁，避免读到撕裂值。
 *
 * @param connected 新的连接状态。
 */
static void cloud_set_connected(qosa_bool_t connected)
{
    if (g_cloud_ctx.connected_mutex != QOSA_NULL &&
        qosa_mutex_lock(g_cloud_ctx.connected_mutex, QOSA_WAIT_FOREVER) == QOSA_OK)
    {
        g_cloud_ctx.connected = connected;
        (void)qosa_mutex_unlock(g_cloud_ctx.connected_mutex);
    }
}

/**
 * @brief 检查云端地址与三元组是否都已配置。
 *
 * @details 任一字段为空都视为未配置，此时云通道不启动，飞控仍可脱机运行。
 *
 * @return 1 表示配置完整，0 表示存在空字段。
 */
static int cloud_credentials_configured(void)
{
    return CAR_CLOUD_SERVER_ADDR[0] != '\0' && CAR_CLOUD_PRODUCT_KEY[0] != '\0' &&
           CAR_CLOUD_DEVICE_NAME[0] != '\0' && CAR_CLOUD_DEVICE_SECRET[0] != '\0';
}

/**
 * @brief 按阿里云 IoT 规则生成 MQTT 登录三要素。
 *
 * @details
 * clientId 形如 "{clientId}|securemode=3,signmethod=hmacsha1,timestamp=xxx|"，
 * username 为 "{deviceName}&{productKey}"，password 是用 deviceSecret 对
 * "clientId...deviceName...productKey...timestamp..." 内容做 HMAC-SHA1 后
 * 得到的十六进制小写字符串。结果写入全局上下文，供 CONNECT 使用。
 *
 * @return 0 表示成功，-1 表示临时缓冲区分配失败。
 */
static int build_login_info(void)
{
    qosa_time_t   tv_sec = 0;
    char         *content = QOSA_NULL;
    char          tv_sec_buf[65] = {0};
    unsigned char digest[20] = {0};
    int           i = 0;

    tv_sec = qosa_get_system_time_seconds();
    tv_sec &= 0x7FFFFFFFFFFFFFFF;

    content = qosa_malloc(QOSA_ARRAY_BYTE_1024);
    if (content == QOSA_NULL)
    {
        return -1;
    }
    qosa_memset(content, 0, QOSA_ARRAY_BYTE_1024);

    qcm_utils_int64_to_text((qosa_int64_t)tv_sec, tv_sec_buf, 10);
    qosa_snprintf(content,
                  QOSA_ARRAY_BYTE_1024,
                  "clientId%sdeviceName%sproductKey%stimestamp%s",
                  CAR_CLOUD_CLIENT_ID_RAW,
                  CAR_CLOUD_DEVICE_NAME,
                  CAR_CLOUD_PRODUCT_KEY,
                  tv_sec_buf);

    qosa_snprintf(g_cloud_ctx.client_id,
                  sizeof(g_cloud_ctx.client_id),
                  "%s|securemode=3,signmethod=hmacsha1,timestamp=%s|",
                  CAR_CLOUD_CLIENT_ID_RAW,
                  tv_sec_buf);
    qosa_snprintf(g_cloud_ctx.username,
                  sizeof(g_cloud_ctx.username),
                  "%s&%s",
                  CAR_CLOUD_DEVICE_NAME,
                  CAR_CLOUD_PRODUCT_KEY);

    qcm_hmac_sha1((unsigned char *)CAR_CLOUD_DEVICE_SECRET,
                  (int)qosa_strlen(CAR_CLOUD_DEVICE_SECRET),
                  (unsigned char *)content,
                  (int)qosa_strlen(content),
                  digest);
    qosa_free(content);

    qosa_memset(g_cloud_ctx.password, 0, sizeof(g_cloud_ctx.password));
    for (i = 0; i < (int)sizeof(digest); i++)
    {
        qosa_snprintf(g_cloud_ctx.password + (i * 2), sizeof(g_cloud_ctx.password) - (i * 2), "%02x", digest[i]);
    }

    CAR_LOGI("[cloud][step3] login info ready, clientid=%s", g_cloud_ctx.client_id);
    CAR_LOGD("[cloud][step3] username=%s", g_cloud_ctx.username);

    return 0;
}

/**
 * @brief 释放一条 MQTT 事件响应对象及其内部 data。
 *
 * @details SUBACK 的 qoss 字段由 MQTT 层单独分配，必须先释放它再释放响应体，
 * 否则会造成内存泄漏。
 *
 * @param event_id MQTT 事件 ID。
 * @param resp MQTT 通用响应对象，可为 QOSA_NULL。
 */
static void cloud_free_event(int event_id, qcm_mqtt_common_resp_t *resp)
{
    if (resp == QOSA_NULL)
    {
        return;
    }

    if (resp->data != QOSA_NULL)
    {
        /* SUBACK 的 qoss 由 MQTT 层单独分配，需要先释放再释放响应体。 */
        if (event_id == (int)QCM_MQTT_CLIENT_SUBACK_EVENT)
        {
            qcm_mqtt_suback_resp_t *suback = (qcm_mqtt_suback_resp_t *)resp->data;

            if (suback->qoss != QOSA_NULL)
            {
                qosa_free(suback->qoss);
                suback->qoss = QOSA_NULL;
            }
        }
        qosa_free(resp->data);
        resp->data = QOSA_NULL;
    }

    qosa_free(resp);
}

/**
 * @brief 释放一个队列元素占据的全部资源。
 *
 * @details 发送请求释放堆上的 topic 与 payload 副本；MQTT 事件转交
 * cloud_free_event() 处理。释放后把结构清零，防止重复释放。
 *
 * @param item 队列元素，可为 QOSA_NULL。
 */
static void cloud_item_free(cloud_q_item_t *item)
{
    if (item == QOSA_NULL)
    {
        return;
    }

    if (item->kind == CLOUD_Q_PUBLISH)
    {
        if (item->topic != QOSA_NULL)
        {
            qosa_free(item->topic);
        }
        if (item->payload != QOSA_NULL)
        {
            qosa_free(item->payload);
        }
    }
    else
    {
        cloud_free_event(item->event_id, (qcm_mqtt_common_resp_t *)item->evt_arg);
    }

    qosa_memset(item, 0, sizeof(*item));
}

/**
 * @brief MQTT 事件回调：只把事件转投到队列。
 *
 * @details
 * 该回调运行在 MQTT 协议栈上下文中，任何耗时操作都会拖慢收发，因此这里只做
 * 入队。队列满时立刻释放 MQTT 层分配的对象并丢弃事件，避免内存泄漏。
 *
 * @param event_id 事件 ID。
 * @param evt_param 事件参数，由 MQTT 层分配。
 * @param user_param 用户参数，未使用。
 */
static void cloud_event_cb(qcm_mqtt_client_event_e event_id, void *evt_param, void *user_param)
{
    cloud_q_item_t item = {0};

    QOSA_UNUSED(user_param);

    if ((evt_param == QOSA_NULL) || (g_cloud_ctx.msgq == QOSA_NULL))
    {
        return;
    }

    item.kind = CLOUD_Q_EVENT;
    item.event_id = (int)event_id;
    item.evt_arg = evt_param;

    CAR_LOGD("[cloud][cb] event=%d", event_id);

    if (qosa_msgq_release(g_cloud_ctx.msgq, sizeof(item), (qosa_uint8_t *)&item, QOSA_NO_WAIT) != QOSA_OK)
    {
        /* 队列满时丢弃事件并释放 MQTT 层分配的对象，避免内存泄漏。 */
        cloud_free_event((int)event_id, (qcm_mqtt_common_resp_t *)evt_param);
        CAR_LOGE("[cloud][cb] event %d dropped", (int)event_id);
    }
}

/**
 * @brief 初始化 MQTT 客户端并请求打开网络连接。
 *
 * @details
 * 客户端只在第一次调用时创建，之后复用同一句柄重连。配置取自 CAR_CLOUD_*
 * 系列参数，clean_session 置真表示每次连接都从干净会话开始。
 *
 * @return 0 表示已发起打开请求，-1 表示配置、创建、初始化或打开失败。
 */
static int cloud_open(void)
{
    qcm_mqtt_config_t option = {0};

    CAR_LOGI("[cloud][step1] open %s:%d", CAR_CLOUD_SERVER_ADDR, CAR_CLOUD_SERVER_PORT);

    if (qcm_mqtt_client_default_config(&option) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step1] default config failed");
        return -1;
    }

    option.version = QCM_MQTT_VERSION_V3_1_1;
    option.sim_id = CAR_CLOUD_SIM_ID;
    option.pdp_cid = CAR_CLOUD_PDP_CID;
    option.kalive_time = CAR_CLOUD_KEEP_ALIVE_S;
    option.delivery_time = CAR_CLOUD_DELIVERY_TIME_S;
    option.delivery_cnt = CAR_CLOUD_DELIVERY_CNT;
    option.clean_session = QOSA_TRUE;

    if (g_cloud_ctx.client_created == QOSA_FALSE)
    {
        g_cloud_ctx.client_idx = qcm_mqtt_client_create();
        if (g_cloud_ctx.client_idx == 0)
        {
            CAR_LOGE("[cloud][step1] client create failed");
            return -1;
        }
        g_cloud_ctx.client_created = QOSA_TRUE;
        CAR_LOGI("[cloud][step1] client created, idx=%d", g_cloud_ctx.client_idx);
    }

    if (qcm_mqtt_client_init(g_cloud_ctx.client_idx, &option, cloud_event_cb, QOSA_NULL) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step1] client init failed");
        return -1;
    }

    if (qcm_mqtt_client_open(g_cloud_ctx.client_idx, CAR_CLOUD_SERVER_ADDR, CAR_CLOUD_SERVER_PORT) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step1] client open failed");
        return -1;
    }

    CAR_LOGI("[cloud][step1] open requested, waiting open event");
    return 0;
}

/**
 * @brief 生成登录三要素并发起 MQTT CONNECT。
 *
 * @details 登录信息生成失败或请求失败都只记录日志，由外层按重连周期重试。
 */
static void cloud_connect(void)
{
    if (build_login_info() != 0)
    {
        CAR_LOGE("[cloud][step3] login info build failed");
        return;
    }

    if (qcm_mqtt_client_connect(g_cloud_ctx.client_idx,
                                g_cloud_ctx.client_id,
                                (int)qosa_strlen(g_cloud_ctx.client_id),
                                g_cloud_ctx.username,
                                (int)qosa_strlen(g_cloud_ctx.username),
                                g_cloud_ctx.password,
                                (int)qosa_strlen(g_cloud_ctx.password)) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step3] connect request failed");
        return;
    }

    CAR_LOGI("[cloud][step3] connect requested, waiting connect event");
}

/**
 * @brief 订阅下行控制 Topic。
 *
 * @details
 * 使用 QoS1 订阅，尽量保证控制帧不丢。Topic 字符串由 MQTT 层按需分配，
 * 订阅请求发出后立即释放，避免长期占用内存。
 */
static void cloud_subscribe(void)
{
    qcm_mqtt_sub_topic_t  topic = {0};
    qcm_mqtt_sub_config_t sub_info = {0};

    if (qcm_mqtt_malloc_data(&topic.topic, (qosa_uint32_t)qosa_strlen(CAR_CLOUD_TOPIC_DOWNLINK), CAR_CLOUD_TOPIC_DOWNLINK) !=
        QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step4] topic alloc failed");
        return;
    }
    topic.qos = QCM_MQTT_AT_LEAST_ONCE_DELIVERY;

    sub_info.msg_id = g_cloud_ctx.msg_id++;
    sub_info.topics = &topic;
    sub_info.topic_cnt = 1;

    if (qcm_mqtt_client_subscribe(g_cloud_ctx.client_idx, &sub_info) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][step4] subscribe request failed");
    }
    else
    {
        CAR_LOGI("[cloud][step4] subscribe requested, topic=%s", CAR_CLOUD_TOPIC_DOWNLINK);
    }

    qcm_mqtt_free_data(&topic.topic);
}

/**
 * @brief 立即向指定 Topic 发布一条文本消息。
 *
 * @details 使用 QoS0 且不保留消息：遥测允许偶尔丢一条，重发反而占用配额。
 *
 * @param tag 日志前缀，用于区分发布场景。
 * @param topic 目标 Topic。
 * @param payload 以 '\0' 结尾的载荷。
 * @note 只能在云通道任务上下文中调用，直接调用 MQTT API 不是线程安全的。
 */
static void cloud_publish_now(const char *tag, const char *topic, const char *payload)
{
    qcm_mqtt_pub_config_t pub_info = {0};

    pub_info.msg_id = g_cloud_ctx.msg_id++;
    pub_info.qos = QCM_MQTT_AT_MOST_ONCE_DELIVERY;
    pub_info.retain = QOSA_FALSE;
    pub_info.topic.data_ptr = (char *)topic;
    pub_info.topic.data_len = (qosa_uint32_t)qosa_strlen(topic);
    pub_info.payload.data_ptr = (char *)payload;
    pub_info.payload.data_len = (qosa_uint32_t)qosa_strlen(payload);

    if (qcm_mqtt_client_publish(g_cloud_ctx.client_idx, &pub_info) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][%s] publish failed, topic=%s", tag, topic);
        return;
    }

    CAR_LOGI("[cloud][%s] publish topic=%s payload=%s", tag, topic, payload);
}

/**
 * @brief 处理队列中的一条发送请求。
 *
 * @details 链路未连接时直接丢弃并打印告警，不排队等待，避免断链期间堆积内存。
 *
 * @param item 发送请求元素。
 */
static void cloud_handle_publish(cloud_q_item_t *item)
{
    if (g_cloud_ctx.connected == QOSA_FALSE)
    {
        CAR_LOGW("[cloud][tx] link down, drop publish topic=%s", (item->topic == QOSA_NULL) ? "?" : item->topic);
        return;
    }

    cloud_publish_now("tx", item->topic, item->payload);
}

/**
 * @brief 判断收到的 Topic 是否与期望值一致。
 *
 * @details
 * SDK 回传的 data_len 可能包含结尾符，因此先扫描到 '\0' 得到实际长度，
 * 再比较长度和内容，避免把前缀相同的 Topic 误判为匹配。
 *
 * @param topic 收到的 Topic 数据块。
 * @param expect 期望的 Topic 字符串。
 * @return QOSA_TRUE 表示匹配，QOSA_FALSE 表示不匹配或参数为空。
 */
static qosa_bool_t topic_match(const qcm_mqtt_data_t *topic, const char *expect)
{
    size_t expect_len = 0;
    size_t actual_len = 0;

    if ((topic == QOSA_NULL) || (topic->data_ptr == QOSA_NULL))
    {
        return QOSA_FALSE;
    }

    expect_len = strlen(expect);
    while ((actual_len < topic->data_len) && (topic->data_ptr[actual_len] != '\0'))
    {
        actual_len++;
    }

    if (actual_len != expect_len)
    {
        return QOSA_FALSE;
    }

    return (memcmp(expect, topic->data_ptr, expect_len) == 0) ? QOSA_TRUE : QOSA_FALSE;
}

/**
 * @brief 读取一条新到达的订阅消息并分发给业务回调。
 *
 * @details
 * 依次做四件事：读取存储的消息、校验 Topic、把 payload 复制成以 '\0' 结尾的
 * 缓冲区、调用业务回调。任何一步失败都会释放已分配的内存。payload 长度达到
 * 上限时丢弃并告警。
 *
 * @param resp_ptr MQTT 通用响应对象，其 data 指向新消息通知。
 */
static void cloud_read_new_message(qcm_mqtt_common_resp_t *resp_ptr)
{
    qcm_mqtt_new_msg_notify_t *notify = (qcm_mqtt_new_msg_notify_t *)resp_ptr->data;
    qcm_mqtt_recv_pub_t        recv_pub = {0};
    char                      *payload = QOSA_NULL;

    if (notify == QOSA_NULL)
    {
        return;
    }

    if (qcm_mqtt_client_read_subcribe_message(resp_ptr->client_id, notify->store_id, &recv_pub) != QCM_MQTT_RES_OK)
    {
        CAR_LOGE("[cloud][rx] read store_id=%d failed", notify->store_id);
        return;
    }

    CAR_LOGI("[cloud][rx] topic=%.*s topic_len=%d payload_len=%d",
          (recv_pub.topic.data_ptr == QOSA_NULL) ? 1 :
              (int)((recv_pub.topic.data_len < CAR_CLOUD_TOPIC_MAX) ? recv_pub.topic.data_len : CAR_CLOUD_TOPIC_MAX - 1),
          (recv_pub.topic.data_ptr == QOSA_NULL) ? "?" : recv_pub.topic.data_ptr,
          (int)recv_pub.topic.data_len,
          (int)recv_pub.payload.data_len);

    if ((recv_pub.payload.data_ptr == QOSA_NULL) || (recv_pub.payload.data_len == 0) ||
        (recv_pub.payload.data_len >= CAR_CLOUD_RX_PAYLOAD_MAX) || (g_cloud_ctx.rx_cb == QOSA_NULL))
    {
        if (recv_pub.payload.data_len >= CAR_CLOUD_RX_PAYLOAD_MAX)
        {
            CAR_LOGW("[cloud][rx] payload too long, len=%d", (int)recv_pub.payload.data_len);
        }
        qcm_mqtt_free_data(&recv_pub.topic);
        qcm_mqtt_free_data(&recv_pub.payload);
        return;
    }

    /* 回调要求以 '\0' 结尾，MQTT 层只保证二进制长度。 */
    payload = qosa_malloc(recv_pub.payload.data_len + 1);
    if (payload == QOSA_NULL)
    {
        CAR_LOGE("[cloud][rx] no memory for payload");
        qcm_mqtt_free_data(&recv_pub.topic);
        qcm_mqtt_free_data(&recv_pub.payload);
        return;
    }
    qosa_memcpy(payload, recv_pub.payload.data_ptr, recv_pub.payload.data_len);
    payload[recv_pub.payload.data_len] = '\0';

    if (topic_match(&recv_pub.topic, CAR_CLOUD_TOPIC_DOWNLINK) != QOSA_TRUE)
    {
        CAR_LOGW("[cloud][rx] unexpected topic, dropped");
        qosa_free(payload);
        qcm_mqtt_free_data(&recv_pub.topic);
        qcm_mqtt_free_data(&recv_pub.payload);
        return;
    }

    g_cloud_ctx.rx_cb((recv_pub.topic.data_ptr == QOSA_NULL) ? "" : recv_pub.topic.data_ptr,
                      payload,
                      recv_pub.payload.data_len);

    qosa_free(payload);
    qcm_mqtt_free_data(&recv_pub.topic);
    qcm_mqtt_free_data(&recv_pub.payload);
}

/**
 * @brief 分发一条 MQTT 事件。
 *
 * @details
 * OPEN 成功才发起 CONNECT，CONNECT 成功才置连接标志并订阅，SUBACK 成功即视为
 * 通道就绪。任一步返回失败都让外层走重连流程。
 *
 * @param item 队列元素。
 * @return 0 表示连接可继续，-1 表示需要重连。
 */
static int cloud_dispatch(const cloud_q_item_t *item)
{
    qcm_mqtt_common_resp_t *resp_ptr = (qcm_mqtt_common_resp_t *)item->evt_arg;
    int                     ret = 0;

    if (resp_ptr == QOSA_NULL)
    {
        return 0;
    }

    switch ((qcm_mqtt_client_event_e)item->event_id)
    {
        case QCM_MQTT_CLIENT_OPEN_EVENT:
            CAR_LOGI("[cloud][step2] open event, result=%x", resp_ptr->result);
            if (resp_ptr->result == QCM_MQTT_RES_OK)
            {
                cloud_connect();
            }
            else
            {
                ret = -1;
            }
            break;

        case QCM_MQTT_CLIENT_CONNECT_EVENT:
            CAR_LOGI("[cloud][step3] connect event, result=%x code=%d", resp_ptr->result, resp_ptr->pocotrol_code);
            if (resp_ptr->result == QCM_MQTT_RES_OK)
            {
                cloud_set_connected(QOSA_TRUE);
                cloud_subscribe();
            }
            else
            {
                ret = -1;
            }
            break;

        case QCM_MQTT_CLIENT_SUBACK_EVENT:
            CAR_LOGI("[cloud][step5] suback, result=%x", resp_ptr->result);
            if (resp_ptr->result == QCM_MQTT_RES_OK)
            {
                CAR_LOGI("[cloud][ready] channel is up, waiting downlink commands");
            }
            break;

        case QCM_MQTT_CLIENT_PUBLISH_EVENT:
            CAR_LOGD("[cloud][pub] publish event, msg_id=%d result=%x", resp_ptr->msg_id, resp_ptr->result);
            break;

        case QCM_MQTT_CLIENT_NEW_MESSAGE_EVENT:
            cloud_read_new_message(resp_ptr);
            break;

        case QCM_MQTT_CLIENT_STATE_EVENT:
        case QCM_MQTT_CLIENT_DISCONNECT_EVENT:
        case QCM_MQTT_CLIENT_CLOSE_EVENT:
            CAR_LOGW("[cloud][down] link down, event=%d result=%x", item->event_id, resp_ptr->result);
            ret = -1;
            break;

        default:
            CAR_LOGD("[cloud][evt] unhandled event=%d", item->event_id);
            break;
    }

    return ret;
}

/**
 * @brief 清空队列中的残留消息。
 *
 * @details
 * 断链后队列里可能还留有旧的发送请求和事件对象，重连前必须逐条释放，
 * 否则既会污染新连接，也会泄漏内存。
 */
static void cloud_drain_msgq(void)
{
    cloud_q_item_t item = {0};

    while (qosa_msgq_wait(g_cloud_ctx.msgq, (qosa_uint8_t *)&item, sizeof(item), QOSA_NO_WAIT) == QOSA_OK)
    {
        cloud_item_free(&item);
    }
}

/**
 * @brief 云通道任务主循环：连接、订阅、收发消息并在断线后重连。
 *
 * @details
 * 任务通过队列接收两类输入：MQTT 回调转投的事件、业务层提交的发送请求。
 * 事件驱动连接状态机，发送请求只在连接可用时真正发出。空闲或处理期间检测到
 * 连接失效就清理队列，并按 CAR_CLOUD_RETRY_DELAY_S 重新开始。
 *
 * @param argv 任务参数，未使用。
 */
static void cloud_task(void *argv)
{
    cloud_q_item_t item = {0};
    qosa_uint32_t  idle_ms = 0;

    QOSA_UNUSED(argv);

    CAR_LOGI("[cloud][step0] task started, wait %ds for network", CAR_CLOUD_BOOT_DELAY_S);
    qosa_task_sleep_sec(CAR_CLOUD_BOOT_DELAY_S);

    while (1)
    {
        cloud_drain_msgq();

        if (cloud_open() != 0)
        {
            (void)qcm_mqtt_client_close(g_cloud_ctx.client_idx);
            CAR_LOGW("[cloud][retry] open failed, retry in %ds", CAR_CLOUD_RETRY_DELAY_S);
            qosa_task_sleep_sec(CAR_CLOUD_RETRY_DELAY_S);
            continue;
        }

        idle_ms = 0;
        while (1)
        {
            qosa_memset(&item, 0, sizeof(item));
            if (qosa_msgq_wait(g_cloud_ctx.msgq, (qosa_uint8_t *)&item, sizeof(item), CAR_CLOUD_EVENT_WAIT_MS) !=
                QOSA_OK)
            {
                /* 连接阶段长时间没有事件（CONNECT 未被应答）视为异常，主动重连。 */
                idle_ms += CAR_CLOUD_EVENT_WAIT_MS;
                if ((g_cloud_ctx.connected == QOSA_FALSE) && (idle_ms >= CAR_CLOUD_CONNECT_TIMEOUT_MS))
                {
                    CAR_LOGW("[cloud][retry] connect timeout after %dms", (int)idle_ms);
                    break;
                }
                if (g_cloud_ctx.connected == QOSA_TRUE)
                {
                    idle_ms = 0;
                }
                continue;
            }

            idle_ms = 0;

            if (item.kind == CLOUD_Q_PUBLISH)
            {
                cloud_handle_publish(&item);
                cloud_item_free(&item);
                continue;
            }

            if (cloud_dispatch(&item) != 0)
            {
                cloud_set_connected(QOSA_FALSE);
                cloud_item_free(&item);
                break;
            }

            cloud_item_free(&item);
        }

        cloud_set_connected(QOSA_FALSE);
        (void)qcm_mqtt_client_close(g_cloud_ctx.client_idx);
        cloud_drain_msgq();
        CAR_LOGW("[cloud][retry] link closed, reconnect in %ds", CAR_CLOUD_RETRY_DELAY_S);
        qosa_task_sleep_sec(CAR_CLOUD_RETRY_DELAY_S);
    }
}

/**
 * @brief 启动云通道（阿里云 MQTT）。
 *
 * @details
 * 先校验三元组配置，再创建队列与任务；已启动过或配置不完整时不会重复创建任务。
 *
 * @param rx_cb 下行报文回调。
 * @return 0 表示任务已创建，-1 表示配置不完整或资源创建失败。
 */
int car_cloud_init(car_cloud_rx_cb_t rx_cb)
{
    qosa_task_t task = QOSA_NULL;

    if (!cloud_credentials_configured())
    {
        CAR_LOGW("[cloud][init] credentials are not configured");
        return -1;
    }

    if (g_cloud_ctx.msgq != QOSA_NULL)
    {
        CAR_LOGW("[cloud][init] channel already initialized");
        return 0;
    }

    g_cloud_ctx.msg_id = 1;
    g_cloud_ctx.connected = QOSA_FALSE;
    g_cloud_ctx.rx_cb = rx_cb;

    if (qosa_mutex_create(&g_cloud_ctx.connected_mutex) != QOSA_OK)
    {
        CAR_LOGE("[cloud][init] mutex create failed");
        return -1;
    }

    if (qosa_msgq_create(&g_cloud_ctx.msgq, sizeof(cloud_q_item_t), CAR_CLOUD_MSGQ_DEPTH) != QOSA_OK)
    {
        CAR_LOGE("[cloud][init] msgq create failed");
        (void)qosa_mutex_delete(g_cloud_ctx.connected_mutex);
        g_cloud_ctx.connected_mutex = QOSA_NULL;
        return -1;
    }

    if (qosa_task_create(&task,
                         CAR_CLOUD_TASK_STACK_SIZE,
                         CAR_CLOUD_TASK_PRIO,
                         "car_cloud",
                         cloud_task,
                         QOSA_NULL) != QOSA_OK)
    {
        CAR_LOGE("[cloud][init] task create failed");
        (void)qosa_msgq_delete(g_cloud_ctx.msgq);
        g_cloud_ctx.msgq = QOSA_NULL;
        (void)qosa_mutex_delete(g_cloud_ctx.connected_mutex);
        g_cloud_ctx.connected_mutex = QOSA_NULL;
        return -1;
    }

    CAR_LOGI("[cloud][init] channel init done, sub=%s pub=%s", CAR_CLOUD_TOPIC_DOWNLINK, CAR_CLOUD_TOPIC_UPLINK);
    return 0;
}

/**
 * @brief 向指定 Topic 发布一条文本消息（异步入队）。
 *
 * @details 参数校验通过后把 topic 与 payload 各复制一份到堆上再入队，调用方
 * 可以立刻释放自己的缓冲区。
 *
 * @param topic 目标 Topic，不能为空。
 * @param payload 以 '\0' 结尾的载荷，不能为空。
 * @return 0 表示已入队，-1 表示未连接、参数非法或队列已满。
 */
int car_cloud_publish(const char *topic, const char *payload)
{
    cloud_q_item_t item = {0};
    size_t         topic_len = 0;
    size_t         payload_len = 0;

    if ((topic == QOSA_NULL) || (payload == QOSA_NULL) || (g_cloud_ctx.msgq == QOSA_NULL))
    {
        return -1;
    }

    topic_len = strlen(topic);
    payload_len = strlen(payload);
    if ((topic_len == 0) || (topic_len >= CAR_CLOUD_TOPIC_MAX) || (payload_len >= CAR_CLOUD_PUBLISH_MAX))
    {
        CAR_LOGW("[cloud][tx] invalid publish, topic_len=%d payload_len=%d", (int)topic_len, (int)payload_len);
        return -1;
    }

    item.kind = CLOUD_Q_PUBLISH;
    item.topic = qosa_malloc(topic_len + 1);
    item.payload = qosa_malloc(payload_len + 1);
    if ((item.topic == QOSA_NULL) || (item.payload == QOSA_NULL))
    {
        CAR_LOGE("[cloud][tx] no memory for publish");
        if (item.topic != QOSA_NULL)
        {
            qosa_free(item.topic);
        }
        if (item.payload != QOSA_NULL)
        {
            qosa_free(item.payload);
        }
        return -1;
    }

    qosa_memcpy(item.topic, topic, topic_len + 1);
    qosa_memcpy(item.payload, payload, payload_len + 1);

    if (qosa_msgq_release(g_cloud_ctx.msgq, sizeof(item), (qosa_uint8_t *)&item, QOSA_NO_WAIT) != QOSA_OK)
    {
        CAR_LOGW("[cloud][tx] queue full, publish dropped");
        qosa_free(item.topic);
        qosa_free(item.payload);
        return -1;
    }

    return 0;
}

/**
 * @brief 向默认上行 Topic 发布一条文本消息。
 *
 * @param payload 以 '\0' 结尾的载荷，不能为空。
 * @return 0 表示已入队，-1 表示失败。
 */
int car_cloud_publish_uplink(const char *payload)
{
    return car_cloud_publish(CAR_CLOUD_TOPIC_UPLINK, payload);
}

/**
 * @brief 查询云通道当前是否已连接。
 *
 * @details 读取连接标志时持锁，避免读到中间状态。
 *
 * @return 1 表示已连接，0 表示未连接。
 */
int car_cloud_is_connected(void)
{
    int connected = 0;
    if (g_cloud_ctx.connected_mutex != QOSA_NULL &&
        qosa_mutex_lock(g_cloud_ctx.connected_mutex, QOSA_WAIT_FOREVER) == QOSA_OK)
    {
        connected = (g_cloud_ctx.connected == QOSA_TRUE) ? 1 : 0;
        (void)qosa_mutex_unlock(g_cloud_ctx.connected_mutex);
    }
    return connected;
}

#else /* !CONFIG_QCM_MQTT_FUNC */

/**
 * @brief MQTT 未编译进来时的桩实现。
 *
 * @param rx_cb 下行回调，未使用。
 * @return 始终为 -1，表示云通道不可用。
 */
int car_cloud_init(car_cloud_rx_cb_t rx_cb)
{
    QOSA_UNUSED(rx_cb);
    CAR_LOGW("[cloud][init] MQTT client functionality is disabled (CONFIG_QCM_MQTT_FUNC=n)");
    return -1;
}

/**
 * @brief MQTT 未编译进来时的发布桩实现。
 *
 * @param topic 主题，未使用。
 * @param payload 载荷，未使用。
 * @return 始终为 -1，表示云通道不可用。
 */
int car_cloud_publish(const char *topic, const char *payload)
{
    QOSA_UNUSED(topic);
    QOSA_UNUSED(payload);
    return -1;
}

/**
 * @brief MQTT 未编译进来时的上行桩实现。
 *
 * @param payload 载荷，未使用。
 * @return 始终为 -1，表示云通道不可用。
 */
int car_cloud_publish_uplink(const char *payload)
{
    QOSA_UNUSED(payload);
    return -1;
}

/**
 * @brief MQTT 未编译进来时的连接查询桩实现。
 *
 * @return 始终为 0，表示未连接。
 */
int car_cloud_is_connected(void)
{
    return 0;
}

#endif /* CONFIG_QCM_MQTT_FUNC */
