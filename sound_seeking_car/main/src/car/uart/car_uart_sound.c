#include "qosa_def.h"
#include "qosa_uart.h"
#include "qosa_pinctrl.h"

#include <string.h>

#include "common/app_log.h"
#include "common/app_time.h"
#include "car/uart/car_uart_sound.h"
#include "car_config.h"

#define SOUND_UART_RX_CHUNK      (64)
#define SOUND_UART_RX_LINE_MAX   (96)

/*!< 角度以 0.1 度为整数单位保存，100% 满量程 = 360.0 度 */
#define SOUND_ANGLE_TENTH_FULL   (3600)
/*!< 解析累加的上限，防止异常长数字溢出 */
#define SOUND_ANGLE_TENTH_CLAMP  (360000)

/*!< 全角冒号 "：" 的 UTF-8 编码 */
#define SOUND_FULLWIDTH_COLON_0  ((unsigned char)0xEF)
#define SOUND_FULLWIDTH_COLON_1  ((unsigned char)0xBC)
#define SOUND_FULLWIDTH_COLON_2  ((unsigned char)0x9A)

typedef struct
{
    qosa_bool_t   ready;
    char          line[SOUND_UART_RX_LINE_MAX];
    qosa_uint32_t line_len;
    qosa_int32_t  latest_tenths;   /*!< 最新一帧角度，单位 0.1 度 */
    qosa_int32_t  logged_tenths;   /*!< 上次打印的角度，用于抑制重复日志 */
    qosa_bool_t   frame_pending;   /*!< 有新帧尚未被取走 */
    qosa_bool_t   has_frame;       /*!< 是否收到过合法帧 */
    qosa_uint32_t frame_ms;        /*!< 最近一帧的到达时刻 */
    qosa_uint32_t bad_count;       /*!< 累计无法解析的行数 */
} sound_uart_ctx_t;

static sound_uart_ctx_t g_sound_ctx = {0};

