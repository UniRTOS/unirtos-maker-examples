#include "humiture_demo.h"
#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_log.h"
#include "qcm_mqtt.h"
#include "qcm_mqtt_config.h"
#include "qcm_vtls.h"
#include "unirtos_app_init_registry.h"
#include <string.h>

#define QOS_LOG_TAG LOG_TAG_DEMO

#define MQTT_SERVER_ADDR "your_mqtt_server_address"
#define MQTT_SERVER_PORT 8883
#define MQTT_CLIENT_NAME "your_client_name"
#define MQTT_USERNAME "your_username"
#define MQTT_PASSWORD "your_password"
#define MQTT_CONTROL_TOPIC "humiture_subscribe"
#define MQTT_DEFAULT_QOS QCM_MQTT_AT_MOST_ONCE_DELIVERY
#define MQTT_TASK_STACK_SIZE 8192
#define MQTT_QUEUE_DEPTH 10
#define MQTT_QUEUE_WAIT_MS 100

typedef struct
{
    qcm_mqtt_client_event_e event_id;
    void *param;
} mqtt_evt_t;

static qcm_mqtt_config_t g_mqtt_config;
static qcm_ssl_config_t g_ssl_config;
static qosa_msgq_t g_mqtt_msgq;
static qosa_uint8_t g_mqtt_client_id;
static int g_mqtt_msg_id;

static const char g_mqtt_ca_cert[] =
"-----BEGIN CERTIFICATE-----\n"
"your_ca_cert_here\n"
"your_ca_cert_here\n"
"-----END CERTIFICATE-----\n";

static void mqtt_free_event(qcm_mqtt_client_event_e event_id, qcm_mqtt_common_resp_t *resp)
{
    if (resp == QOSA_NULL)
        return;
    if (event_id == QCM_MQTT_CLIENT_STATE_EVENT || event_id == QCM_MQTT_CLIENT_PUBLISH_EVENT ||
        (resp->result == QCM_MQTT_RES_OK &&
         (event_id == QCM_MQTT_CLIENT_NEW_MESSAGE_EVENT ||
          event_id == QCM_MQTT_CLIENT_SUBSCRIBE_EVENT ||
          event_id == QCM_MQTT_CLIENT_UNSUBSCRIBE_EVENT ||
          event_id == QCM_MQTT_CLIENT_SUBACK_EVENT)))
    {
        if (event_id == QCM_MQTT_CLIENT_SUBACK_EVENT && resp->data != QOSA_NULL)
            qosa_free(((qcm_mqtt_suback_resp_t *)resp->data)->qoss);
        qosa_free(resp->data);
    }
    qosa_free(resp);
}

static void mqtt_discard_message(qcm_mqtt_common_resp_t *resp)
{
    qcm_mqtt_new_msg_notify_t *notification = (qcm_mqtt_new_msg_notify_t *)resp->data;
    qcm_mqtt_recv_pub_t message = {0};
    if (qcm_mqtt_client_read_subcribe_message(resp->client_id, notification->store_id, &message) == QCM_MQTT_RES_OK)
    {
        qosa_free(message.topic.data_ptr);
        qosa_free(message.payload.data_ptr);
    }
}

static void mqtt_event_cb(qcm_mqtt_client_event_e event_id, void *evt_param, void *user_param)
{
    mqtt_evt_t evt;
    QOSA_UNUSED(user_param);
    if (evt_param == QOSA_NULL)
        return;
    evt.event_id = event_id;
    evt.param = evt_param;
    if (qosa_msgq_release(g_mqtt_msgq, sizeof(evt), (qosa_uint8_t *)&evt, QOSA_NO_WAIT) != QOSA_OK)
    {
        QLOGE("[emqx-humiture] event %d dropped: queue full", event_id);
        qcm_mqtt_common_resp_t *resp = (qcm_mqtt_common_resp_t *)evt_param;
        if (event_id == QCM_MQTT_CLIENT_NEW_MESSAGE_EVENT)
            mqtt_discard_message(resp);
        mqtt_free_event(event_id, resp);
    }
}

