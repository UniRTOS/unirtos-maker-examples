#include "qosa_def.h"
#include "qosa_log.h"
#include "qosa_sys.h"
#include "qosa_rtc.h"
#include "qosa_network.h"
#include "qosa_datacall.h"
#include "qcm_gnss_api.h"
#include "qcm_mqtt.h"
#include "qosa_lpm.h"
#include "unirtos_app_init_registry.h"

#include "locator_demo.h"

#define QOS_LOG_TAG LOG_TAG_DEMO

#define LOCATOR_SIM_ID               0
#define LOCATOR_PDP_CID              1
#define LOCATOR_TASK_STACK_SIZE      (4 * 1024)
#define LOCATOR_TASK_PRIORITY        QOSA_PRIORITY_NORMAL
#define LOCATOR_LOCATE_INTERVAL_MS   (3 * 60 * 1000)
#define LOCATOR_FIX_TIMEOUT_MS       90000
#define LOCATOR_FIX_POLL_MS          1000
#define LOCATOR_NET_WAIT_TIMEOUT_MS  30000
#define LOCATOR_NET_WAIT_STEP_MS     2000
#define LOCATOR_CLOUD_WAIT_TIMEOUT_MS 10000

/* ----------------------- Cloud report config ----------------------- */
#define LOCATOR_CLOUD_HOST            "8.136.53.100"
#define LOCATOR_CLOUD_PORT            1883
#define LOCATOR_CLOUD_CLIENT_ID       "<设备ID>"
#define LOCATOR_CLOUD_USERNAME        "<设备账号>"
#define LOCATOR_CLOUD_PASSWORD        "<设备密码>"
#define LOCATOR_CLOUD_TOPIC           "gnss/location/<设备ID>"

static qosa_task_t g_locator_task = QOSA_NULL;

static qosa_uint8_t          g_cloud_client_id = 0;
static volatile qosa_bool_t  g_cloud_connected = QOSA_FALSE;
static volatile qosa_bool_t  g_gnss_running = QOSA_FALSE;
static qosa_handle           g_lpm_vote = QOSA_NULL;

/*
 * MQTT 事件回调?
 * - OPEN 成功后发?CONNECT
 * - CONNECT 成功后置?g_cloud_connected
 * - DISCONNECT/CLOSE 时清除连接状?
 * - PUBLISH 同时记录成功/失败，方便调试链?
 */
static void locator_cloud_mqtt_event_cb(qcm_mqtt_client_event_e event_id, void *evt_param, void *user_param)
{
    qcm_mqtt_common_resp_t *resp = (qcm_mqtt_common_resp_t *)evt_param;
    QOSA_UNUSED(user_param);

    switch (event_id)
    {
        case QCM_MQTT_CLIENT_OPEN_EVENT:
            if ((resp != QOSA_NULL) && (resp->result == QCM_MQTT_RES_OK))
            {
                QLOGI("[locator_demo_log] [CLOUD] mqtt open ok");
                qcm_mqtt_client_connect(g_cloud_client_id,
                                        LOCATOR_CLOUD_CLIENT_ID,
                                        (int)qosa_strlen(LOCATOR_CLOUD_CLIENT_ID),
                                        LOCATOR_CLOUD_USERNAME,
                                        (int)qosa_strlen(LOCATOR_CLOUD_USERNAME),
                                        LOCATOR_CLOUD_PASSWORD,
                                        (int)qosa_strlen(LOCATOR_CLOUD_PASSWORD));
            }
            else
            {
                QLOGE("[locator_demo_log] [CLOUD] mqtt open failed, result=%d", resp ? resp->result : -1);
            }
            break;

        case QCM_MQTT_CLIENT_CONNECT_EVENT:
            if ((resp != QOSA_NULL) && (resp->result == QCM_MQTT_RES_OK))
            {
                g_cloud_connected = QOSA_TRUE;
                QLOGI("[locator_demo_log] [CLOUD] mqtt connect ok");
            }
            else
            {
                QLOGE("[locator_demo_log] [CLOUD] mqtt connect failed, result=%d code=%d", resp ? resp->result : -1, resp ? resp->pocotrol_code : -1);
            }
            break;

        case QCM_MQTT_CLIENT_CLOSE_EVENT:
        case QCM_MQTT_CLIENT_DISCONNECT_EVENT:
            g_cloud_connected = QOSA_FALSE;
            QLOGW("[locator_demo_log] [CLOUD] mqtt disconnected");
            break;

        case QCM_MQTT_CLIENT_PUBLISH_EVENT:
            if ((resp == QOSA_NULL) || (resp->result != QCM_MQTT_RES_OK))
            {
                QLOGE("[locator_demo_log] [CLOUD] publish failed, result=%d", resp ? resp->result : -1);
            }
            else
            {
                QLOGI("[locator_demo_log] [CLOUD] publish ok");
            }
            break;

        default:
            break;
    }
}

