/**
 * @file calibration_uart.c
 * @brief UART1 命令通道实现。
 *
 * @details
 * 负责引脚复用、8N1 串口配置、阻塞发送和逐字节的非阻塞接收。接收端把
 * 小写字母归一为大写，按回车或换行切分命令，并对超长输入整条丢弃，
 * 保证上层只会拿到完整命令。
 */

#include "drivers/calibration_uart.h"
#include "board_config.h"
#include "qosa_pinctrl.h"
#include "qosa_uart.h"
#include "qosa_sys.h"

#define DRONE_UART_TX_RETRIES 20u

static int uart_ready;
static unsigned int tx_drops;
static char command_buffer[40];
static unsigned int command_length;
static int command_overflow;

/**
 * @brief 判断一个分词是否等于指定文本。
 *
 * @param token 分词，以零结尾。
 * @param text 期望文本。
 * @return 1 表示完全相等。
 */
static int token_is(const char *token, const char *text)
{
    while (*text && *token == *text) { ++token; ++text; }
    return *token == '\0' && *text == '\0';
}

/**
 * @brief 解析不带指数的十进制数。
 *
 * @details 平台无可用的 strtof；只接受 [+-]数字[.数字]，整数部分最多 7 位。
 *
 * @param text 以零结尾的数字文本。
 * @param value 输出数值。
 * @return 0 表示成功，-1 表示格式不合法。
 */
static int parse_number(const char *text, float *value)
{
    float result = 0.0f;
    float scale = 1.0f;
    unsigned int integer_digits = 0;
    unsigned int digits = 0;
    int negative = 0;
    if (*text == '-' || *text == '+') negative = *text++ == '-';
    while (*text >= '0' && *text <= '9') {
        if (++integer_digits > 7u) return -1;
        result = result * 10.0f + (float)(*text++ - '0');
        ++digits;
    }
    if (*text == '.') {
        ++text;
        while (*text >= '0' && *text <= '9') {
            scale *= 0.1f;
            result += (float)(*text++ - '0') * scale;
            ++digits;
        }
    }
    if (digits == 0u || *text != '\0') return -1;
    *value = negative ? -result : result;
    return 0;
}

/**
 * @brief 把命令缓冲区解析为请求。
 *
 * @details
 * 按空格分词（连续空格视为一个分隔），逐词完整比较，不接受前缀匹配，
 * 因此 "CAX" 之类的输入不会被误判为 CA。参数个数、名称长度或数值格式
 * 不符时一律返回 INVALID。
 *
 * @param request 输出请求。
 */
static void parse_command(char *command_buffer, unsigned int command_length, drone_uart_request_t *request)
{
    char *tokens[4];
    unsigned int count = 0;
    unsigned int index = 0;
    request->command = DRONE_UART_COMMAND_INVALID;
    request->name[0] = '\0';
    request->value = 0.0f;
    command_buffer[command_length] = '\0';
    while (command_buffer[index] != '\0') {
        while (command_buffer[index] == ' ') command_buffer[index++] = '\0';
        if (command_buffer[index] == '\0') break;
        if (count == 4u) return;
        tokens[count++] = &command_buffer[index];
        while (command_buffer[index] != '\0' && command_buffer[index] != ' ') ++index;
    }
    if (count == 1u) {
        if (token_is(tokens[0], "CA")) request->command = DRONE_UART_COMMAND_CALIBRATE;
        else if (token_is(tokens[0], "PS")) request->command = DRONE_UART_COMMAND_PRINT_STATUS;
        else if (token_is(tokens[0], "PG")) request->command = DRONE_UART_COMMAND_PRINT_PARAMS;
        else if (token_is(tokens[0], "MALL")) request->command = DRONE_UART_COMMAND_TEST_ALL;
        else if (token_is(tokens[0], "MFL")) request->command = DRONE_UART_COMMAND_TEST_MFL;
        else if (token_is(tokens[0], "MFR")) request->command = DRONE_UART_COMMAND_TEST_MFR;
        else if (token_is(tokens[0], "MRL")) request->command = DRONE_UART_COMMAND_TEST_MRL;
        else if (token_is(tokens[0], "MRR")) request->command = DRONE_UART_COMMAND_TEST_MRR;
    } else if (count == 3u && token_is(tokens[0], "PV")) {
        unsigned int length = 0;
        while (tokens[1][length] != '\0') ++length;
        if (length == 0u || length >= sizeof(request->name) || parse_number(tokens[2], &request->value) != 0) return;
        for (index = 0; index <= length; ++index) request->name[index] = tokens[1][index];
        request->command = DRONE_UART_COMMAND_SET_PARAM;
    } else if (count == 2u && token_is(tokens[0], "LOG")) {
        if (parse_number(tokens[1], &request->value) != 0 ||
            !(request->value == 0.0f || request->value == 1.0f || request->value == 2.0f || request->value == 3.0f)) return;
        request->command = DRONE_UART_COMMAND_LOG;
    }
}

int drone_calibration_parse_command(const char *text, drone_uart_request_t *request)
{
    char buffer[40];
    unsigned int length = 0;
    if (!request) return -1;
    request->command = DRONE_UART_COMMAND_INVALID;
    if (!text) return -1;
    while (text[length]) {
        unsigned char byte = (unsigned char)text[length];
        if (length >= sizeof(buffer) - 1u || byte < 32u || byte > 126u) return -1;
        buffer[length++] = (char)(byte >= 'a' && byte <= 'z' ? byte - 'a' + 'A' : byte);
    }
    parse_command(buffer, length, request);
    return request->command == DRONE_UART_COMMAND_INVALID ? -1 : 0;
}