static int mqtt_start(void)
{
    int ret = qcm_mqtt_client_default_config(&g_mqtt_config);
    if (ret != QCM_MQTT_RES_OK)
        return -1;
    g_mqtt_config.version = QCM_MQTT_VERSION_V3_1_1;
    g_mqtt_config.sim_id = 0;
    g_mqtt_config.pdp_cid = 1;
    g_mqtt_config.kalive_time = 60;
    g_mqtt_config.clean_session = QOSA_TRUE;

    qosa_memset(&g_ssl_config, 0, sizeof(g_ssl_config));
    g_ssl_config.ssl_version = QCM_SSL_VERSION_3;
    g_ssl_config.transport = QCM_SSL_TLS_PROTOCOL;

g_ssl_config.auth_mode = QCM_SSL_VERIFY_SERVER;
       g_ssl_config.sni_enable = QOSA_TRUE;
    g_ssl_config.ssl_negotiate_timeout = 30;
    g_ssl_config.ca_cert_buffer[0] = (char *)g_mqtt_ca_cert;
    g_mqtt_config.ssl_enable = QOSA_TRUE;
    g_mqtt_config.ssl_ctx_id = 0;
    g_mqtt_config.ssl_config = &g_ssl_config;

    if (qosa_msgq_create(&g_mqtt_msgq, sizeof(mqtt_evt_t), MQTT_QUEUE_DEPTH) != QOSA_OK)
        return -1;
    g_mqtt_client_id = qcm_mqtt_client_create();
    if (g_mqtt_client_id == 0)
        return -1;
    ret = qcm_mqtt_client_init(g_mqtt_client_id, &g_mqtt_config, mqtt_event_cb, QOSA_NULL);
    if (ret != QCM_MQTT_RES_OK)
        return -1;

    QLOGI("[emqx-humiture] opening %s:%d", MQTT_SERVER_ADDR, MQTT_SERVER_PORT);
    ret = qcm_mqtt_client_open(g_mqtt_client_id, MQTT_SERVER_ADDR, MQTT_SERVER_PORT);
    return ret == QCM_MQTT_RES_OK ? 0 : -1;
}

