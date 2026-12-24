/**
 * @file safety.h
 * @brief 解锁/上锁、挑战值校验与超时保护接口。
 *
 * @details
 * 定义控制帧与安全状态结构，并实现「挑战值 + 递增序号 + 时效」三重校验。
 * 上锁和急停不受挑战值限制，保证任何情况下都能停机。
 */

#ifndef DRONE_FLIGHT_SAFETY_H
#define DRONE_FLIGHT_SAFETY_H

/** 遥控动作类型。 */
typedef enum {
    DRONE_CONTROL_NONE = 0,          /**< 仅更新通道，不改变解锁状态 */
    DRONE_CONTROL_ARM,               /**< 请求解锁 */
    DRONE_CONTROL_DISARM,            /**< 上锁，不受挑战值限制 */
    DRONE_CONTROL_EMERGENCY_STOP     /**< 急停，不受挑战值限制 */
} drone_control_action_t;

/** 解锁状态被撤销的原因，仅在已解锁时记录。 */
typedef enum {
    DRONE_DISARM_NONE = 0,           /**< 尚未发生 */
    DRONE_DISARM_COMMAND,            /**< 遥控上锁 */
    DRONE_DISARM_EMERGENCY,          /**< 遥控急停 */
    DRONE_DISARM_CHALLENGE_TIMEOUT,  /**< 挑战值超过 4500 ms 未更新 */
    DRONE_DISARM_FRAME_TIMEOUT,      /**< 控制帧间隔超过 4000 ms */
    DRONE_DISARM_IMU,                /**< IMU/姿态健康失效 */
    DRONE_DISARM_BATTERY,            /**< 电池保护 */
    DRONE_DISARM_OUTPUTS,            /**< PWM 不可用 */
    DRONE_DISARM_LINK,               /**< 云链路断开或状态过期 */
    DRONE_DISARM_LOCAL               /**< 本地命令（CA、电机测试等） */
} drone_disarm_reason_t;

/** 一条云下行控制帧。 */
typedef struct {
    unsigned int challenge;            /**< 挑战值，必须与当前或上一代匹配 */
    unsigned int sequence;             /**< 递增序号，防止重放 */
    float roll;                        /**< 横滚指令，范围 [-1, 1] */
    float pitch;                       /**< 俯仰指令，范围 [-1, 1] */
    float yaw;                         /**< 偏航指令，范围 [-1, 1] */
    float throttle;                    /**< 油门，范围 [0, 1] */
    drone_control_action_t action;     /**< 动作类型 */
} drone_control_frame_t;

/** 安全状态：解锁、挑战值、时效与健康条件。 */
typedef struct {
    unsigned int challenge;                   /**< 当前有效挑战值，0 表示无会话 */
    unsigned int challenge_time_ms;           /**< 当前挑战值的签发时刻 */
    unsigned int previous_challenge;          /**< 上一代挑战值，用于容忍链路延迟 */
    unsigned int previous_challenge_time_ms;  /**< 上一代挑战值的签发时刻 */
    unsigned int previous_sequence;           /**< 上一代挑战值对应的序号水位 */
    unsigned int last_frame_ms;               /**< 最近一次接受控制帧的时刻 */
    unsigned int last_sequence;               /**< 最近一次接受的序号 */
    int challenge_valid;                      /**< 1 表示 challenge 有效 */
    int previous_challenge_valid;             /**< 1 表示上一代挑战值仍在容忍窗口内 */
    int frame_valid;                          /**< 1 表示已收到过有效控制帧 */
    int imu_ready;                            /**< IMU 是否可用 */
    int battery_ready;                        /**< 电池是否可用 */
    int outputs_ready;                        /**< PWM 是否可用 */
    int armed;                                /**< 1 表示已解锁 */
    int arm_eligible;                         /**< 1 表示解锁前置条件已满足 */
    drone_control_frame_t frame;              /**< 最近一次接受的控制帧 */
    drone_disarm_reason_t disarm_reason;      /**< 最近一次从解锁变为上锁的原因 */
    unsigned int disarm_count;                /**< 从解锁变为上锁的总次数 */
    unsigned int frame_count;                 /**< 已接受的控制帧总数 */
    unsigned int frame_gap_max_ms;            /**< 相邻两次接受控制帧的最大间隔 */
    unsigned int frame_gaps_over_2s;          /**< 相邻间隔超过 2000 ms 的次数 */
    unsigned int stat_last_frame_ms;          /**< 统计用：上次接受控制帧的时刻，不随撤销清除 */
    int descending;                           /**< 1 表示失联缓降中：姿态改平、油门线性下降 */
    unsigned int descend_last_ms;             /**< 缓降上次扣减油门的时刻 */
    drone_disarm_reason_t descend_reason;     /**< 触发缓降的原因，缓降结束上锁时记录 */
} drone_safety_t;

/**
 * @brief 初始化安全状态为未解锁、无挑战值。
 *
 * @param state 安全状态。
 */
void drone_safety_init(drone_safety_t *state);

/**
 * @brief 更新解锁所需的健康条件。
 *
 * @param state 安全状态。
 * @param imu_ready IMU 是否可用。
 * @param battery_ready 电池是否可用。
 * @param outputs_ready PWM 是否可用。
 * @note 任一条件不可用即撤销控制会话，等价于立即上锁。
 */
void drone_safety_set_health(drone_safety_t *state, int imu_ready, int battery_ready, int outputs_ready);

/**
 * @brief 接受新的挑战值，并保留上一值以容忍链路延迟。
 *
 * @param state 安全状态。
 * @param challenge 新挑战值，0 表示无效并被忽略。
 * @param now_ms 签发时间。
 */
void drone_safety_set_challenge(drone_safety_t *state, unsigned int challenge, unsigned int now_ms);

/**
 * @brief 撤销控制会话：清空挑战值、控制帧并上锁。
 *
 * @param state 安全状态。
 */
void drone_safety_disconnect(drone_safety_t *state);

/**
 * @brief 带原因撤销控制会话；若此前已解锁，记录原因并计数。
 *
 * @param state 安全状态。
 * @param reason 撤销原因。
 */
void drone_safety_disconnect_for(drone_safety_t *state, drone_disarm_reason_t reason);

/**
 * @brief 云链路断开：已解锁且有油门时进入缓降，否则直接撤销会话。
 *
 * @param state 安全状态。
 * @param now_ms 当前系统毫秒时间。
 */
void drone_safety_link_lost(drone_safety_t *state, unsigned int now_ms);

/**
 * @brief 校验并应用一条遥控控制帧。
 *
 * @param state 安全状态。
 * @param frame 待处理的控制帧。
 * @param now_ms 接收时间。
 * @return 1 表示帧被接受，0 表示被拒绝。
 * @note 上锁和急停不受挑战值限制；解锁还要求先收到过低油门中立帧。
 */
int drone_safety_accept(drone_safety_t *state, const drone_control_frame_t *frame, unsigned int now_ms);

/**
 * @brief 检查挑战值和控制帧是否超时。
 *
 * @param state 安全状态。
 * @param now_ms 当前系统毫秒时间。
 */
void drone_safety_tick(drone_safety_t *state, unsigned int now_ms);

#endif