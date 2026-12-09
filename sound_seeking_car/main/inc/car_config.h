#ifndef __CAR_CONFIG_H__
#define __CAR_CONFIG_H__

#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_uart.h"

/**
 * @file car_config.h
 * @brief 循声小车全部可调参数：串口引脚与波特率、控制律、任务参数。
 *
 * 本文件是用户唯一需要修改的小车侧配置。其余头文件均位于 main/src 下，
 * 属于实现细节，正常情况下无需改动。
 *
 * 部署前必须实测标定 CAR_CFG_TURN_MS_PER_DEG：
 *   下发一次 'L' 或 'R' 并保持 2000 ms，量出车体实际转过的角度 θ，
 *   则 CAR_CFG_TURN_MS_PER_DEG = 2000 / θ，取整后填入下方宏。
 *   例如 θ = 180 度取 11；θ = 200 度取 10。
 */

/* ============================ UART0：声源定位模块 ============================ */

#define CAR_CFG_SOUND_UART_PORT     QOSA_UART_PORT_0
#define CAR_CFG_SOUND_UART_TX_PIN   (39)
#define CAR_CFG_SOUND_UART_RX_PIN   (38)
#define CAR_CFG_SOUND_UART_PIN_FUNC (1)                  /*!< pin38/39 的 UART0 复用功能号 */
#define CAR_CFG_SOUND_UART_BAUD     QOSA_UART_BAUD_115200

/* ============================ UART1：Arduino UNO 主板 ============================ */

#define CAR_CFG_UNO_UART_PORT       QOSA_UART_PORT_1
#define CAR_CFG_UNO_UART_TX_PIN     (18)
#define CAR_CFG_UNO_UART_RX_PIN     (17)
#define CAR_CFG_UNO_UART_PIN_FUNC   (1)                  /*!< pin17/18 的 UART1 复用功能号 */
#define CAR_CFG_UNO_UART_BAUD       QOSA_UART_BAUD_9600

/* ============================ 控制律参数 ============================ */

/** 对准死区（整数度）：偏差不超过该值时不转向，直接前进 */
#define CAR_CFG_DEAD_ZONE_DEG       (10)

/** 每转 1 度所需时长（毫秒），必须实测标定后修改 */
#define CAR_CFG_TURN_MS_PER_DEG     (11)

/**
 * 循声对准的转向方向是否反转。
 * 0：角度 0~180 度向右转、180~360 度向左转（声源模块角度顺时针递增的约定）；
 * 1：上述左右互换。实测"车朝反方向走"时改成 1，说明声源角度递增方向或转向接线与约定相反。
 * 只影响按声源角度对准，不影响固定方向指令（如倒车）。
 */
#define CAR_CFG_TURN_DIR_INVERT     (1)

/** 单次转向最短时长（毫秒），避免极短脉冲无法驱动电机 */
#define CAR_CFG_TURN_MS_MIN         (80)

/** 循声对齐转向上限（毫秒）；按角度计算的时长不超过此值 */
#define CAR_CFG_TURN_MS_MAX         (3000)

/** 转向结束到开始前进之间的静置时长（毫秒） */
#define CAR_CFG_TURN_SETTLE_MS      (50)

/** 每次决策后的前进时长（毫秒） */
#define CAR_CFG_FORWARD_MS          (2000)

/**
 * 自动循声的稳定性校验：连续缓存多少帧、且各帧之间最大偏差不超过多少度，才认定方向有效。
 * 声源模块在电机转动时容易给出跳变角度，单帧触发会导致误判。
 * 帧数取 1 等于退化为"收到一帧即动作"。
 */
#define CAR_CFG_STABLE_FRAMES       (4)

/** 多帧一致性判定的最大允许偏差（整数度） */
#define CAR_CFG_STABLE_SPREAD_DEG   (30)

/**
 * 多帧一致性判定的时间窗（毫秒）。
 * 缓存里的帧必须全部落在该窗口内才算有效，避免把很久以前的角度当成当前方位。
 * 声源模块帧率偏低时窗口要够大，否则永远凑不满；帧率高时可收紧以提升响应速度。
 */
#define CAR_CFG_STABLE_WINDOW_MS    (3000)

/**
 * 运动期间判定"出现新声源"的最小方位差（整数度）。
 * 动作周期内新到的帧也要凑满一致性校验，但只有新方位与当前正在执行的方位
 * 相差超过该值时才视为新声源并打断重来。否则竖直前进时方位不变，
 * 会不断自我中断、变成持续前进。
 */
#define CAR_CFG_BARGE_DELTA_DEG     (40)