/*
 * 网络就绪等待?
 * 在真正建立 MQTT 链接前，先确保模组已经完成注册，数据承载就绪。
 * 这样上电后如果网络不通，日志会明确停在“网络没准备好”而不是模糊地卡在云连接。
 */
static int locator_wait_network_ready(void)
{
    int elapsed_ms = 0;
    qosa_uint8_t cs_status = QOSA_NW_NOT_REG;
    qosa_uint8_t ps_status = QOSA_NW_NOT_REG;

    QLOGI("[locator_demo_log] [NET] waiting for network registration...");
    while (elapsed_ms < LOCATOR_NET_WAIT_TIMEOUT_MS)
    {
        QLOGI("[locator_demo_log] [NET] before reg_status query, elapsed=%dms", elapsed_ms);
        qosa_nw_err_e nw_ret = qosa_nw_get_reg_status(LOCATOR_SIM_ID, &cs_status, &ps_status);
        QLOGI("[locator_demo_log] [NET] after reg_status query, nw_ret=%d cs=%u ps=%u", nw_ret, cs_status, ps_status);

        QLOGI("[locator_demo_log] [NET] before pdp_status query, sim=%d pdp=%d", LOCATOR_SIM_ID, LOCATOR_PDP_CID);
        qosa_bool_t pdp_active = qosa_datacall_get_pdp_status(LOCATOR_SIM_ID, LOCATOR_PDP_CID);
        QLOGI("[locator_demo_log] [NET] after pdp_status query, pdp_active=%d", pdp_active);

        if ((nw_ret == QOSA_NW_ERR_OK) && (QOSA_NW_ATTACHED(ps_status) == QOSA_TRUE) && (pdp_active == QOSA_TRUE))
        {
            QLOGI("[locator_demo_log] [NET] ready: cs=%u ps=%u pdp=%d", cs_status, ps_status, pdp_active);
            return QOSA_OK;
        }

        QLOGI("[locator_demo_log] [NET] waiting ... elapsed=%dms nw_ret=%d cs=%u ps=%u pdp=%d",
              elapsed_ms,
              nw_ret,
              cs_status,
              ps_status,
              pdp_active);

        qosa_task_sleep_ms(LOCATOR_NET_WAIT_STEP_MS);
        elapsed_ms += LOCATOR_NET_WAIT_STEP_MS;
    }

    QLOGE("[locator_demo_log] [NET] network registration timeout after %dms, last cs=%u ps=%u",
          LOCATOR_NET_WAIT_TIMEOUT_MS,
          cs_status,
          ps_status);
    return QOSA_ERROR_GENERAL;
}

/*
 * 云连接初始化流程?
 * 1) 确认网络已就绪
 * 2) 创建 MQTT client 句柄
 * 3) 读取默认配置并按本项目参数覆盖
 * 4) 初始化 client 并注册事件回调
 * 5) 发起 open 连接到 Broker（后续在回调中 CONNECT）
 */
