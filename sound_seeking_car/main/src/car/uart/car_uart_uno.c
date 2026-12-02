#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_uart.h"
#include "qosa_pinctrl.h"

#include <string.h>

#include "common/app_log.h"
#include "common/app_time.h"
#include "car_config.h"
#include "car/uart/car_uart_uno.h"

#define CAR_UNO_MSGQ_DEPTH      (8)
#define CAR_UNO_RX_POLL_MS      (1000) /*!< 兜底轮询周期，防止 RX 通知因队列满丢失后接收停滞 */
#define CAR_UNO_RX_CHUNK        (64)
#define CAR_UNO_RX_LINE_MAX     (96)
#if (CAR_CFG_UNO_ACK_ENABLE != 0)
#define CAR_UNO_ACK_PREFIX      "CMD:" /*!< UNO 确认行格式：CMD:<命令字节> */
#endif

typedef enum
{
    CAR_UNO_Q_TX = 0, /*!< 发送请求 */
    CAR_UNO_Q_RX,     /*!< 接收通知（来自 UART 回调） */
} car_uno_q_kind_e;

typedef struct
{
    car_uno_q_kind_e kind;
    qosa_uint8_t     len;
    qosa_uint8_t     need_ack;
    qosa_uint32_t    command_id;
    car_uno_result_cb_t callback;
    qosa_uint8_t     data[CAR_CFG_UNO_TX_MAX];
} car_uno_q_item_t;

typedef struct
{
    qosa_msgq_t          msgq;
    qosa_bool_t          ready;
    volatile qosa_bool_t rx_pending; /*!< 已有 RX 通知在队列中，避免 RX 洪泛挤占 TX 队列 */
    char                 line[CAR_UNO_RX_LINE_MAX];
    qosa_uint32_t        line_len;
    qosa_uint8_t         ack_byte;     /*!< 等待确认的命令字节，0 表示无 */
    qosa_uint8_t         ack_retries;
    qosa_uint32_t        ack_deadline; /*!< 确认截止时刻（ms） */
    qosa_uint32_t        ack_command_id;
    car_uno_result_cb_t  ack_callback;
} car_uno_ctx_t;

static car_uno_ctx_t g_uno_ctx = {0};

#if (CAR_CFG_UNO_ACK_ENABLE != 0)
/**
 * @brief 结束当前回执等待，并回调结果。
 *
 * 结束时清空等待状态，避免后续帧误配到已结束的命令上。
 *
 * @param[in] result 本次等待的结果。
 * @return void
 */
static void car_uno_finish_ack(car_uno_result_e result)
{
    car_uno_result_cb_t callback = g_uno_ctx.ack_callback;
    qosa_uint32_t command_id = g_uno_ctx.ack_command_id;
    g_uno_ctx.ack_byte = 0;
    g_uno_ctx.ack_callback = QOSA_NULL;
    if (callback != QOSA_NULL)
    {
        callback(command_id, result, app_now_ms());
    }
}

/**
 * @brief 开始为某个命令字节等待回执。
 *
 * @param[in] byte 等待确认的命令字节。
 * @return void
 */
static void car_uno_arm_ack(qosa_uint8_t byte)
{
    g_uno_ctx.ack_byte = byte;
    g_uno_ctx.ack_retries = 0;
    g_uno_ctx.ack_deadline = app_now_ms() + CAR_CFG_ACK_TIMEOUT_MS;
}
#endif

/* CAR_CFG_UNO_ACK_ENABLE 为 0 时整体停用：函数留空，接收到的行只打印日志。 */
/**
 * @brief 检查一行接收数据是否为期望的回执，命中则上报确认。
 *
 * 支持两种格式："CMD:<字节>" 与加速后的 "SPD:<速度>"（速度需为 0~100 且为 10 的倍数）。
 *
 * @return void
 */
