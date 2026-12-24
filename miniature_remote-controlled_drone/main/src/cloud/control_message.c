/**
 * @file control_message.c
 * @brief 云下行控制帧的严格 JSON 解析。
 *
 * @details
 * 只接受扁平对象，七个字段必须全部出现、类型为数字且不重复，任何未知
 * 字段都会导致整帧被拒绝。这样可以把非法输入挡在安全模块之前，避免
 * 半可信数据进入控制链路。
 */

#include "cloud/control_message.h"
#include "qosa_cJSON.h"

/**
 * @brief 比较两个以零结尾的字段名是否完全一致。
 *
 * @param left 实际字段名，可为空。
 * @param right 期望字段名，可为空。
 * @return 1 表示相等，0 表示不等或任一为空。
 */
static int names_equal(const char *left, const char *right)
{
    if (!left || !right) return 0;
    while (*left && *left == *right) { ++left; ++right; }
    return *left == *right;
}

/**
 * @brief 解析并严格校验云下行控制帧。
 *
 * @details
 * 只接受扁平 JSON 对象，七个字段全部必须出现且类型为数字，出现未知字段、
 * 重复字段或多余的非数字字段一律拒绝。取值范围：
 * challenge 与 sequence 为 [1, 2^31-1] 的整数，roll/pitch/yaw 为 [-1, 1]，
 * throttle 为 [0, 1]，action 为 [0, 3] 的整数。长度上限 1024 字节且必须
 * 以 '\0' 结尾，避免按字符串处理越界。
 *
 * @param payload 以零结尾的 JSON 报文。不能为空。
 * @param length 不含结尾零的有效长度。
 * @param frame 输出控制帧。不能为空。
 * @return 0 表示解析成功，-1 表示格式、字段或取值不合法。
 */
int drone_parse_control(const char *payload, unsigned int length, drone_control_frame_t *frame)
{
    static const char *names[] = { "challenge", "sequence", "roll", "pitch", "yaw", "throttle", "action" };
    double values[7] = { 0 };
    unsigned int seen = 0;
    Q_cJSON *root;
    Q_cJSON *item;
    unsigned int index;
    int result = -1;
    if (!payload || !frame || length == 0u || length >= 1024u || payload[length] != '\0') return -1;
    for (index = 0; index < length; ++index) if (payload[index] == '\0') return -1;
    root = Q_cJSON_ParseWithLengthOpts(payload, length + 1u, 0, 1);
    if (!root) return -1;
    if (!Q_cJSON_IsObject(root)) goto done;
    for (item = root->child; item; item = item->next) {
        for (index = 0; index < 7u && !names_equal(item->string, names[index]); ++index) { }
        if (index == 7u || (seen & (1u << index)) || !Q_cJSON_IsNumber(item)) goto done;
        seen |= 1u << index;
        values[index] = item->valuedouble;
    }
    if (seen != 0x7fu || !(values[0] >= 1.0 && values[0] <= 2147483647.0) ||
        !(values[1] >= 1.0 && values[1] <= 2147483647.0) ||
        values[0] != (double)(unsigned int)values[0] || values[1] != (double)(unsigned int)values[1] ||
        !(values[2] >= -1.0 && values[2] <= 1.0) || !(values[3] >= -1.0 && values[3] <= 1.0) ||
        !(values[4] >= -1.0 && values[4] <= 1.0) || !(values[5] >= 0.0 && values[5] <= 1.0) ||
        !(values[6] >= 0.0 && values[6] <= 3.0) || values[6] != (double)(unsigned int)values[6]) goto done;
    frame->challenge = (unsigned int)values[0];
    frame->sequence = (unsigned int)values[1];
    frame->roll = (float)values[2];
    frame->pitch = (float)values[3];
    frame->yaw = (float)values[4];
    frame->throttle = (float)values[5];
    frame->action = (drone_control_action_t)(unsigned int)values[6];
    result = 0;
done:
    Q_cJSON_Delete(root);
    return result;
}

int drone_parse_debug(const char *payload, unsigned int length, drone_debug_command_t *command)
{
    Q_cJSON *root;
    Q_cJSON *item;
    unsigned int index;
    unsigned int seen = 0;
    double numbers[2] = { 0 };
    int result = -1;
    if (!payload || !command || length == 0u || length >= 256u || payload[length] != '\0') return -1;
    for (index = 0; index < length; ++index)
        if (payload[index] == '\0' || payload[index] == '\\') return -1;
    root = Q_cJSON_ParseWithLengthOpts(payload, length + 1u, 0, 1);
    if (!root) return -1;
    if (!Q_cJSON_IsObject(root)) goto done;
    for (item = root->child; item; item = item->next) {
        if (names_equal(item->string, "challenge")) index = 0;
        else if (names_equal(item->string, "sequence")) index = 1;
        else if (names_equal(item->string, "command")) index = 2;
        else goto done;
        if (seen & (1u << index)) goto done;
        seen |= 1u << index;
        if (index < 2u) {
            if (!Q_cJSON_IsNumber(item) || !(item->valuedouble >= 1.0 && item->valuedouble <= 2147483647.0) ||
                item->valuedouble != (double)(unsigned int)item->valuedouble) goto done;
            numbers[index] = item->valuedouble;
        } else {
            unsigned int count = 0;
            if (!Q_cJSON_IsString(item) || !item->valuestring) goto done;
            while (item->valuestring[count]) {
                unsigned char byte = (unsigned char)item->valuestring[count];
                if (count >= sizeof(command->command) - 1u || byte < 32u || byte > 126u) goto done;
                command->command[count++] = (char)byte;
            }
            if (!count) goto done;
            command->command[count] = '\0';
        }
    }
    if (seen != 7u) goto done;
    command->challenge = (unsigned int)numbers[0];
    command->sequence = (unsigned int)numbers[1];
    result = 0;
done:
    Q_cJSON_Delete(root);
    return result;
}

void drone_debug_set_challenge(drone_debug_session_t *session, unsigned int challenge, unsigned int now_ms)
{
    if (!session || !challenge || session->challenge[0] == challenge) return;
    session->challenge[1] = session->challenge[0];
    session->issued_ms[1] = session->issued_ms[0];
    session->sequence[1] = session->sequence[0];
    session->challenge[0] = challenge;
    session->issued_ms[0] = now_ms;
    session->sequence[0] = 0;
}

int drone_debug_accept(drone_debug_session_t *session, const drone_debug_command_t *command,
                       unsigned int now_ms, int armed)
{
    unsigned int index;
    if (!session || !command || armed ||
        (session->received && now_ms - session->last_command_ms < 1500u)) return 0;
    for (index = 0; index < 2u; ++index) {
        if (session->challenge[index] && session->challenge[index] == command->challenge &&
            now_ms - session->issued_ms[index] <= 4500u && command->sequence > session->sequence[index]) {
            session->sequence[index] = command->sequence;
            session->received = 1;
            session->last_command_ms = now_ms;
            return 1;
        }
    }
    return 0;
}