/**
 * @brief 初始化 UART1 的引脚、串口参数和数据模式。
 *
 * @details
 * TX/RX 使用板级配置的复用功能并开启上拉，数据格式为 8N1、无流控，
 * 最后把通道切到普通数据模式，否则写入的字节会进入 AT 命令通道。
 * 重复调用直接返回成功，不会重新配置。
 *
 * @return 0 表示就绪，-1 表示引脚复用或串口配置失败。
 */
int drone_calibration_uart_init(void)
{
    qosa_uart_config_t config = { 0 };
    qosa_uart_mode_e mode = QOSA_UART_MODE_NORMAL;
    pinctrl_option_t pin_option = { 0 };
    if (uart_ready) return 0;
    pin_option.func = BOARD_CALIBRATION_UART_PIN_FUNC;
    pin_option.pull = QOSA_PIN_PULL_UP;
    pin_option.driver = QOSA_PIN_DRIVE_LEVEL_0;
    if (qosa_pinctrl_set_option((qosa_pin_num_e)BOARD_CALIBRATION_UART_TX_PIN, pin_option) != QOSA_PINCTRL_SUCCESS ||
        qosa_pinctrl_set_option((qosa_pin_num_e)BOARD_CALIBRATION_UART_RX_PIN, pin_option) != QOSA_PINCTRL_SUCCESS)
        return -1;
    config.baudrate = (qosa_uart_baud_e)BOARD_CALIBRATION_UART_BAUD;
    config.data_bit = QOSA_UART_DATABIT_8;
    config.stop_bit = QOSA_UART_STOP_1;
    config.parity_bit = QOSA_UART_PARITY_NONE;
    config.flow_ctrl = QOSA_FC_NONE;
    if (qosa_uart_ioctl((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT,
                        QOSA_UART_IOCTL_SET_DCB_CFG, &config) != QOSA_UART_SUCCESS ||
        qosa_uart_open((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT) != QOSA_UART_SUCCESS)
        return -1;
    (void)qosa_uart_ioctl((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT,
                          QOSA_UART_IOCTL_SET_CCIO_MODE, &mode);
    uart_ready = 1;
    return 0;
}

/**
 * @brief 阻塞发送一段以零结尾的文本。
 *
 * @details
 * 串口单次写入可能只接受部分字节，因此循环发送直到全部字节离手。发送缓冲满时
 * 驱动返回 0，此时让出 1 ms 后重试，最多 DRONE_UART_TX_RETRIES 次；仍失败则放弃本行
 * 并计入 drone_calibration_uart_tx_drops()。只应在诊断任务中调用。
 *
 * @param text 待发送文本，以 '\0' 结尾。不能为空。
 * @return 0 表示全部字节已写入，-1 表示未初始化、参数为空或写入失败。
 */
int drone_calibration_uart_write(const char *text)
{
    unsigned int length;
    unsigned int offset = 0;
    unsigned int retries = 0;
    if (!uart_ready || !text) return -1;
    for (length = 0; text[length] != '\0'; ++length) {}
    while (offset < length) {
        int written = qosa_uart_write((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT,
                                      (unsigned char *)text + offset, length - offset);
        if (written == 0 && retries++ < DRONE_UART_TX_RETRIES) {
            qosa_task_sleep_ms(1);
            continue;
        }
        if (written <= 0) {
            ++tx_drops;
            return -1;
        }
        offset += (unsigned int)written;
    }
    return 0;
}

unsigned int drone_calibration_uart_tx_drops(void)
{
    return tx_drops;
}

/**
 * @brief 非阻塞读取并解析一条串口命令行。
 *
 * @details
 * 单次调用最多消费 64 字节，避免上层主循环被长数据流拖住。小写字母会
 * 自动转成大写，便于串口工具直接输入。收到回车或换行时结束一条命令；
 * 缓冲区溢出时丢弃整条命令并返回 INVALID，而不是接受被截断的前缀。
 *
 * @param request 输出解析结果。不能为空。
 * @return 1 表示读到完整一条命令，0 表示数据不足，-1 表示未初始化或读取错误。
 */
int drone_calibration_uart_read_command(drone_uart_request_t *request)
{
    int available;
    unsigned int processed = 0;
    if (!uart_ready || !request) return -1;
    available = qosa_uart_read_available((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT);
    if (available < 0) return -1;
    while (available-- > 0 && processed++ < 64u) {
        unsigned char byte;
        int read_count = qosa_uart_read((qosa_uart_port_number_e)BOARD_CALIBRATION_UART_PORT, &byte, 1u);
        if (read_count <= 0) return read_count < 0 ? -1 : 0;
        if (byte == '\r' || byte == '\n') {
            if (command_overflow) {
                command_overflow = 0;
                command_length = 0;
                request->command = DRONE_UART_COMMAND_INVALID;
                return 1;
            }
            if (command_length == 0u) continue;
            parse_command(command_buffer, command_length, request);
            command_length = 0;
            return 1;
        }
        if (command_overflow) continue;
        if (byte >= 'a' && byte <= 'z') byte = (unsigned char)(byte - 'a' + 'A');
        if (command_length >= sizeof(command_buffer) - 1u) {
            command_overflow = 1;
            command_length = 0;
        } else {
            command_buffer[command_length++] = (char)byte;
        }
    }
    return 0;
}