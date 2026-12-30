/**
 * @file calibration_uart.h
 * @brief UART1 命令通道接口（校准、状态查询、电机测试）。
 *
 * @details
 * 命令行接口面向串口助手使用，命令全部为大写两到四个字符：CA 校准、
 * PS 打印状态、MFL/MFR/MRL/MRR 单路测试、MALL 四路满速测试。
 */

#ifndef DRONE_CALIBRATION_UART_H
#define DRONE_CALIBRATION_UART_H

/** 串口命令枚举，对应 CA / PS / MFL / MFR / MRL / MRR / MALL 七条命令。 */
typedef enum {
	DRONE_UART_COMMAND_INVALID = 0,      /**< 无法识别或超长被丢弃的命令 */
	DRONE_UART_COMMAND_CALIBRATE,        /**< CA：启动六面加速度校准 */
	DRONE_UART_COMMAND_PRINT_STATUS,     /**< PS：打印姿态与校准状态 */
	DRONE_UART_COMMAND_TEST_MFL,         /**< MFL：左前电机满速测试 */
	DRONE_UART_COMMAND_TEST_MFR,         /**< MFR：右前电机满速测试 */
	DRONE_UART_COMMAND_TEST_MRL,         /**< MRL：左后电机满速测试 */
	DRONE_UART_COMMAND_TEST_MRR,         /**< MRR：右后电机满速测试 */
	DRONE_UART_COMMAND_TEST_ALL,         /**< MALL：四路同时满速 2 秒 */
	DRONE_UART_COMMAND_PRINT_PARAMS,     /**< PG：打印全部可调参数及范围 */
	DRONE_UART_COMMAND_SET_PARAM,        /**< PV <name> <value>：修改一个参数 */
	DRONE_UART_COMMAND_LOG               /**< LOG <0|1|2|3>：关闭/完整/陀螺仪/控制快照 */
} drone_uart_command_e;

/** 一条解析后的串口请求。 */
typedef struct {
	drone_uart_command_e command;  /**< 命令类型 */
	char name[12];                 /**< PV 的参数名（大写） */
	float value;                   /**< PV 的数值或 LOG 的模式 */
} drone_uart_request_t;

/**
 * @brief 初始化 UART1 的引脚、串口参数和数据模式。
 *
 * @return 0 表示就绪，-1 表示引脚复用或串口配置失败。
 */
int drone_calibration_uart_init(void);

/**
 * @brief 阻塞发送一段以零结尾的文本。
 *
 * @param text 待发送文本，以 '\0' 结尾。不能为空。
 * @return 0 表示全部字节已写入，-1 表示未初始化、参数为空或写入失败。
 */
int drone_calibration_uart_write(const char *text);

/**
 * @brief 重试后仍未发出而被放弃的行数。
 *
 * @return 上电以来累计丢弃行数。
 */
unsigned int drone_calibration_uart_tx_drops(void);

/**
 * @brief 非阻塞读取并解析一条串口命令行。
 *
 * @param request 输出解析结果。不能为空。
 * @return 1 表示读到完整一条命令，0 表示数据不足，-1 表示未初始化或读取错误。
 * @note 单次最多消费 64 字节，需在主循环中反复调用。
 */
int drone_calibration_uart_read_command(drone_uart_request_t *request);

int drone_calibration_parse_command(const char *text, drone_uart_request_t *request);

#endif