/**
 * 一个动作周期停车后的冷却时长（毫秒）。
 * 电机转动噪声会干扰声源模块，停车后先静置该时长待模块稳定，
 * 期间到达的角度帧只更新缓存、不触发动作，之后才允许下一个循声周期。
 */
#define CAR_CFG_COOLDOWN_MS         (500)

/**
 * 前进指令字节。
 * 'A' 为 UNO 固件的自动前进：内置 HC-SR04 避障，遇障碍物先后退 500 ms 再左转 500 ms。
 * 若需纯前进不避障，改为 'F'。
 */
#define CAR_CFG_FORWARD_BYTE        ('F')

/** 停车指令字节 */
#define CAR_CFG_STOP_BYTE           ('S')

/** 后退指令字节；直接倒车 CAR_CFG_FORWARD_MS，不转向 */
#define CAR_CFG_BACKWARD_BYTE       ('B')

/*
 * 每个动作周期都是"转向对准 -> 静置 -> 前进 -> 停车"，
 * 时长由 CAR_CFG_TURN_MS_MAX / CAR_CFG_TURN_SETTLE_MS / CAR_CFG_FORWARD_MS 决定。
 */
#if (CAR_CFG_TURN_MS_MIN <= 0) || (CAR_CFG_TURN_MS_MAX < CAR_CFG_TURN_MS_MIN) || \
    (CAR_CFG_TURN_MS_MAX >= 0x7FFFFFFF) || (CAR_CFG_FORWARD_MS <= 0) || \
    (CAR_CFG_FORWARD_MS >= 0x7FFFFFFF)
#error "Invalid car alignment or forward duration"
#endif

#if (CAR_CFG_STABLE_FRAMES < 1) || (CAR_CFG_STABLE_SPREAD_DEG <= 0) || (CAR_CFG_STABLE_SPREAD_DEG >= 180) || \
    (CAR_CFG_STABLE_WINDOW_MS <= 0) || \
    (CAR_CFG_BARGE_DELTA_DEG <= CAR_CFG_STABLE_SPREAD_DEG) || (CAR_CFG_BARGE_DELTA_DEG >= 180)
#error "Invalid stable frame count or spread"
#endif

/**
 * 锁存声源角度的有效期（毫秒）。
 * 显式循声请求会优先使用锁存角度，若还没超时就用它，
 * 超时则退化为最新一帧角度。
 */
#define CAR_CFG_LATCH_TIMEOUT_MS    (30000)

/** 最新角度帧的有效期：超过该时长视为无可用声源方向（毫秒） */
#define CAR_CFG_FRAME_TIMEOUT_MS    (3000)

/** 控制任务节拍（毫秒），同时作为 UART0 的接收轮询周期 */
#define CAR_CFG_TICK_MS             (10)

/** 死区换算为 0.1 度单位，供角度计算使用 */
#define CAR_CFG_DEAD_ZONE_TENTHS    (CAR_CFG_DEAD_ZONE_DEG * 10)

/** 多帧一致性判定的最大允许偏差，换算为 0.1 度单位 */
#define CAR_CFG_STABLE_SPREAD_TENTHS (CAR_CFG_STABLE_SPREAD_DEG * 10)

/** UART1 单次发送允许的最大字节数 */
#define CAR_CFG_UNO_TX_MAX          (16)

/**
 * 是否校验 UNO 的命令回执（"CMD:<字节>" / "SPD:<速度>"）。
 * 1：发指令后等待回执，超时自动重发 CAR_CFG_ACK_MAX_RETRY 次；
 * 0：不等待、不重发、不打印回执超时日志，指令发送一次即结束。
 *    仅接模组 TX -> UNO RX（单向发指令）、未接 UNO TX -> 模组 RX 时置 0。
 */
#define CAR_CFG_UNO_ACK_ENABLE      (0)

/** 等待 UNO 回 "CMD:<字节>" 确认的超时与最大重发次数（仅在 CAR_CFG_UNO_ACK_ENABLE 为 1 时生效） */
#define CAR_CFG_ACK_TIMEOUT_MS      (300)
#define CAR_CFG_ACK_MAX_RETRY       (5)

/* ============================ 任务参数 ============================ */

/** 循声控制任务栈大小（字节）与优先级 */
#define CAR_CFG_CTRL_TASK_STACK     (4096)
#define CAR_CFG_CTRL_TASK_PRIO      QOSA_PRIORITY_NORMAL

/** UNO 串口收发任务栈大小（字节）与优先级 */
#define CAR_CFG_UNO_TASK_STACK      (4096)
#define CAR_CFG_UNO_TASK_PRIO       QOSA_PRIORITY_NORMAL

#endif /* __CAR_CONFIG_H__ */
