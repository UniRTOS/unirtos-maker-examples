/**
 * @file diag.h
 * @brief 诊断任务：UART 命令收发、状态打印与日志输出。
 *
 * @details
 * 诊断任务以 BELOW_NORMAL 优先级运行；可选 UART1 的读写由它独占。飞控任务只通过
 * 两个队列与它交互：从请求队列取命令，向消息队列投递静态文本或数据快照；
 * 高频日志走无锁环形缓冲。这样串口速率、snprintf 和浮点三角函数的开销都不会
 * 落在控制环里。
 */

#ifndef DRONE_DIAG_H
#define DRONE_DIAG_H

#include "drivers/calibration_uart.h"
#include "diag/log_ring.h"

#define DRONE_DIAG_PARAM_MAX 26u

/** PS 命令所需的状态快照。 */
typedef struct {
    float quat[4];                 /**< 姿态四元数 w/x/y/z */
    float accel_bias[3];           /**< 加速度偏置，m/s^2 */
    float accel_scale[3];          /**< 加速度比例 */
    float gyro_bias[3];            /**< 陀螺仪零偏，rad/s */
    int imu_ready;                 /**< IMU 驱动就绪 */
    int accel_ready;               /**< 六面校准完成 */
    int gyro_ready;                /**< 陀螺仪零偏完成 */
    unsigned int who_am_i;         /**< 芯片 ID */
    unsigned int timing_intervals; /**< 样本间隔数 */
    unsigned int timing_avg_us;    /**< 平均间隔，微秒（由毫秒累计换算） */
    unsigned int timing_max_ms;    /**< 最大间隔，ms */
    unsigned int timing_overruns;  /**< 间隔 >= 8 ms 次数 */
    unsigned int timing_invalid;   /**< 间隔为 0 或 >= 100 ms 次数 */
    int temperature_c10;           /**< IMU 温度，0.1 摄氏度 */
    unsigned int link_frames;      /**< 已接受控制帧数 */
    unsigned int link_gap_max_ms;  /**< 相邻控制帧最大间隔 */
    unsigned int link_gaps_over_2s;/**< 相邻间隔超过 2 秒的次数 */
    unsigned int disarm_count;     /**< 解锁→上锁次数 */
    int disarm_reason;             /**< 最近一次上锁原因 drone_disarm_reason_t */
    int imu_fault;                 /**< 最近一次 IMU 健康失效原因 DRONE_IMU_FAULT_* */
    unsigned int imu_spi_errors;   /**< 采样 SPI 传输失败次数 */
    unsigned int imu_zero_reads;   /**< 采样六轴全零次数 */
    unsigned int imu_config_lost;  /**< 配置回读不符次数 */
    unsigned int imu_fifo_overflows; /**< FIFO 写满清空次数 */
    unsigned int imu_samples;      /**< 已处理的 1 kHz 样本数 */
} drone_diag_pose_t;

/**
 * @brief 创建请求/消息队列与诊断任务。
 *
 * @return 0 表示成功，-1 表示 UART 未就绪或资源创建失败。
 * @note UART1 由板级配置决定是否启用；诊断任务不依赖 UART 初始化。
 */
int drone_diag_start(void);

/**
 * @brief 飞控任务非阻塞取出一条串口请求。
 *
 * @param request 输出请求。
 * @return 1 表示取到，0 表示无请求。
 */
int drone_diag_poll_request(drone_uart_request_t *request);

void drone_diag_console_enable(void);
void drone_diag_console_clear(void);

/**
 * @brief 投递一段静态文本，由诊断任务输出。
 *
 * @param text 必须是生命周期为整个程序的字符串（通常为字面量）。
 */
void drone_diag_text(const char *text);

/**
 * @brief 投递 PS 状态快照。
 *
 * @param pose 快照。
 */
void drone_diag_pose(const drone_diag_pose_t *pose);

/**
 * @brief 投递全部调参参数的当前值，由诊断任务按参数表打印。
 *
 * @param values 参数值数组，按 drone_tuning 编号排列。
 * @param count 参数个数，超过 DRONE_DIAG_PARAM_MAX 时截断。
 */
void drone_diag_params(const float *values, unsigned int count);

/**
 * @brief 投递一次 PV 的结果。
 *
 * @param index 参数编号，-1 表示名称不存在。
 * @param code DRONE_TUNING_* 返回码。
 * @param value 修改后的当前值。
 */
void drone_diag_param_result(int index, int code, float value);

/**
 * @brief 投递一次解锁状态跳变，由诊断任务输出 EV 行。
 *
 * @param now_ms 跳变时刻。
 * @param armed 1 表示刚解锁，0 表示刚上锁，2 表示失联缓降开始。
 * @param reason 上锁或缓降原因 drone_disarm_reason_t。
 * @param imu_fault IMU 健康失效原因 DRONE_IMU_FAULT_*。
 */
void drone_diag_arm_event(unsigned int now_ms, int armed, int reason, int imu_fault);

/**
 * @brief 投递一次 IMU 采样/配置故障，由诊断任务输出 EV 行。
 *
 * @param now_ms 故障时刻。
 * @param spi_errors SPI 传输失败累计。
 * @param zero_reads 六轴全零累计。
 * @param config_lost 配置回读不符累计。
 * @param reg 最近出错寄存器。
 * @param platform_error 最近平台错误码。
 */
void drone_diag_imu_fail(unsigned int now_ms, unsigned int spi_errors, unsigned int zero_reads,
                         unsigned int config_lost, unsigned int reg, int platform_error);

/**
 * @brief 获取飞控日志环形缓冲。
 *
 * @return 全局唯一的环形缓冲。
 */
drone_log_ring_t *drone_diag_log_ring(void);

#endif
