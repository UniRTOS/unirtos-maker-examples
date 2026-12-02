#include "qosa_def.h"
#include "qosa_sys.h"

#include "common/app_log.h"
#include "common/app_time.h"
#include "car_config.h"
#include "car/car_control.h"
#include "car/uart/car_uart_sound.h"
#include "car/uart/car_uart_uno.h"

/**
 * @file car_control.c
 * @brief 循声控制状态机。
 *
 * 状态流转（一次动作周期）：
 *   IDLE --角度帧一致（无新声源）--> 判定偏差
 *     |- 偏差 <= 死区：直接 FORWARD
 *     |- 偏差 >  死区：TURN -> SETTLE -> FORWARD
 *   FORWARD/REVERSE --时长到--> 发停车 -> COOLDOWN -> IDLE
 *
 * 各阶段只按时长推进；UNO 回执由 UART 层负责重发并记日志，缺失回执不中断周期。
 * COOLDOWN 期间到达的角度帧只更新缓存，用于等电机噪声散去、声源模块重新稳定。
 *
 * 声源打断：动作周期内新到的角度帧同样进入一致性缓存，凑满一组合格帧就视为
 * 出现了新的声源方向，立即停车并按新角度重新开始一个周期，前进时长不变。
 */

typedef enum
{
    CAR_ST_IDLE = 0, /*!< 空闲：等待触发 */
    CAR_ST_TURN,     /*!< 原地转向对准 */
    CAR_ST_SETTLE,   /*!< 转向结束后的静置 */
    CAR_ST_FORWARD,  /*!< 前进 */
    CAR_ST_REVERSE,  /*!< 倒车 */
    CAR_ST_COOLDOWN, /*!< 停车后静置，等电机噪声散去再接受下一个循声周期 */
} car_state_e;

/** 一次性触发请求，由其它任务投递、控制任务消费 */
typedef enum
{
    CAR_REQ_NONE = 0,
    CAR_REQ_SEEK,    /*!< 按锁存/最新声源角度执行一次动作周期 */
    CAR_REQ_CYCLE,   /*!< 按 arg 给定角度（0.1 度）执行一次动作周期 */
    CAR_REQ_LATCH,   /*!< 锁存当前声源角度为本次循声基准 */
    CAR_REQ_MODE,    /*!< 切换模式，arg 为目标模式 */
    CAR_REQ_SPEED,   /*!< 加减速，arg 为指令字节 */
    CAR_REQ_REVERSE, /*!< 直接倒车 CAR_CFG_FORWARD_MS，不转向 */
    CAR_REQ_STOP,    /*!< 取消周期并停车 */
} car_req_kind_e;

typedef struct
{
    car_req_kind_e kind;
    qosa_int32_t   arg;
} car_req_t;

/** 自动循声的稳定帧环形缓存 */
typedef struct
{
    qosa_int32_t  items[CAR_CFG_STABLE_FRAMES]; /*!< 角度，单位 0.1 度 */
    qosa_uint32_t times[CAR_CFG_STABLE_FRAMES]; /*!< 每帧的到达时刻 */
    qosa_uint32_t count;                        /*!< 已缓存的帧数 */
    qosa_uint32_t head;                         /*!< 下一个写入位置 */
    qosa_uint32_t last_ms;                      /*!< 最近一次入队的时刻 */
} car_frame_ring_t;

typedef struct
{
    qosa_task_t   task;
    qosa_msgq_t   queue;
    car_state_e   state;
    car_mode_e    mode;
    qosa_uint32_t state_ms;     /*!< 进入当前状态的时刻 */
    qosa_uint32_t state_ms_max; /*!< 当前状态需要保持的时长 */
    qosa_int32_t  angle_tenths; /*!< 最近一帧角度 */
    qosa_uint32_t angle_ms;     /*!< 最近一帧角度的到达时刻 */
    qosa_bool_t   angle_valid;
    car_frame_ring_t ring;      /*!< 自动循声的多帧一致性缓存 */
    qosa_int32_t  active_tenths; /*!< 当前动作周期正在对准的方位 */
    qosa_bool_t   active_valid;  /*!< active_tenths 是否有效 */
    qosa_int32_t  latch_tenths; /*!< 用户起声时锁存的声源角度 */
    qosa_uint32_t latch_ms;     /*!< 锁存时刻 */
    qosa_bool_t   latch_valid;
} car_ctx_t;

static car_ctx_t g_car_ctx = {0};