static int locator_cloud_init_and_connect(void)
{
    qcm_mqtt_eercode_e ret = QCM_MQTT_RES_OK;
    qcm_mqtt_config_t  cfg = {0};

    g_cloud_client_id = qcm_mqtt_client_create();
    if (g_cloud_client_id == 0)
    {
        QLOGE("[locator_demo_log] [CLOUD] create mqtt client failed");
        return QOSA_ERROR_GENERAL;
    }
    QLOGI("[locator_demo_log] [CLOUD] create mqtt client ok, client_id=%u", g_cloud_client_id);

    ret = qcm_mqtt_client_default_config(&cfg);
    if (ret != QCM_MQTT_RES_OK)
    {
        QLOGE("[locator_demo_log] [CLOUD] mqtt default config failed, ret=%d", ret);
        return ret;
    }
    QLOGI("[locator_demo_log] [CLOUD] mqtt default config ok");

    cfg.version = QCM_MQTT_VERSION_V3_1_1;
    cfg.sim_id = LOCATOR_SIM_ID;
    cfg.pdp_cid = LOCATOR_PDP_CID;
    cfg.kalive_time = 300;
    cfg.clean_session = QOSA_TRUE;

    ret = qcm_mqtt_client_init(g_cloud_client_id, &cfg, locator_cloud_mqtt_event_cb, QOSA_NULL);
    if (ret != QCM_MQTT_RES_OK)
    {
        QLOGE("[locator_demo_log] [CLOUD] mqtt init failed, ret=%d", ret);
        return ret;
    }
    QLOGI("[locator_demo_log] [CLOUD] mqtt init ok");

    ret = qcm_mqtt_client_open(g_cloud_client_id, (char *)LOCATOR_CLOUD_HOST, LOCATOR_CLOUD_PORT);
    if (ret != QCM_MQTT_RES_OK)
    {
        QLOGE("[locator_demo_log] [CLOUD] mqtt open request failed, ret=%d", ret);
        return ret;
    }
    QLOGI("[locator_demo_log] [CLOUD] mqtt open request ok");

    return QOSA_OK;
}

/*
 * 上报单条定位数据
 * 仅在「定位有效+ 云已连接」时上报，payload 格式为
 * {"lng":...,"lat":...,"speed":...,"alt":...,"ts":...}
 */
/* Format double as fixed-point text with integer math only (embedded snprintf may not support %f). */
static void locator_fmt_fixed(char *buf, qosa_size_t size, double v, int decimals)
{
    int neg = (v < 0) ? 1 : 0;
    int scale = (decimals == 6) ? 1000000 : 100;
    int scaled;

    if (neg)
    {
        v = -v;
    }
    scaled = (int)(v * scale + 0.5);

    if (decimals == 6)
    {
        qosa_snprintf(buf, size, "%s%d.%06d", neg ? "-" : "", scaled / scale, scaled % scale);
    }
    else
    {
        qosa_snprintf(buf, size, "%s%d.%02d", neg ? "-" : "", scaled / scale, scaled % scale);
    }
}

static void locator_cloud_publish_point(double lng, double lat, double speed, double alt)
{
    char                  lng_s[20] = {0};
    char                  lat_s[20] = {0};
    char                  spd_s[20] = {0};
    char                  alt_s[20] = {0};
    char                  payload[256] = {0};
    qcm_mqtt_pub_config_t pub_cfg = {0};
    static int            msg_id = 1;
    qosa_uint32_t         ts = (qosa_uint32_t)qosa_get_system_time_seconds();

    if (g_cloud_connected == QOSA_FALSE)
    {
        QLOGW("[locator_demo_log] [CLOUD] mqtt not connected, skip publish");
        return;
    }

    locator_fmt_fixed(lng_s, sizeof(lng_s), lng, 6);
    locator_fmt_fixed(lat_s, sizeof(lat_s), lat, 6);
    locator_fmt_fixed(spd_s, sizeof(spd_s), speed, 2);
    locator_fmt_fixed(alt_s, sizeof(alt_s), alt, 2);

    qosa_snprintf(payload,
                  sizeof(payload),
                  "{\"lng\":%s,\"lat\":%s,\"speed\":%s,\"alt\":%s,\"ts\":%u}",
                  lng_s,
                  lat_s,
                  spd_s,
                  alt_s,
                  ts);
    QLOGI("[locator_demo_log] [CLOUD] topic=%s payload=%s", LOCATOR_CLOUD_TOPIC, payload);

    pub_cfg.msg_id = msg_id++;
    pub_cfg.qos = QCM_MQTT_AT_MOST_ONCE_DELIVERY;
    pub_cfg.retain = QOSA_FALSE;
    pub_cfg.topic.data_ptr = LOCATOR_CLOUD_TOPIC;
    pub_cfg.topic.data_len = (qosa_uint32_t)qosa_strlen(LOCATOR_CLOUD_TOPIC);
    pub_cfg.payload.data_ptr = payload;
    pub_cfg.payload.data_len = (qosa_uint32_t)qosa_strlen(payload);

    if (qcm_mqtt_client_publish(g_cloud_client_id, &pub_cfg) != QCM_MQTT_RES_OK)
    {
        QLOGE("[locator_demo_log] [CLOUD] publish request failed");
    }
    else
    {
        QLOGI("[locator_demo_log] [CLOUD] publish request ok, msg_id=%d", pub_cfg.msg_id);
    }
}