static void car_uno_check_ack_line(void)
{
#if (CAR_CFG_UNO_ACK_ENABLE != 0)
    const qosa_uint32_t plen = (qosa_uint32_t)(sizeof(CAR_UNO_ACK_PREFIX) - 1);
    qosa_bool_t confirmed = QOSA_FALSE;
    if (g_uno_ctx.ack_byte == 0)
    {
        return;
    }
    if ((g_uno_ctx.line_len == plen + 1) &&
        (memcmp(g_uno_ctx.line, CAR_UNO_ACK_PREFIX, plen) == 0) &&
        ((qosa_uint8_t)g_uno_ctx.line[plen] == g_uno_ctx.ack_byte))
    {
        confirmed = QOSA_TRUE;
    }
    if (((g_uno_ctx.ack_byte == '+') || (g_uno_ctx.ack_byte == '-')) &&
        (g_uno_ctx.line_len >= 5) && (g_uno_ctx.line_len <= 7) &&
        (memcmp(g_uno_ctx.line, "SPD:", 4) == 0))
    {
        unsigned int speed = 0;
        confirmed = QOSA_TRUE;
        for (qosa_uint32_t i = 4; i < g_uno_ctx.line_len; i++)
        {
            if ((g_uno_ctx.line[i] < '0') || (g_uno_ctx.line[i] > '9'))
            {
                confirmed = QOSA_FALSE;
                break;
            }
            speed = speed * 10 + (unsigned int)(g_uno_ctx.line[i] - '0');
        }
        if ((speed > 100) || ((speed % 10) != 0))
        {
            confirmed = QOSA_FALSE;
        }
    }
    if (confirmed == QOSA_TRUE)
    {
        APP_LOGI("[uno][ack] '%c' confirmed, retries=%d", (char)g_uno_ctx.ack_byte, (int)g_uno_ctx.ack_retries);
        car_uno_finish_ack(CAR_UNO_CONFIRMED);
    }
#endif
}

/**
 * @brief 回执超时检查：到期待则重发，重试耗尽则上报超时。
 *
 * 加减速等非幂等命令不重发，超时直接结束等待。
 *
 * @return void
 */
static void car_uno_ack_poll(void)
{
#if (CAR_CFG_UNO_ACK_ENABLE != 0)
    qosa_uint8_t byte = g_uno_ctx.ack_byte;
    if ((byte == 0) || ((qosa_int32_t)(app_now_ms() - g_uno_ctx.ack_deadline) < 0))
    {
        return;
    }
    if ((g_uno_ctx.ack_retries >= CAR_CFG_ACK_MAX_RETRY) || (byte == '+') || (byte == '-'))
    {
        APP_LOGW("[uno][ack] '%c' not confirmed after %d retries", (char)byte, (int)g_uno_ctx.ack_retries);
        car_uno_finish_ack(CAR_UNO_ACK_TIMEOUT);
        return;
    }
    g_uno_ctx.ack_retries++;
    g_uno_ctx.ack_deadline = app_now_ms() + CAR_CFG_ACK_TIMEOUT_MS;
    if (qosa_uart_write(CAR_CFG_UNO_UART_PORT, &byte, 1) != 1)
    {
        APP_LOGE("[uno][ack] '%c' retry write failed", (char)byte);
        car_uno_finish_ack(CAR_UNO_WRITE_FAILED);
        return;
    }
    APP_LOGW("[uno][ack] '%c' timeout, resend #%d", (char)byte, (int)g_uno_ctx.ack_retries);
#endif
}

/**
 * @brief 计算本任务下一次等待的超时时间。
 *
 * 有回执等待时按截止时刻精确唤醒，否则退化为较长的兜底轮询周期。
 *
 * @return qosa_uint32_t 等待时长（毫秒）。
 */
static qosa_uint32_t car_uno_wait_ms(void)
{
    qosa_int32_t remain = 0;

    if (g_uno_ctx.ack_byte == 0)
    {
        return CAR_UNO_RX_POLL_MS;
    }
    remain = (qosa_int32_t)(g_uno_ctx.ack_deadline - app_now_ms());
    if (remain <= 0)
    {
        return 1;
    }
    return (remain < CAR_UNO_RX_POLL_MS) ? (qosa_uint32_t)remain : CAR_UNO_RX_POLL_MS;
}

/* 回调中只投递通知，不做串口 I/O。 */
/**
 * @brief UART 接收中断回调：只投递通知，不做串口读写。
 *
 * 用 rx_pending 去重，避免 RX 洪泛挤占发送队列。
 *
 * @param[in] param 串口事件参数。
 * @return void
 */