/**
 * @brief 切换到指定状态并记录本状态的保持时长。
 *
 * 状态机只靠时间推进，各状态的起始时刻在进入时保存，后续用 app_ms_reached() 判断是否到时。
 *
 * @param[in] state   目标状态。
 * @param[in] hold_ms 该状态需要保持的时长（毫秒），0 表示立即到期。
 * @return void
 */
static void car_enter(car_state_e state, qosa_uint32_t hold_ms)
{
    g_car_ctx.state = state;
    g_car_ctx.state_ms = app_now_ms();
    g_car_ctx.state_ms_max = hold_ms;
}

/* 幂等运动指令：UART 层等待 "CMD:<byte>" 回执并自动重发，结果只记日志。 */
/**
 * @brief 下发一条幂等运动指令。
 *
 * 经 UART 层发送并（在回执开关打开时）等待 UNO 的 CMD 回执。回执缺失只记日志，
 * 不影响状态机推进，因此本函数不返回执行结果。
 *
 * @param[in] byte 指令字节，取值见 car_config.h 中的 *_BYTE 宏。
 * @return void
 */
static void car_send(char byte)
{
    if (car_uno_uart_send_acked((qosa_uint8_t)byte) != 0)
    {
        APP_LOGE("[ctrl][tx] '%c' enqueue failed", byte);
    }
}

/**
 * @brief 立即停车并回到空闲状态。
 *
 * 用于显式停车、切换手动模式等需要立刻中断周期的场景，不进入冷却。
 *
 * @return void
 */
static void car_stop_now(void)
{
    car_send(CAR_CFG_STOP_BYTE);
    car_enter(CAR_ST_IDLE, 0);
}

/**
 * @brief 动作周期正常结束：停车并进入冷却。
 *
 * 冷却期间到达的角度帧只更新缓存、不触发动作，用于等电机噪声散去、
 * 声源模块重新稳定后再接受下一个周期。
 *
 * @return void
 */
static void car_finish_cycle(void)
{
    car_send(CAR_CFG_STOP_BYTE);
    APP_LOGI("[ctrl][cool] settle %dms before next cycle", (int)CAR_CFG_COOLDOWN_MS);
    car_enter(CAR_ST_COOLDOWN, CAR_CFG_COOLDOWN_MS);
}

/** 环形缓存清空，重新开始累积连续帧。 */
/**
 * @brief 清空稳定性环形缓存，重新开始累积连续帧。
 *
 * 每次开始新动作、冷却结束、以及缓存出现断档时调用。
 *
 * @return void
 */
static void car_ring_reset(void)
{
    g_car_ctx.ring.count = 0;
    g_car_ctx.ring.head = 0;
}

/**
 * @brief 把一帧角度写入稳定性环形缓存。
 *
 * 帧间隔超过 CAR_CFG_FRAME_TIMEOUT_MS 说明缓存已不连续（模块静默或刚上电），
 * 先清空再写入，避免旧角度与新角度被误判为"一致"。
 *
 * @param[in] angle_tenths 角度，单位 0.1 度，[0, 3600)。
 * @return void
 */
static void car_ring_push(qosa_int32_t angle_tenths)
{
    qosa_uint32_t now = app_now_ms();

    /* 帧间隔过长说明缓存已不连续（模块静默或刚上电），旧的几帧不再代表当前方位。 */
    if ((g_car_ctx.ring.count > 0) && ((now - g_car_ctx.ring.last_ms) > CAR_CFG_FRAME_TIMEOUT_MS))
    {
        car_ring_reset();
    }
    g_car_ctx.ring.items[g_car_ctx.ring.head] = angle_tenths;
    g_car_ctx.ring.times[g_car_ctx.ring.head] = now;
    g_car_ctx.ring.head = (g_car_ctx.ring.head + 1) % CAR_CFG_STABLE_FRAMES;
    g_car_ctx.ring.last_ms = now;
    if (g_car_ctx.ring.count < CAR_CFG_STABLE_FRAMES)
    {
        g_car_ctx.ring.count++;
    }
}

/**
 * @brief 判断环形缓存中的帧是否足够且角度一致。
 *
 * 角度是环形量，直接比较最大最小值会在跨越 0/360 度时误判，因此以首帧为基准，
 * 逐帧求最短角差（-180~180 度）并检查是否都在允许偏差内。
 *
 * 同时要求这几帧落在 CAR_CFG_STABLE_WINDOW_MS 时间窗内：帧数够但跨度太长说明
 * 缓存里混着很久以前的角度，不能代表当前方位，需等新帧把它挤出去。
 *
 * @param[out] angle_tenths 输出有效时的平均角度，可为 QOSA_NULL。
 * @return qosa_bool_t QOSA_TRUE 表示帧数足够、角度一致且都在时间窗内。
 */