/* GNSS 异步状态回调：用于观察定位模块启动/失锁等状态变化 */
static void locator_gnss_notify_cb(qcm_gnss_notify_e notify, qcm_gnss_err_e error_code)
{
    QLOGI("[locator_demo_log] [GNSS] notify=%d, err=%d", notify, error_code);

    if (notify == QCM_GNSS_NOTIFY_FIX_ACQUIRED)
    {
        QLOGI("[locator_demo_log] [GNSS] fix acquired");
    }
    else if (notify == QCM_GNSS_NOTIFY_FIX_LOST)
    {
        QLOGW("[locator_demo_log] [GNSS] fix lost");
    }
}

/* NMEA 回调：仅打印 RMC 语句，避免日志过多 */
static void locator_gnss_nmea_cb(const char *nmea, int nmea_len)
{
    if ((nmea == QOSA_NULL) || (nmea_len <= 0))
    {
        return;
    }

    if ((nmea_len > 6) && (nmea[0] == '$') && (nmea[3] == 'R') && (nmea[4] == 'M') && (nmea[5] == 'C'))
    {
        QLOGI("[locator_demo_log] [GNSS] %s", nmea);
    }
}

/* 实时定位初始化链路：init -> 配置 -> start */
static int locator_gnss_prepare_and_start(void)
{
    qcm_gnss_err_e ret = QCM_GNSS_ERR_OK;
    qcm_gnss_cfg_t cfg = {0};

    ret = qcm_gnss_init(locator_gnss_notify_cb, locator_gnss_nmea_cb);
    if (ret != QCM_GNSS_ERR_OK)
    {
        QLOGE("[locator_demo_log] [GNSS] init failed, err=%d", ret);
        return ret;
    }
    QLOGI("[locator_demo_log] [GNSS] init ok");

    ret = qcm_gnss_get_cfg(&cfg);
    if (ret != QCM_GNSS_ERR_OK)
    {
        QLOGW("[locator_demo_log] [GNSS] get cfg failed, use zero cfg, err=%d", ret);
    }
    else
    {
        QLOGI("[locator_demo_log] [GNSS] get cfg ok");
    }

    /* fix_count=0 表示持续定位，适合定位器场景 */
    cfg.fix_count = 0;
    cfg.simid = LOCATOR_SIM_ID;
    cfg.pdpcid = LOCATOR_PDP_CID;
    cfg.multi_constel = QCM_MULTI_GP_GB_GA_GL;
    cfg.reset_mode = QCM_GNSS_RESET_HOT;

    /* 打开常用语句，便于定位结果解析和诊断 */
    cfg.constel_nmea[QCM_CONSTEL_MULTISYS][QCM_NMEA_RMC] = QOSA_TRUE;
    cfg.constel_nmea[QCM_CONSTEL_MULTISYS][QCM_NMEA_GGA] = QOSA_TRUE;
    cfg.constel_nmea[QCM_CONSTEL_MULTISYS][QCM_NMEA_GSA] = QOSA_TRUE;

    ret = qcm_gnss_set_cfg(&cfg);
    if (ret != QCM_GNSS_ERR_OK)
    {
        QLOGE("[locator_demo_log] [GNSS] set cfg failed, err=%d", ret);
        return ret;
    }
    QLOGI("[locator_demo_log] [GNSS] set cfg ok");

    ret = qcm_gnss_start();
    if (ret != QCM_GNSS_ERR_OK)
    {
        QLOGE("[locator_demo_log] [GNSS] start failed, err=%d", ret);
        return ret;
    }

    QLOGI("[locator_demo_log] [GNSS] start requested");
    g_gnss_running = QOSA_TRUE;
    return QOSA_OK;
}

/*
 * 单次定位采样?
 * - 同步读取当前位置
 * - 有效定位时打印关键字?
 * - 调用 MQTT 上报
 */