static void car_uno_event_cb(qosa_uart_cb_param_t *param)
{
    car_uno_q_item_t item = {0};

    if ((param == QOSA_NULL) || (g_uno_ctx.msgq == QOSA_NULL))
    {
        return;
    }
    if ((param->event_id & QOSA_UART_EVENT_RX_INDICATE) == 0)
    {
        return;
    }

    if (g_uno_ctx.rx_pending == QOSA_TRUE)
    {
        return;
    }

    item.kind = CAR_UNO_Q_RX;
    g_uno_ctx.rx_pending = QOSA_TRUE;
    if (qosa_msgq_release(g_uno_ctx.msgq, sizeof(item), (qosa_uint8_t *)&item, QOSA_NO_WAIT) != QOSA_OK)
    {
        g_uno_ctx.rx_pending = QOSA_FALSE;
    }
}

/**
 * @brief 处理一行完整数据：打印并按需匹配回执。
 *
 * @return void
 */
static void car_uno_flush_line(void)
{
    if (g_uno_ctx.line_len == 0)
    {
        return;
    }
    g_uno_ctx.line[g_uno_ctx.line_len] = '\0';
    APP_LOGD("[uno][rx] %s", g_uno_ctx.line);
    car_uno_check_ack_line();
    g_uno_ctx.line_len = 0;
}

/**
 * @brief 逐字节组行，遇到换行符触发一次处理。
 *
 * @param[in] ch 收到的字节。
 * @return void
 */
static void car_uno_rx_byte(qosa_uint8_t ch)
{
    if (ch == '\r')
    {
        return;
    }
    if (ch == '\n')
    {
        car_uno_flush_line();
        return;
    }
    if (g_uno_ctx.line_len >= (CAR_UNO_RX_LINE_MAX - 1))
    {
        car_uno_flush_line();
    }
    g_uno_ctx.line[g_uno_ctx.line_len++] = (char)ch;
}

/**
 * @brief 排空串口接收缓冲，把数据送入组行逻辑。
 *
 * @return void
 */
static void car_uno_drain_rx(void)
{
    qosa_uint8_t buf[CAR_UNO_RX_CHUNK];
    int          n = 0;
    int          i = 0;

    while (1)
    {
        n = qosa_uart_read(CAR_CFG_UNO_UART_PORT, buf, sizeof(buf));
        if (n <= 0)
        {
            break;
        }
        for (i = 0; i < n; i++)
        {
            car_uno_rx_byte(buf[i]);
        }
        if (n < (int)sizeof(buf))
        {
            break;
        }
    }
}

/**
 * @brief 执行一次发送：写串口，必要时启动回执等待并上报 SENT。
 *
 * 新命令会取代尚未确认的旧命令。
 *
 * @param[in] item 待发送的队列项。
 * @return void
 */
static void car_uno_do_tx(const car_uno_q_item_t *item)
{
#if (CAR_CFG_UNO_ACK_ENABLE != 0)
    if (g_uno_ctx.ack_byte != 0)
    {
        car_uno_finish_ack(CAR_UNO_SUPERSEDED);
    }
#endif
    int ret = qosa_uart_write(CAR_CFG_UNO_UART_PORT, (unsigned char *)item->data, item->len);
    if (ret != (int)item->len)
    {
        APP_LOGE("[uno][tx] write ret=%d, expect %d", ret, (int)item->len);
        if (item->callback != QOSA_NULL)
        {
            item->callback(item->command_id, CAR_UNO_WRITE_FAILED, app_now_ms());
        }
        return;
    }
#if (CAR_CFG_UNO_ACK_ENABLE != 0)
    if (item->need_ack)
    {
        car_uno_arm_ack(item->data[0]);
        g_uno_ctx.ack_command_id = item->command_id;
        g_uno_ctx.ack_callback = item->callback;
    }
#endif
    if (item->callback != QOSA_NULL)
    {
        item->callback(item->command_id, CAR_UNO_SENT, app_now_ms());
    }
    APP_LOGI("[uno][tx] %d byte(s), first='%c'(0x%02x)", (int)item->len, (char)item->data[0], item->data[0]);
}