/**
 * @brief 把 ASCII 大写字母转为小写，用于关键字不区分大小写匹配。
 *
 * @param[in] c 输入字符。
 * @return char 转换后的字符；非大写字母原样返回。
 */static char sound_lower(char c)
{
    if ((c >= 'A') && (c <= 'Z'))
    {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

/**
 * @brief 判断 text 从 pos 开始是否以 key 开头（不区分大小写）。
 *
 * @param[in] text 待检查文本。
 * @param[in] len  text 的有效字节数。
 * @param[in] pos  起始偏移。
 * @param[in] key  要匹配的关键字，以 '\0' 结尾。
 * @return qosa_bool_t QOSA_TRUE 表示匹配成功。
 */static qosa_bool_t sound_starts_with_ci(const char *text, qosa_uint32_t len, qosa_uint32_t pos, const char *key)
{
    qosa_uint32_t i = 0;
    qosa_uint32_t klen = (qosa_uint32_t)strlen(key);

    if (pos + klen > len)
    {
        return QOSA_FALSE;
    }
    for (i = 0; i < klen; i++)
    {
        if (sound_lower(text[pos + i]) != sound_lower(key[i]))
        {
            return QOSA_FALSE;
        }
    }
    return QOSA_TRUE;
}

/**
 * @brief 判断字符是否为空白（空格或制表符）。
 *
 * @param[in] c 输入字符。
 * @return qosa_bool_t QOSA_TRUE 表示是空白。
 */static qosa_bool_t sound_is_space(char c)
{
    return ((c == ' ') || (c == '\t')) ? QOSA_TRUE : QOSA_FALSE;
}

/**
 * @brief 解析 "angle:xxx.x deg" 形式的行。
 *
 * 兼容半角冒号与全角冒号，关键字与单位不区分大小写，允许前后有空白。
 *
 * @param[in] line 以 '\0' 结尾的行文本。
 * @param[in] len 行字节数，不含 '\0'。
 * @param[out] tenths 输出角度，单位 0.1 度，已归一化到 [0, 3600)。
 * @return qosa_bool_t QOSA_TRUE 表示解析成功。
 */
static qosa_bool_t sound_parse_line(const char *line, qosa_uint32_t len, qosa_int32_t *tenths)
{
    qosa_uint32_t pos = 0;
    qosa_uint32_t key_pos = 0;
    qosa_int32_t  int_part = 0;
    qosa_int32_t  frac_part = 0;
    qosa_int32_t  value = 0;
    qosa_int32_t  digits = 0;
    qosa_bool_t   negative = QOSA_FALSE;
    qosa_bool_t   found = QOSA_FALSE;

    if ((line == QOSA_NULL) || (tenths == QOSA_NULL) || (len == 0))
    {
        return QOSA_FALSE;
    }

    /* 1. 定位 angle 关键字。 */
    for (key_pos = 0; (key_pos + 5) <= len; key_pos++)
    {
        if (sound_starts_with_ci(line, len, key_pos, "angle") == QOSA_TRUE)
        {
            found = QOSA_TRUE;
            break;
        }
    }
    if (found != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    pos = key_pos + 5;

    /* 2. 跳过空白与冒号（半角 ':' 或全角 "："）。 */
    while ((pos < len) && (sound_is_space(line[pos]) == QOSA_TRUE))
    {
        pos++;
    }
    if ((pos < len) && (line[pos] == ':'))
    {
        pos++;
    }
    else if ((pos + 2 < len) && ((unsigned char)line[pos] == SOUND_FULLWIDTH_COLON_0) &&
             ((unsigned char)line[pos + 1] == SOUND_FULLWIDTH_COLON_1) &&
             ((unsigned char)line[pos + 2] == SOUND_FULLWIDTH_COLON_2))
    {
        pos += 3;
    }
    else
    {
        return QOSA_FALSE;
    }
    while ((pos < len) && (sound_is_space(line[pos]) == QOSA_TRUE))
    {
        pos++;
    }

    /* 3. 解析可选符号、整数与小数，换算为 0.1 度整数（保留一位小数）。 */
    if ((pos < len) && ((line[pos] == '-') || (line[pos] == '+')))
    {
        negative = (line[pos] == '-') ? QOSA_TRUE : QOSA_FALSE;
        pos++;
    }
    while ((pos < len) && ((line[pos] >= '0') && (line[pos] <= '9')))
    {
        if (int_part < SOUND_ANGLE_TENTH_CLAMP)
        {
            int_part = int_part * 10 + (line[pos] - '0');
        }
        digits++;
        pos++;
    }
    if ((pos < len) && (line[pos] == '.'))
    {
        pos++;
        if ((pos < len) && ((line[pos] >= '0') && (line[pos] <= '9')))
        {
            frac_part = line[pos] - '0';
            digits++;
            pos++;
            /* 后续小数位直接舍去，0.1 度精度已足够。 */
            while ((pos < len) && ((line[pos] >= '0') && (line[pos] <= '9')))
            {
                pos++;
            }
        }
    }
    if (digits == 0)
    {
        return QOSA_FALSE;
    }

    /* 4. 校验 deg 单位。 */
    while ((pos < len) && (sound_is_space(line[pos]) == QOSA_TRUE))
    {
        pos++;
    }
    if (sound_starts_with_ci(line, len, pos, "deg") != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }

    value = int_part * 10 + frac_part;
    if (negative == QOSA_TRUE)
    {
        value = -value;
    }
    /* 归一化到 [0, 3600)。 */
    value = value % SOUND_ANGLE_TENTH_FULL;
    if (value < 0)
    {
        value += SOUND_ANGLE_TENTH_FULL;
    }
    *tenths = value;
    return QOSA_TRUE;
}

/**
 * @brief 处理一行完整数据：解析角度并更新缓存。
 *
 * 解析失败只计数并记日志，不影响后续帧。解析成功时按变化幅度选择日志级别，
 * 避免角度稳定时刷屏。
 *
 * @return void
 */static void sound_flush_line(void)
{
    qosa_int32_t tenths = 0;

    if (g_sound_ctx.line_len == 0)
    {
        return;
    }
    g_sound_ctx.line[g_sound_ctx.line_len] = '\0';

    if (sound_parse_line(g_sound_ctx.line, g_sound_ctx.line_len, &tenths) != QOSA_TRUE)
    {
        g_sound_ctx.bad_count++;
        APP_LOGW("[sound][rx] bad line dropped, total=%d", (int)g_sound_ctx.bad_count);
        APP_LOGV("[sound][rx] raw=%s", g_sound_ctx.line);
    }
    else
    {
        qosa_int32_t  diff = tenths - g_sound_ctx.logged_tenths;
        qosa_uint32_t gap_ms = app_now_ms() - g_sound_ctx.frame_ms;

        g_sound_ctx.latest_tenths = tenths;
        g_sound_ctx.frame_pending = QOSA_TRUE;
        g_sound_ctx.has_frame = QOSA_TRUE;
        g_sound_ctx.frame_ms = app_now_ms();

        /* 角度稳定时降为 debug 级，避免周期上报刷屏；长时间无帧后的首帧也按 info 打印。 */
        if ((diff >= 10) || (diff <= -10) || (gap_ms > 1000))
        {
            APP_LOGI("[sound][rx] angle=%d.%d deg", (int)(tenths / 10), (int)(tenths % 10));
            g_sound_ctx.logged_tenths = tenths;
        }
        else
        {
            APP_LOGD("[sound][rx] angle=%d.%d deg", (int)(tenths / 10), (int)(tenths % 10));
        }
    }
    g_sound_ctx.line_len = 0;
}

/**
 * @brief 逐字节组行，遇到换行符时触发一次解析。
 *
 * @param[in] ch 收到的字节。
 * @return void
 */static void sound_feed_byte(qosa_uint8_t ch)
{
    if (ch == '\r')
    {
        return;
    }
    if (ch == '\n')
    {
        sound_flush_line();
        return;
    }
    if (g_sound_ctx.line_len >= (SOUND_UART_RX_LINE_MAX - 1))
    {
        APP_LOGW("[sound][rx] line too long, drop %d byte(s)", (int)g_sound_ctx.line_len);
        g_sound_ctx.line_len = 0;
        return;
    }
    g_sound_ctx.line[g_sound_ctx.line_len++] = (char)ch;
}

/**
 * @brief 配置并打开 UART0：引脚复用、串口参数、用户数据模式。
 *
 * @return int 0 表示成功，-1 表示失败。
 */static int sound_uart_hw_open(void)
{
    qosa_uart_config_t cfg = {0};
    pinctrl_option_t   pin_opt = {0};
    qosa_uart_mode_e   mode = QOSA_UART_MODE_NORMAL;

    pin_opt.func = CAR_CFG_SOUND_UART_PIN_FUNC;
    pin_opt.pull = QOSA_PIN_PULL_UP;
    pin_opt.driver = QOSA_PIN_DRIVE_LEVEL_0;
    if ((qosa_pinctrl_set_option(CAR_CFG_SOUND_UART_TX_PIN, pin_opt) != 0) ||
        (qosa_pinctrl_set_option(CAR_CFG_SOUND_UART_RX_PIN, pin_opt) != 0))
    {
        APP_LOGE("[sound][init] pin mux failed");
        return -1;
    }

    cfg.baudrate = CAR_CFG_SOUND_UART_BAUD;
    cfg.data_bit = QOSA_UART_DATABIT_8;
    cfg.stop_bit = QOSA_UART_STOP_1;
    cfg.parity_bit = QOSA_UART_PARITY_NONE;
    cfg.flow_ctrl = QOSA_FC_NONE;
    if (qosa_uart_ioctl(CAR_CFG_SOUND_UART_PORT, QOSA_UART_IOCTL_SET_DCB_CFG, (void *)&cfg) != QOSA_UART_SUCCESS)
    {
        APP_LOGE("[sound][init] set dcb failed");
        return -1;
    }

    if (qosa_uart_open(CAR_CFG_SOUND_UART_PORT) != QOSA_UART_SUCCESS)
    {
        APP_LOGE("[sound][init] open failed");
        return -1;
    }

    /* EIGEN 平台主串口可能处于 AT 模式，显式切到用户数据模式。 */
    if (qosa_uart_ioctl(CAR_CFG_SOUND_UART_PORT, QOSA_UART_IOCTL_SET_CCIO_MODE, (void *)&mode) != QOSA_UART_SUCCESS)
    {
        APP_LOGW("[sound][init] set normal mode failed, continue");
    }

    return 0;
}

/** 初始化 UART0 并准备接收角度帧；详见头文件说明。 */
int car_sound_uart_init(void)
{
    if (g_sound_ctx.ready == QOSA_TRUE)
    {
        return 0;
    }

    if (sound_uart_hw_open() != 0)
    {
        return -1;
    }

    g_sound_ctx.line_len = 0;
    g_sound_ctx.logged_tenths = 0;
    g_sound_ctx.frame_pending = QOSA_FALSE;
    g_sound_ctx.has_frame = QOSA_FALSE;
    g_sound_ctx.ready = QOSA_TRUE;
    APP_LOGI("[sound][init] UART0 ready, tx=pin%d rx=pin%d baud=%d", CAR_CFG_SOUND_UART_TX_PIN,
             CAR_CFG_SOUND_UART_RX_PIN, (int)CAR_CFG_SOUND_UART_BAUD);
    return 0;
}

/** 轮询串口接收缓冲，由控制任务按节拍调用；详见头文件说明。 */
void car_sound_uart_poll(void)
{
    qosa_uint8_t buf[SOUND_UART_RX_CHUNK];
    int          n = 0;
    int          i = 0;

    if (g_sound_ctx.ready != QOSA_TRUE)
    {
        return;
    }

    while (1)
    {
        n = qosa_uart_read(CAR_CFG_SOUND_UART_PORT, buf, sizeof(buf));
        if (n <= 0)
        {
            break;
        }
        for (i = 0; i < n; i++)
        {
            sound_feed_byte(buf[i]);
        }
        if (n < (int)sizeof(buf))
        {
            break;
        }
    }
}

/** 取走最新一帧角度，每帧只返回一次；详见头文件说明。 */
qosa_bool_t car_sound_uart_take_frame(qosa_int32_t *angle_tenths)
{
    if (g_sound_ctx.frame_pending != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    g_sound_ctx.frame_pending = QOSA_FALSE;
    if (angle_tenths != QOSA_NULL)
    {
        *angle_tenths = g_sound_ctx.latest_tenths;
    }
    return QOSA_TRUE;
}