/* SDK returns lat/lon in NMEA ddmm.mmmm format; convert to signed decimal degrees. */
static double locator_nmea_to_deg(double v, unsigned char cardinal)
{
    int    deg = (int)(v / 100.0);
    double d   = (double)deg + (v - (double)deg * 100.0) / 60.0;

    return (cardinal == 'S' || cardinal == 'W') ? -d : d;
}

/* Poll until GNSS reports a valid fix or timeout, then publish once. */
static void locator_report_location_once(void)
{
    qcm_gnss_err_e      ret = QCM_GNSS_ERR_OK;
    qcm_gnss_location_t loc = {0};
    int                 waited_ms = 0;

    while (waited_ms < LOCATOR_FIX_TIMEOUT_MS)
    {
        ret = qcm_gnss_get_location(&loc);
        if ((ret == QCM_GNSS_ERR_OK) && (loc.valid == 1))
        {
            break;
        }
        qosa_task_sleep_ms(LOCATOR_FIX_POLL_MS);
        waited_ms += LOCATOR_FIX_POLL_MS;
    }

    if ((ret == QCM_GNSS_ERR_OK) && (loc.valid == 1))
    {
        QLOGI("[locator_demo_log] [LOC] fix ok after %dms, sat=%d cloud_connected=%d",
              waited_ms,
              loc.satellites_tracked,
              g_cloud_connected);
        locator_cloud_publish_point(locator_nmea_to_deg(loc.longitude, loc.longitude_cardinal),
                                    locator_nmea_to_deg(loc.latitude, loc.latitude_cardinal),
                                    loc.speed, loc.altitude);
    }
    else
    {
        QLOGW("[locator_demo_log] [LOC] no fix within %dms, skip publish, err=%d valid=%d sat=%d navmode=%d",
              LOCATOR_FIX_TIMEOUT_MS,
              ret,
              loc.valid,
              loc.satellites_tracked,
              loc.navmode);
    }
}

/* Reopen MQTT if the link was dropped while idle (QoS0 publish would otherwise be skipped). */
static void locator_cloud_ensure_connected(void)
{
    int wait_ms = 0;

    if ((g_cloud_connected == QOSA_TRUE) || (g_cloud_client_id == 0))
    {
        return;
    }

    QLOGW("[locator_demo_log] [CLOUD] mqtt disconnected, reopen");
    if (qcm_mqtt_client_open(g_cloud_client_id, (char *)LOCATOR_CLOUD_HOST, LOCATOR_CLOUD_PORT) != QCM_MQTT_RES_OK)
    {
        QLOGE("[locator_demo_log] [CLOUD] mqtt reopen request failed");
        return;
    }

    while ((g_cloud_connected == QOSA_FALSE) && (wait_ms < LOCATOR_CLOUD_WAIT_TIMEOUT_MS))
    {
        qosa_task_sleep_ms(200);
        wait_ms += 200;
    }
    QLOGI("[locator_demo_log] [CLOUD] reopen done, connected=%d wait=%dms", g_cloud_connected, wait_ms);
}

/* Low power: allow system sleep; the vote is released while locating/reporting. */
static void locator_lpm_init(void)
{
    qosa_lpm_config_t lpm = {0};
    qosa_lpm_error_e  ret;

    qosa_lpm_config_get(&lpm);
    lpm.lpm_mode = QOSA_LPM_MODE_ENABLE;
    ret = qosa_lpm_config_set(&lpm);
    QLOGI("[locator_demo_log] [LPM] enable sleep ret=%d", ret);

    ret = qosa_lpm_app_vote_new_handle("locator", &g_lpm_vote);
    if (ret != QOSA_LPM_ERR_OK)
    {
        g_lpm_vote = QOSA_NULL;
        QLOGE("[locator_demo_log] [LPM] create vote handle failed, ret=%d", ret);
    }
}

static void locator_lpm_allow_sleep(qosa_bool_t allow)
{
    if (g_lpm_vote == QOSA_NULL)
    {
        return;
    }

    if (allow == QOSA_TRUE)
    {
        qosa_lpm_app_vote_enable(g_lpm_vote);
    }
    else
    {
        qosa_lpm_app_vote_disable(g_lpm_vote);
    }
}

/*
 * 主任务：
 * - 启动 GNSS
 * - 建立 MQTT 连接
 * - 周期执行定位采样与上报
 */