/**
 * @brief UNO 串口任务主循环：处理发送请求、排空接收、检查回执超时。
 *
 * @param[in] argv 未使用。
 * @return void
 */
static void car_uno_task(void *argv)
{
    car_uno_q_item_t item = {0};

    QOSA_UNUSED(argv);

    while (1)
    {
        qosa_memset(&item, 0, sizeof(item));
        if (qosa_msgq_wait(g_uno_ctx.msgq, (qosa_uint8_t *)&item, sizeof(item), car_uno_wait_ms()) != QOSA_OK)
        {
            car_uno_drain_rx();
            car_uno_ack_poll();
            continue;
        }

        if (item.kind == CAR_UNO_Q_TX)
        {
            car_uno_do_tx(&item);
        }
        else
        {
            /* 先清标志再读，读取期间新到的数据会重新投递通知。 */
            g_uno_ctx.rx_pending = QOSA_FALSE;
            car_uno_drain_rx();
        }
        car_uno_drain_rx();
        car_uno_ack_poll();
    }
}

/**
 * @brief 配置并打开 UART1：引脚复用、回调解注册、串口参数、用户数据模式。
 *
 * @return int 0 表示成功，-1 表示失败。
 */
static int car_uno_hw_open(void)
{
    qosa_uart_status_monitor_t monitor = {0};
    qosa_uart_config_t         cfg = {0};
    pinctrl_option_t           pin_opt = {0};
    qosa_uart_mode_e           mode = QOSA_UART_MODE_NORMAL;

    pin_opt.func = CAR_CFG_UNO_UART_PIN_FUNC;
    pin_opt.pull = QOSA_PIN_PULL_UP;
    pin_opt.driver = QOSA_PIN_DRIVE_LEVEL_0;
    if ((qosa_pinctrl_set_option(CAR_CFG_UNO_UART_TX_PIN, pin_opt) != 0) ||
        (qosa_pinctrl_set_option(CAR_CFG_UNO_UART_RX_PIN, pin_opt) != 0))
    {
        APP_LOGE("[uno][init] pin mux failed");
        return -1;
    }

    monitor.event_mask = QOSA_UART_EVENT_RX_INDICATE;
    monitor.callback = car_uno_event_cb;
    monitor.user_data = QOSA_NULL;
    if (qosa_uart_register_cb(CAR_CFG_UNO_UART_PORT, &monitor) != QOSA_UART_SUCCESS)
    {
        APP_LOGE("[uno][init] register cb failed");
        return -1;
    }

    cfg.baudrate = CAR_CFG_UNO_UART_BAUD;
    cfg.data_bit = QOSA_UART_DATABIT_8;
    cfg.stop_bit = QOSA_UART_STOP_1;
    cfg.parity_bit = QOSA_UART_PARITY_NONE;
    cfg.flow_ctrl = QOSA_FC_NONE;
    if (qosa_uart_ioctl(CAR_CFG_UNO_UART_PORT, QOSA_UART_IOCTL_SET_DCB_CFG, (void *)&cfg) != QOSA_UART_SUCCESS)
    {
        APP_LOGE("[uno][init] set dcb failed");
        return -1;
    }

    if (qosa_uart_open(CAR_CFG_UNO_UART_PORT) != QOSA_UART_SUCCESS)
    {
        APP_LOGE("[uno][init] open failed");
        return -1;
    }

    /* EIGEN 平台主串口可能处于 AT 模式，显式切到用户数据模式。 */
    if (qosa_uart_ioctl(CAR_CFG_UNO_UART_PORT, QOSA_UART_IOCTL_SET_CCIO_MODE, (void *)&mode) != QOSA_UART_SUCCESS)
    {
        APP_LOGW("[uno][init] set normal mode failed, continue");
    }

    return 0;
}

/**
 * @brief 初始化 UART1 并启动收发任务。
 *
 * 详见头文件说明。
 *
 * @return int 0 表示成功，-1 表示失败。
 */