static qosa_bool_t car_ring_stable(qosa_int32_t *angle_tenths)
{
    qosa_int32_t base = 0;
    qosa_int32_t sum = 0;
    qosa_uint32_t i = 0;

    if (g_car_ctx.ring.count < CAR_CFG_STABLE_FRAMES)
    {
        return QOSA_FALSE;
    }

    /* count 达到上限后 head 指向最旧的一帧，其前一个是刚写入的最新帧。 */
    {
        qosa_uint32_t oldest = g_car_ctx.ring.head;
        qosa_uint32_t newest = (g_car_ctx.ring.head + CAR_CFG_STABLE_FRAMES - 1) % CAR_CFG_STABLE_FRAMES;
        qosa_uint32_t span = g_car_ctx.ring.times[newest] - g_car_ctx.ring.times[oldest];

        if (span > CAR_CFG_STABLE_WINDOW_MS)
        {
            return QOSA_FALSE;
        }
    }

    base = g_car_ctx.ring.items[g_car_ctx.ring.head];
    for (i = 0; i < CAR_CFG_STABLE_FRAMES; i++)
    {
        qosa_int32_t value = g_car_ctx.ring.items[i];
        qosa_int32_t diff = value - base;

        if (diff > 1800)
        {
            diff -= 3600;
        }
        else if (diff < -1800)
        {
            diff += 3600;
        }
        if ((diff > CAR_CFG_STABLE_SPREAD_TENTHS) || (diff < -CAR_CFG_STABLE_SPREAD_TENTHS))
        {
            return QOSA_FALSE;
        }
        sum += diff;
    }

    if (angle_tenths != QOSA_NULL)
    {
        /* 以基准帧为中心取平均，结果再归一化回 [0, 3600)。 */
        qosa_int32_t mean = base + (sum / (qosa_int32_t)CAR_CFG_STABLE_FRAMES);
        mean = mean % 3600;
        if (mean < 0)
        {
            mean += 3600;
        }
        *angle_tenths = mean;
    }
    return QOSA_TRUE;
}

/**
 * @brief 把声源方位换算成转向方向与时长。
 *
 * 偏差取最短路径：0~180 度向右转，180~360 度向左转，180 度取右转。
 *
 * @param[in] angle_tenths 声源方位，单位 0.1 度，[0, 3600)。
 * @param[out] to_right 输出 QOSA_TRUE 表示右转。
 * @return qosa_uint32_t 转向时长（毫秒），0 表示已在死区内、无需转向。
 */
static qosa_uint32_t car_plan(qosa_int32_t angle_tenths, qosa_bool_t *to_right)
{
    qosa_int32_t  delta = 0;
    qosa_uint32_t turn_ms = 0;

    if (angle_tenths > 1800)
    {
        delta = 3600 - angle_tenths;
        *to_right = QOSA_FALSE;
    }
    else
    {
        delta = angle_tenths;
        *to_right = QOSA_TRUE;
    }

    if (delta <= (qosa_int32_t)CAR_CFG_DEAD_ZONE_TENTHS)
    {
        return 0;
    }

    /* 0.1 度单位乘以每度时长后除以 10。 */
    turn_ms = (qosa_uint32_t)((delta * CAR_CFG_TURN_MS_PER_DEG) / 10);
    if (turn_ms < CAR_CFG_TURN_MS_MIN)
    {
        turn_ms = CAR_CFG_TURN_MS_MIN;
    }
    if (turn_ms > CAR_CFG_TURN_MS_MAX)
    {
        turn_ms = CAR_CFG_TURN_MS_MAX;
    }
    return turn_ms;
}

/**
 * @brief 进入前进状态并下发前进指令。
 *
 * @return void
 */
static void car_forward(void)
{
    APP_LOGI("[ctrl][fwd] forward %dms", (int)CAR_CFG_FORWARD_MS);
    car_send(CAR_CFG_FORWARD_BYTE);
    car_enter(CAR_ST_FORWARD, CAR_CFG_FORWARD_MS);
}

/** 倒车不参与循声对准，直接后退 CAR_CFG_FORWARD_MS 后停车。 */
/**
 * @brief 进入倒车状态并下发后退指令。
 *
 * 倒车不参与声源对准，固定持续 CAR_CFG_FORWARD_MS 后停车。
 *
 * @return void
 */
