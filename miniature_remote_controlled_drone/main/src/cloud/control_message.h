/**
 * @file control_message.h
 * @brief 云下行控制帧解析接口。
 *
 * @details
 * 把 JSON 文本解析为 drone_control_frame_t，并做严格的字段与范围校验。
 */

#ifndef DRONE_CLOUD_CONTROL_MESSAGE_H
#define DRONE_CLOUD_CONTROL_MESSAGE_H

#include "flight/safety.h"

typedef struct {
	unsigned int challenge;
	unsigned int sequence;
	char command[40];
} drone_debug_command_t;

typedef struct {
	unsigned int challenge[2];
	unsigned int issued_ms[2];
	unsigned int sequence[2];
	unsigned int last_command_ms;
	int received;
} drone_debug_session_t;

int drone_parse_debug(const char *payload, unsigned int length, drone_debug_command_t *command);
void drone_debug_set_challenge(drone_debug_session_t *session, unsigned int challenge, unsigned int now_ms);
int drone_debug_accept(drone_debug_session_t *session, const drone_debug_command_t *command,
					   unsigned int now_ms, int armed);

/**
 * @brief 解析并严格校验云下行控制帧。
 *
 * @param payload 以零结尾的 JSON 报文。不能为空。
 * @param length 不含结尾零的有效长度。
 * @param frame 输出控制帧。不能为空。
 * @return 0 表示解析成功，-1 表示格式、字段或取值不合法。
 */
int drone_parse_control(const char *payload, unsigned int length, drone_control_frame_t *frame);

#endif