int car_uno_uart_init(void)
{
    qosa_task_t task = QOSA_NULL;

    if (g_uno_ctx.msgq != QOSA_NULL)
    {
        return 0;
    }

    if (qosa_msgq_create(&g_uno_ctx.msgq, sizeof(car_uno_q_item_t), CAR_UNO_MSGQ_DEPTH) != QOSA_OK)
    {
        APP_LOGE("[uno][init] msgq create failed");
        return -1;
    }

    if (car_uno_hw_open() != 0)
    {
        goto fail;
    }

    if (qosa_task_create(&task, CAR_CFG_UNO_TASK_STACK, CAR_CFG_UNO_TASK_PRIO, "car_uno", car_uno_task, QOSA_NULL) !=
        QOSA_OK)
    {
        APP_LOGE("[uno][init] task create failed");
        (void)qosa_uart_close(CAR_CFG_UNO_UART_PORT);
        goto fail;
    }

    g_uno_ctx.ready = QOSA_TRUE;
    APP_LOGI("[uno][init] UART1 ready, tx=pin%d rx=pin%d baud=%d, ack_check=%s", CAR_CFG_UNO_UART_TX_PIN,
             CAR_CFG_UNO_UART_RX_PIN, (int)CAR_CFG_UNO_UART_BAUD,
             (CAR_CFG_UNO_ACK_ENABLE != 0) ? "on (no retry until timeout)" : "off (fire and forget)");
    return 0;

fail:
    (void)qosa_uart_register_cb(CAR_CFG_UNO_UART_PORT, QOSA_NULL);
    (void)qosa_msgq_delete(g_uno_ctx.msgq);
    g_uno_ctx.msgq = QOSA_NULL;
    return -1;
}

/**
 * @brief 把一条数据拷贝入发送队列（非阻塞）。
 *
 * @param[in] data       待发送数据。
 * @param[in] len        字节数，1 ~ CAR_CFG_UNO_TX_MAX。
 * @param[in] need_ack   是否等待回执。
 * @param[in] command_id 调用方标识，回执回调时原样返回。
 * @param[in] callback   回执回调，可为 QOSA_NULL。
 * @return int 0 表示已入队，-1 表示参数非法或队列已满。
 */
static int car_uno_enqueue(const qosa_uint8_t *data, qosa_uint32_t len, qosa_uint8_t need_ack,
                            qosa_uint32_t command_id, car_uno_result_cb_t callback)
{
    car_uno_q_item_t item = {0};

    if ((g_uno_ctx.ready != QOSA_TRUE) || (data == QOSA_NULL) || (len == 0) || (len > CAR_CFG_UNO_TX_MAX))
    {
        return -1;
    }

    item.kind = CAR_UNO_Q_TX;
    item.need_ack = need_ack;
    item.command_id = command_id;
    item.callback = callback;
    item.len = (qosa_uint8_t)len;
    qosa_memcpy(item.data, data, len);

    if (qosa_msgq_release(g_uno_ctx.msgq, sizeof(item), (qosa_uint8_t *)&item, QOSA_NO_WAIT) != QOSA_OK)
    {
        APP_LOGW("[uno][tx] queue full, drop");
        return -1;
    }
    return 0;
}

/**
 * @brief 异步发送原始数据，不等待回执。
 *
 * 详见头文件说明。
 *
 * @return int 0 表示已入队，-1 表示参数非法或队列已满。
 */
int car_uno_uart_send(const qosa_uint8_t *data, qosa_uint32_t len)
{
    return car_uno_enqueue(data, len, 0, 0, QOSA_NULL);
}

/** 发送幂等运动指令，按需等待回执并重发；详见头文件说明。 */
int car_uno_uart_send_acked(qosa_uint8_t byte)
{
    return car_uno_enqueue(&byte, 1, 1, 0, QOSA_NULL);
}

/** 查询 UART1 是否可用；详见头文件说明。 */
qosa_bool_t car_uno_uart_is_ready(void)
{
    return g_uno_ctx.ready;
}

/** 发送指令并带结果回调，供测试与扩展使用；详见头文件说明。 */
int car_uno_uart_send_tracked(qosa_uint8_t byte, qosa_uint32_t command_id, car_uno_result_cb_t callback)
{
    return car_uno_enqueue(&byte, 1, 1, command_id, callback);
}