static void car_backward(void)
{
    APP_LOGI("[ctrl][back] backward %dms", (int)CAR_CFG_FORWARD_MS);
    car_send(CAR_CFG_BACKWARD_BYTE);
    car_enter(CAR_ST_REVERSE, CAR_CFG_FORWARD_MS);
}

/**
 * @brief 按给定角度开启一次动作周期（会取代正在进行的周期）。
 *
 * @param[in] angle_tenths 声源方位，单位 0.1 度。
 * @param[in] from_sound QOSA_TRUE 表示角度来自声源模块，按 CAR_CFG_TURN_DIR_INVERT 修正转向方向；
 *                       QOSA_FALSE 表示固定方向指令，始终保持字面含义。
 */
static void car_dispatch(qosa_int32_t angle_tenths, qosa_bool_t from_sound)
{
    qosa_bool_t   to_right = QOSA_TRUE;
    qosa_uint32_t turn_ms = car_plan(angle_tenths, &to_right);

    /* 任何一次动作都说明基线已变，稳定性缓存从零开始累积。 */
    car_ring_reset();
    g_car_ctx.active_tenths = angle_tenths;
    g_car_ctx.active_valid = QOSA_TRUE;

    if (turn_ms == 0)
    {
        APP_LOGI("[ctrl][plan] angle=%d.%d deg in dead zone", (int)(angle_tenths / 10), (int)(angle_tenths % 10));
        car_forward();
        return;
    }

#if (CAR_CFG_TURN_DIR_INVERT != 0)
    /* 声源模块的角度递增方向与车体转向约定不一致时，这里把左右互换。 */
    if (from_sound == QOSA_TRUE)
    {
        to_right = (to_right == QOSA_TRUE) ? QOSA_FALSE : QOSA_TRUE;
    }
#else
    QOSA_UNUSED(from_sound);
#endif

    APP_LOGI("[ctrl][plan] angle=%d.%d deg turn=%s %dms", (int)(angle_tenths / 10), (int)(angle_tenths % 10),
             (to_right == QOSA_TRUE) ? "right" : "left", (int)turn_ms);
    car_send((to_right == QOSA_TRUE) ? 'R' : 'L');
    car_enter(CAR_ST_TURN, turn_ms);
}

/**
 * @brief 判断最近一帧角度是否仍在有效期内。
 *
 * @return qosa_bool_t QOSA_TRUE 表示角度可用于对准。
 */