static void mqtt_handle_event(mqtt_evt_t *evt)
{
    qcm_mqtt_common_resp_t *resp = (qcm_mqtt_common_resp_t *)evt->param;
    int ret;
    switch (evt->event_id)
    {
    case QCM_MQTT_CLIENT_OPEN_EVENT:
        if (resp->result == QCM_MQTT_RES_OK)
        {
            ret = qcm_mqtt_client_connect(g_mqtt_client_id,
                MQTT_CLIENT_NAME, (int)qosa_strlen(MQTT_CLIENT_NAME),
                MQTT_USERNAME, (int)qosa_strlen(MQTT_USERNAME),
                MQTT_PASSWORD, (int)qosa_strlen(MQTT_PASSWORD));
            if (ret != QCM_MQTT_RES_OK)
                QLOGE("[emqx-humiture] client_connect failed: 0x%x", ret);
        }
        else
        {
            QLOGE("[emqx-humiture] TCP/TLS open failed: 0x%x", resp->result);
        }
        break;
    case QCM_MQTT_CLIENT_CONNECT_EVENT:
        if (resp->result == QCM_MQTT_RES_OK && resp->pocotrol_code == 0)
        {
            qcm_mqtt_sub_config_t sub = {0};
            qcm_mqtt_sub_topic_t topics[1] = {0};
            sub.msg_id = g_mqtt_msg_id++;
            topics[0].topic = (qcm_mqtt_data_t){MQTT_CONTROL_TOPIC, qosa_strlen(MQTT_CONTROL_TOPIC)};
            topics[0].qos = MQTT_DEFAULT_QOS;
            sub.topics = topics;
            sub.topic_cnt = 1;
            ret = qcm_mqtt_client_subscribe(g_mqtt_client_id, &sub);
            if (ret != QCM_MQTT_RES_OK)
                QLOGE("[emqx-humiture] subscribe failed: 0x%x", ret);
        }
        else
        {
            QLOGE("[emqx-humiture] MQTT CONNECT failed: 0x%x code=%d", resp->result, resp->pocotrol_code);
        }
        break;
    case QCM_MQTT_CLIENT_SUBACK_EVENT:
        if (resp->result == QCM_MQTT_RES_OK)
            QLOGI("[emqx-humiture] subscribed to %s", MQTT_CONTROL_TOPIC);
        else
            QLOGE("[emqx-humiture] subscribe rejected: 0x%x", resp->result);
        break;
    case QCM_MQTT_CLIENT_NEW_MESSAGE_EVENT:
        if (resp->result == QCM_MQTT_RES_OK && resp->data != QOSA_NULL)
        {
            qcm_mqtt_new_msg_notify_t *notification = (qcm_mqtt_new_msg_notify_t *)resp->data;
            qcm_mqtt_recv_pub_t message = {0};
            ret = qcm_mqtt_client_read_subcribe_message(resp->client_id, notification->store_id, &message);
            if (ret == QCM_MQTT_RES_OK)
            {
                if (message.topic.data_ptr != QOSA_NULL &&
                    (message.topic.data_len == sizeof(MQTT_CONTROL_TOPIC) - 1 ||
                     (message.topic.data_len == sizeof(MQTT_CONTROL_TOPIC) &&
                      message.topic.data_ptr[sizeof(MQTT_CONTROL_TOPIC) - 1] == '\0')) &&
                    memcmp(message.topic.data_ptr, MQTT_CONTROL_TOPIC, sizeof(MQTT_CONTROL_TOPIC) - 1) == 0 &&
                    message.payload.data_ptr != QOSA_NULL && message.payload.data_len > 0)
                {
                    size_t length = message.payload.data_len;
                    if (length > HUMITURE_LABEL_TEXT_MAX_LEN)
                        length = HUMITURE_LABEL_TEXT_MAX_LEN;
                    char label[HUMITURE_LABEL_TEXT_MAX_LEN + 1];
                    memcpy(label, message.payload.data_ptr, length);
                    label[length] = '\0';
                    humiture_demo_submit_label(label);
                }
                qosa_free(message.topic.data_ptr);
                qosa_free(message.payload.data_ptr);
            }
        }
        break;
    case QCM_MQTT_CLIENT_CLOSE_EVENT:
    case QCM_MQTT_CLIENT_DISCONNECT_EVENT:
        QLOGW("[emqx-humiture] MQTT connection closed");
        break;
    default:
        break;
    }
    mqtt_free_event(evt->event_id, resp);
}

static void mqtt_task(void *ctx)
{
    mqtt_evt_t evt;
    QOSA_UNUSED(ctx);
    qosa_task_sleep_ms(3000);
    if (mqtt_start() != 0)
    {
        QLOGE("[emqx-humiture] MQTT start failed");
        for (;;)
            qosa_task_sleep_ms(1000);
    }
    while (1)
    {
        if (qosa_msgq_wait(g_mqtt_msgq, (qosa_uint8_t *)&evt, sizeof(evt), MQTT_QUEUE_WAIT_MS) == QOSA_OK)
            mqtt_handle_event(&evt);
    }
}

void unir_humiture_mqtt_init(void)
{
    qosa_task_t mqtt_task_handle = QOSA_NULL;
    int err = qosa_task_create(&mqtt_task_handle, MQTT_TASK_STACK_SIZE,
                               QOSA_PRIORITY_NORMAL, "humiture_mqtt",
                               mqtt_task, QOSA_NULL);
    if (err != QOSA_OK)
        QLOGE("[emqx-humiture] task create failed");
}

UNIRTOS_APP_EXPORT(710, "unir_humiture_mqtt", unir_humiture_mqtt_init);