static void locator_task(void *arg)
{
    int ret = 0;
    QOSA_UNUSED(arg);

    QLOGI("[locator_demo_log] [APP] locator_task enter");

    QLOGI("[locator_demo_log] [APP] before gnss_prepare_and_start");
    ret = locator_gnss_prepare_and_start();
    QLOGI("[locator_demo_log] [APP] after gnss_prepare_and_start ret=%d", ret);
    if (ret != QOSA_OK)
    {
        QLOGE("[locator_demo_log] [APP] locator gnss start failed, ret=%d", ret);
    }
    else
    {
        QLOGI("[locator_demo_log] [APP] locator gnss start ok");
    }

    QLOGI("[locator_demo_log] [APP] before wait_network_ready");
    ret = locator_wait_network_ready();
    QLOGI("[locator_demo_log] [APP] network ready check ret=%d", ret);
    if (ret != QOSA_OK)
    {
        QLOGE("[locator_demo_log] [APP] network not ready, stop cloud connect, ret=%d", ret);
        return;
    }

    QLOGI("[locator_demo_log] [APP] before cloud_init_and_connect");
    ret = locator_cloud_init_and_connect();
    QLOGI("[locator_demo_log] [APP] after cloud_init_and_connect ret=%d", ret);
    if (ret != QOSA_OK)
    {
        QLOGE("[locator_demo_log] [APP] cloud init failed, ret=%d", ret);
    }
    else
    {
        QLOGI("[locator_demo_log] [APP] cloud init ok");
    }

    /* MQTT open/connect is asynchronous: wait for connect ok so the first sample is not lost. */
    {
        int wait_ms = 0;
        while ((g_cloud_connected == QOSA_FALSE) && (wait_ms < LOCATOR_CLOUD_WAIT_TIMEOUT_MS))
        {
            qosa_task_sleep_ms(200);
            wait_ms += 200;
        }
        QLOGI("[locator_demo_log] [APP] wait cloud connected done, connected=%d wait=%dms", g_cloud_connected, wait_ms);
    }

    locator_lpm_init();

    /* Every cycle: wake -> start GNSS -> wait fix -> publish -> stop GNSS -> sleep until next cycle. */
    while (1)
    {
        qosa_uint32_t t0 = (qosa_uint32_t)qosa_get_system_time_seconds();
        int           sleep_ms;

        QLOGI("[locator_demo_log] [APP] loop tick");
        locator_lpm_allow_sleep(QOSA_FALSE);

        if (g_gnss_running == QOSA_FALSE)
        {
            if (qcm_gnss_start() == QCM_GNSS_ERR_OK)
            {
                g_gnss_running = QOSA_TRUE;
                QLOGI("[locator_demo_log] [GNSS] start requested");
            }
            else
            {
                QLOGE("[locator_demo_log] [GNSS] start failed");
            }
        }

        locator_cloud_ensure_connected();
        locator_report_location_once();

        if (g_gnss_running == QOSA_TRUE)
        {
            qcm_gnss_stop();
            g_gnss_running = QOSA_FALSE;
            QLOGI("[locator_demo_log] [GNSS] stop requested, enter low power");
        }
        locator_lpm_allow_sleep(QOSA_TRUE);

        sleep_ms = LOCATOR_LOCATE_INTERVAL_MS - (int)(((qosa_uint32_t)qosa_get_system_time_seconds() - t0) * 1000);
        if (sleep_ms < 1000)
        {
            sleep_ms = 1000;
        }
        else if (sleep_ms > LOCATOR_LOCATE_INTERVAL_MS)
        {
            sleep_ms = LOCATOR_LOCATE_INTERVAL_MS;
        }
        qosa_task_sleep_ms(sleep_ms);
    }
}

/* 应用入口：创建定位业务任务 */
void unir_locator_demo_init(void)
{
    int err = 0;

    err = qosa_task_create(&g_locator_task, LOCATOR_TASK_STACK_SIZE, LOCATOR_TASK_PRIORITY, "locator_demo", locator_task, QOSA_NULL);
    if (err != QOSA_OK)
    {
        QLOGE("[locator_demo_log] [APP] locator task create failed, err=%d", err);
    }
    else
    {
        QLOGI("[locator_demo_log] [APP] locator task create ok");
    }
}

UNIRTOS_APP_EXPORT(330, "locator_demo", unir_locator_demo_init);