static qosa_bool_t car_angle_fresh(void)
{
    if (g_car_ctx.angle_valid != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    return ((app_now_ms() - g_car_ctx.angle_ms) <= CAR_CFG_FRAME_TIMEOUT_MS) ? QOSA_TRUE : QOSA_FALSE;
}

/**
 * @brief 判断锁存角度是否仍在有效期内。
 *
 * @return qosa_bool_t QOSA_TRUE 表示锁存的方位仍可作为本次循声基准。
 */
static qosa_bool_t car_latch_fresh(void)
{
    if (g_car_ctx.latch_valid != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    return ((app_now_ms() - g_car_ctx.latch_ms) <= CAR_CFG_LATCH_TIMEOUT_MS) ? QOSA_TRUE : QOSA_FALSE;
}

/**
 * @brief 求两个方位之间的最短角差。
 *
 * 方位是环形量，直接相减在跨越 0/360 度时会得到接近 ±3600 的结果，
 * 此处归一化到 [-1800, 1800]，单位为 0.1 度。
 *
 * @param[in] from 起始方位，单位 0.1 度。
 * @param[in] to   目标方位，单位 0.1 度。
 * @return qosa_int32_t 最短角差，正值表示逆时针方向更大。
 */
static qosa_int32_t car_angle_diff(qosa_int32_t from, qosa_int32_t to)
{
    qosa_int32_t diff = to - from;

    if (diff > 1800)
    {
        diff -= 3600;
    }
    else if (diff < -1800)
    {
        diff += 3600;
    }
    return diff;
}

/**
 * @brief 尝试用一致性缓存触发一次动作周期。
 *
 * 空闲与动作期间都会被调用。凑满 CAR_CFG_STABLE_FRAMES 个彼此偏差在
 * CAR_CFG_STABLE_SPREAD_DEG 以内、且都落在 CAR_CFG_STABLE_WINDOW_MS 时间窗内的帧，
 * 才认为出现了确定的声源方向。动作期间还要额外比较当前方位，只有变化足够大才算新声源。
 *
 * @param[in] during_motion QOSA_TRUE 表示当前正在执行动作周期，触发即为"打断"。
 * @return qosa_bool_t QOSA_TRUE 表示已触发（调用方应立即结束当前状态处理）。
 */
static qosa_bool_t car_try_dispatch(qosa_bool_t during_motion)
{
    qosa_int32_t stable_angle = 0;

    if (car_ring_stable(&stable_angle) != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }

    if (during_motion == QOSA_TRUE)
    {
        qosa_int32_t delta = 0;

        /* 运动中只有方位确实变了才算新声源，否则直行时角度不变会不断自我打断。 */
        if (g_car_ctx.active_valid != QOSA_TRUE)
        {
            return QOSA_FALSE;
        }
        delta = car_angle_diff(g_car_ctx.active_tenths, stable_angle);
        if ((delta > -(qosa_int32_t)(CAR_CFG_BARGE_DELTA_DEG * 10)) &&
            (delta < (qosa_int32_t)(CAR_CFG_BARGE_DELTA_DEG * 10)))
        {
            return QOSA_FALSE;
        }

        APP_LOGI("[ctrl][barge] new source during motion, angle=%d.%d deg, restart cycle",
                 (int)(stable_angle / 10), (int)(stable_angle % 10));
    }
    else
    {
        APP_LOGI("[ctrl][stable] %d frames within %d.%d deg, angle=%d.%d deg", (int)CAR_CFG_STABLE_FRAMES,
                 (int)(CAR_CFG_STABLE_SPREAD_TENTHS / 10), (int)(CAR_CFG_STABLE_SPREAD_TENTHS % 10),
                 (int)(stable_angle / 10), (int)(stable_angle % 10));
    }

    car_dispatch(stable_angle, QOSA_TRUE);
    car_ring_reset();
    return QOSA_TRUE;
}

/**
 * @brief 按 CAR_CFG_TICK_MS 周期推进一步状态机。
 */
static void car_step(void)
{
    qosa_int32_t angle_tenths = 0;
    qosa_bool_t  new_frame = QOSA_FALSE;

    /* 每个节拍都排空串口并缓存最新角度。 */
    car_sound_uart_poll();
    if (car_sound_uart_take_frame(&angle_tenths) == QOSA_TRUE)
    {
        g_car_ctx.angle_tenths = angle_tenths;
        g_car_ctx.angle_ms = app_now_ms();
        g_car_ctx.angle_valid = QOSA_TRUE;
        new_frame = QOSA_TRUE;
    }

    /* 动作周期内到达的帧也进缓存：只有声源确实改变（凑满合格帧）才打断。 */
    if ((new_frame == QOSA_TRUE) && (g_car_ctx.state != CAR_ST_IDLE) && (g_car_ctx.state != CAR_ST_COOLDOWN))
    {
        car_ring_push(g_car_ctx.angle_tenths);
        if ((g_car_ctx.mode == CAR_MODE_AUTO) && (car_try_dispatch(QOSA_TRUE) == QOSA_TRUE))
        {
            return;
        }
    }

    switch (g_car_ctx.state)
    {
    case CAR_ST_IDLE:
        if (new_frame == QOSA_TRUE)
        {
            car_ring_push(g_car_ctx.angle_tenths);
        }
        if (g_car_ctx.mode == CAR_MODE_AUTO)
        {
            (void)car_try_dispatch(QOSA_FALSE);
        }
        break;

    case CAR_ST_TURN:
        if (app_ms_reached(g_car_ctx.state_ms, g_car_ctx.state_ms_max) == QOSA_TRUE)
        {
            car_send(CAR_CFG_STOP_BYTE);
            car_enter(CAR_ST_SETTLE, CAR_CFG_TURN_SETTLE_MS);
        }
        break;

    case CAR_ST_SETTLE:
        if (app_ms_reached(g_car_ctx.state_ms, g_car_ctx.state_ms_max) == QOSA_TRUE)
        {
            car_forward();
        }
        break;

    case CAR_ST_FORWARD:
        if (app_ms_reached(g_car_ctx.state_ms, g_car_ctx.state_ms_max) == QOSA_TRUE)
        {
            APP_LOGI("[ctrl][fwd] duration reached, stop");
            car_finish_cycle();
        }
        break;

    case CAR_ST_REVERSE:
        if (app_ms_reached(g_car_ctx.state_ms, g_car_ctx.state_ms_max) == QOSA_TRUE)
        {
            APP_LOGI("[ctrl][back] duration reached, stop");
            car_finish_cycle();
        }
        break;

    case CAR_ST_COOLDOWN:
        /* 冷却期间到达的角度帧只更新缓存，不触发动作，等模块稳定后再由 IDLE 触发。 */
        if (app_ms_reached(g_car_ctx.state_ms, g_car_ctx.state_ms_max) == QOSA_TRUE)
        {
            APP_LOGI("[ctrl][cool] ready for next cycle");
            car_ring_reset();
            car_enter(CAR_ST_IDLE, 0);
        }
        break;

    default:
        car_enter(CAR_ST_IDLE, 0);
        break;
    }
}

/* 处理来自其它任务的一次性请求。 */
/**
 * @brief 处理来自其它任务的一次性请求。
 *
 * 所有状态写入都集中在控制任务内完成，其它任务只通过队列投递请求，避免跨任务改状态。
 *
 * @param[in] req 待处理的请求。
 * @return void
 */
static void car_handle_req(const car_req_t *req)
{
    switch (req->kind)
    {
    case CAR_REQ_SEEK:
        /* 优先用"用户起声时锁存的角度"，没有锁存或已过期才退化为最新角度。 */
        if (car_latch_fresh() == QOSA_TRUE)
        {
            car_dispatch(g_car_ctx.latch_tenths, QOSA_TRUE);
        }
        else if (car_angle_fresh() == QOSA_TRUE)
        {
            car_dispatch(g_car_ctx.angle_tenths, QOSA_TRUE);
        }
        else
        {
            /* 受理时已校验过方向；排队期间过期则只记日志，不再反馈。 */
            APP_LOGW("[ctrl][seek] direction expired before execution, skip");
        }
        break;

    case CAR_REQ_CYCLE:
        car_dispatch(req->arg, QOSA_FALSE);
        break;

    case CAR_REQ_REVERSE:
        car_backward();
        break;

    case CAR_REQ_LATCH:
        if (car_angle_fresh() != QOSA_TRUE)
        {
            APP_LOGW("[ctrl][latch] no fresh angle, latch cleared");
            g_car_ctx.latch_valid = QOSA_FALSE;
            break;
        }
        g_car_ctx.latch_tenths = g_car_ctx.angle_tenths;
        g_car_ctx.latch_ms = app_now_ms();
        g_car_ctx.latch_valid = QOSA_TRUE;
        APP_LOGI("[ctrl][latch] sound angle latched: %d.%d deg", (int)(g_car_ctx.latch_tenths / 10),
                 (int)(g_car_ctx.latch_tenths % 10));
        break;

    case CAR_REQ_MODE:
        if ((car_mode_e)req->arg == g_car_ctx.mode)
        {
            break;
        }
        g_car_ctx.mode = (car_mode_e)req->arg;
        APP_LOGI("[ctrl][mode] -> %s", (g_car_ctx.mode == CAR_MODE_AUTO) ? "auto" : "manual");
        if ((g_car_ctx.mode == CAR_MODE_MANUAL) && (g_car_ctx.state != CAR_ST_IDLE))
        {
            car_stop_now();
        }
        break;

    case CAR_REQ_SPEED:
        {
            /* 加减速非幂等，不重发。 */
            qosa_uint8_t byte = (qosa_uint8_t)req->arg;
            if (car_uno_uart_send(&byte, 1) != 0)
            {
                APP_LOGE("[ctrl][tx] '%c' enqueue failed", (char)byte);
            }
        }
        break;

    case CAR_REQ_STOP:
        car_stop_now();
        break;

    default:
        break;
    }
}

/**
 * @brief 控制任务主循环：先排空请求队列，再推进一次状态机。
 *
 * @param[in] argv 未使用。
 * @return void
 */
static void car_task(void *argv)
{
    car_req_t req = {0};

    QOSA_UNUSED(argv);

    while (1)
    {
        while (qosa_msgq_wait(g_car_ctx.queue, (qosa_uint8_t *)&req, sizeof(req), 0) == QOSA_OK)
        {
            car_handle_req(&req);
        }
        car_step();
        qosa_task_sleep_ms(CAR_CFG_TICK_MS);
    }
}

/**
 * @brief 把请求投递到控制任务队列（非阻塞）。
 *
 * @param[in] kind 请求类型。
 * @param[in] arg  请求参数，含义由请求类型决定。
 * @return int CAR_RESULT_OK 表示已入队，负值为 car_result_e 错误码。
 */
static int car_post(car_req_kind_e kind, qosa_int32_t arg)
{
    car_req_t req = {0};

    if (g_car_ctx.queue == QOSA_NULL)
    {
        return CAR_ERROR_UNAVAILABLE;
    }
    req.kind = kind;
    req.arg = arg;
    if (qosa_msgq_release(g_car_ctx.queue, sizeof(req), (qosa_uint8_t *)&req, QOSA_NO_WAIT) != QOSA_OK)
    {
        APP_LOGW("[ctrl] request queue full, drop %d", (int)kind);
        return CAR_ERROR_QUEUE_FULL;
    }
    return CAR_RESULT_OK;
}

/* 运动类请求的受理前置检查：控制任务与 UNO 串口必须可用。 */
/**
 * @brief 投递需要动作硬件的请求，先做可用性检查。
 *
 * @param[in] kind 请求类型。
 * @param[in] arg  请求参数。
 * @return int CAR_RESULT_OK 表示已入队，负值为 car_result_e 错误码。
 */
static int car_post_motion(car_req_kind_e kind, qosa_int32_t arg)
{
    if ((g_car_ctx.task == QOSA_NULL) || (car_uno_uart_is_ready() != QOSA_TRUE))
    {
        APP_LOGE("[ctrl] request rejected: control or UNO unavailable");
        return CAR_ERROR_UNAVAILABLE;
    }
    return car_post(kind, arg);
}

/** 初始化串口并启动控制任务；详见头文件说明。 */
int car_control_start(void)
{
    if (g_car_ctx.task != QOSA_NULL)
    {
        return 0;
    }

    if (car_sound_uart_init() != 0)
    {
        APP_LOGW("[ctrl][init] sound uart unavailable, angle frames will be ignored");
    }
    if (car_uno_uart_init() != 0)
    {
        APP_LOGW("[ctrl][init] uno uart unavailable, commands will fail");
    }

    if (qosa_msgq_create(&g_car_ctx.queue, sizeof(car_req_t), 8) != QOSA_OK)
    {
        APP_LOGE("[ctrl][init] queue create failed");
        g_car_ctx.queue = QOSA_NULL;
        return -1;
    }

    g_car_ctx.state = CAR_ST_IDLE;
    g_car_ctx.state_ms = app_now_ms();
    g_car_ctx.state_ms_max = 0;
    g_car_ctx.angle_valid = QOSA_FALSE;
    g_car_ctx.latch_valid = QOSA_FALSE;
    g_car_ctx.mode = CAR_MODE_AUTO;

    if (qosa_task_create(&g_car_ctx.task, CAR_CFG_CTRL_TASK_STACK, CAR_CFG_CTRL_TASK_PRIO, "car_ctrl", car_task,
                         QOSA_NULL) != QOSA_OK)
    {
        APP_LOGE("[ctrl][init] task create failed");
        g_car_ctx.task = QOSA_NULL;
        (void)qosa_msgq_delete(g_car_ctx.queue);
        g_car_ctx.queue = QOSA_NULL;
        return -1;
    }

    APP_LOGI("[ctrl][init] task started, mode=%s tick=%dms deadzone=%d deg turn_max=%dms fwd=%dms stable=%d/%ddeg",
             (g_car_ctx.mode == CAR_MODE_AUTO) ? "auto" : "manual", (int)CAR_CFG_TICK_MS,
             (int)CAR_CFG_DEAD_ZONE_DEG, (int)CAR_CFG_TURN_MS_MAX, (int)CAR_CFG_FORWARD_MS,
             (int)CAR_CFG_STABLE_FRAMES, (int)CAR_CFG_STABLE_SPREAD_DEG);
    return 0;
}

/**
 * @brief 切换工作模式（投递给控制任务执行）。
 *
 * @param[in] mode 目标模式。
 * @return void
 */
void car_control_set_mode(car_mode_e mode)
{
    (void)car_post(CAR_REQ_MODE, (qosa_int32_t)mode);
}

/**
 * @brief 查询当前工作模式。
 *
 * @return car_mode_e 当前模式。
 */
car_mode_e car_control_get_mode(void)
{
    return g_car_ctx.mode;
}

/**
 * @brief 取最近一帧声源角度的快照。
 *
 * 只读取本机缓存，不会把角度外发。
 *
 * @param[out] angle_tenths 输出角度，单位 0.1 度，[0, 3600)；可为 QOSA_NULL。
 * @return qosa_bool_t QOSA_TRUE 表示缓存仍在有效期内。
 */
qosa_bool_t car_control_sound_angle(qosa_int32_t *angle_tenths)
{
    if (car_angle_fresh() != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    if (angle_tenths != QOSA_NULL)
    {
        *angle_tenths = g_car_ctx.angle_tenths;
    }
    return QOSA_TRUE;
}

/**
 * @brief 锁存当前声源角度作为一次循声的朝向基准。
 *
 * 锁存动作交给控制任务执行，保证锁存状态只由单一任务写入。
 *
 * @return qosa_bool_t QOSA_TRUE 表示请求已投递且当前有可用角度。
 */
qosa_bool_t car_control_latch_sound_angle(void)
{
    /* 锁存动作本身交给控制任务执行，保证锁存状态只由单一任务写入。 */
    if (car_post(CAR_REQ_LATCH, 0) != CAR_RESULT_OK)
    {
        return QOSA_FALSE;
    }
    return car_angle_fresh();
}

/**
 * @brief 读取锁存的声源角度。
 *
 * @param[out] angle_tenths 输出角度，单位 0.1 度，[0, 3600)；可为 QOSA_NULL。
 * @return qosa_bool_t QOSA_TRUE 表示锁存角度仍有效。
 */
qosa_bool_t car_control_latched_angle(qosa_int32_t *angle_tenths)
{
    if (car_latch_fresh() != QOSA_TRUE)
    {
        return QOSA_FALSE;
    }
    if (angle_tenths != QOSA_NULL)
    {
        *angle_tenths = g_car_ctx.latch_tenths;
    }
    return QOSA_TRUE;
}

/**
 * @brief 把错误码转换为可读的原因文本，便于日志定位。
 *
 * @param[in] result 错误码。
 * @return const char* 静态字符串，调用方不应释放。
 */
const char *car_control_result_reason(car_result_e result)
{
    switch (result)
    {
    case CAR_RESULT_OK: return "ok";
    case CAR_ERROR_INVALID_COMMAND: return "invalid car command";
    case CAR_ERROR_UNAVAILABLE: return "car control or UNO UART unavailable";
    case CAR_ERROR_QUEUE_FULL: return "car command queue full";
    case CAR_ERROR_NO_DIRECTION: return "no sound direction available";
    default: return "unknown car error";
    }
}

/**
 * @brief 按锁存（无锁存时退化为最新）的声源角度执行一次动作周期。
 *
 * 本函数立即返回，实际动作由控制任务执行。
 *
 * @return int CAR_RESULT_OK 表示已入队，负值为 car_result_e 错误码。
 */
int car_control_seek_forward(void)
{
    if ((car_latch_fresh() != QOSA_TRUE) && (car_angle_fresh() != QOSA_TRUE))
    {
        APP_LOGW("[ctrl][seek] rejected: no sound direction available");
        return CAR_ERROR_NO_DIRECTION;
    }
    return car_post_motion(CAR_REQ_SEEK, 0);
}

/**
 * @brief 按给定方向执行动作，会取代正在进行的周期。
 *
 * 指令集合与 UNO 固件一致：
 *   F/A 前进：直接前进 CAR_CFG_FORWARD_MS 后停车（等同角度 0）；
 *   R/L 右转/左转：按 90/270 度对准后前进，与自动循声周期一致；
 *   B 后退：不转向，直接倒车 CAR_CFG_FORWARD_MS 后停车；
 *   S 停车：立即停车；+/- 加减速：立即下发，不改变运动状态。
 *
 * @param[in] cmd 指令字符。
 * @return int CAR_RESULT_OK 表示已入队，负值为 car_result_e 错误码。
 */
int car_control_move(char cmd)
{
    switch (cmd)
    {
    case 'F': case 'A': return car_post_motion(CAR_REQ_CYCLE, 0);
    case 'R': return car_post_motion(CAR_REQ_CYCLE, 900);
    case 'B': return car_post_motion(CAR_REQ_REVERSE, 0);
    case 'L': return car_post_motion(CAR_REQ_CYCLE, 2700);
    case 'S': return car_post_motion(CAR_REQ_STOP, 0);
    case '+': case '-': return car_post_motion(CAR_REQ_SPEED, (qosa_int32_t)cmd);
    default:
        APP_LOGW("[ctrl][move] invalid command '%c'", cmd);
        return CAR_ERROR_INVALID_COMMAND;
    }
}

/**
 * @brief 取消动作周期并下发停车。
 *
 * @return int CAR_RESULT_OK 表示已入队，负值为 car_result_e 错误码。
 */
int car_control_stop(void)
{
    return car_post(CAR_REQ_STOP, 0);
}