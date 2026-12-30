/**
 * @file log_ring.h
 * @brief 飞控日志单生产者/单消费者环形缓冲。
 *
 * @details
 * 飞控任务每周期只写一条定长二进制记录，诊断任务在低优先级下取出并格式化
 * 输出到 UART，控制环因此不受串口速率影响。缓冲满时丢弃新记录并计数，
 * 不阻塞生产者。仅适用于单核、单生产者、单消费者场景。
 */

#ifndef DRONE_DIAG_LOG_RING_H
#define DRONE_DIAG_LOG_RING_H

#include "flight/controller.h"

#define DRONE_LOG_RING_CAPACITY 128u

/** 一条飞控日志记录。整数缩放避免依赖 %f 格式化。 */
typedef struct {
    unsigned int t_ms;           /**< 系统毫秒时间 */
    short gyro[3];               /**< 校准后的角速度，单位 mrad/s */
    short rates[3];              /**< 低通后的角速度，单位 mrad/s */
    short quat[4];               /**< 姿态四元数 w/x/y/z，单位 1/10000 */
    short command[3];            /**< 遥控 roll/pitch/throttle，单位千分之一 */
    unsigned short motors[4];    /**< RL/RR/FR/FL 推力，单位千分之一 */
    unsigned char dt_ms;         /**< 与上一条样本的间隔，单位 ms，封顶 255 */
    unsigned char flags;         /**< bit0 解锁，bit1 IMU 就绪，bit2 仅陀螺仪模式 */
    drone_controller_snapshot_t snapshot;
} drone_log_record_t;

/** 环形缓冲状态。 */
typedef struct {
    drone_log_record_t records[DRONE_LOG_RING_CAPACITY];  /**< 记录存储 */
    volatile unsigned int head;                           /**< 生产者写位置 */
    volatile unsigned int tail;                           /**< 消费者读位置 */
    volatile unsigned int drops;                          /**< 缓冲满丢弃的记录数 */
} drone_log_ring_t;

/**
 * @brief 清空缓冲区与丢弃计数。
 *
 * @param ring 环形缓冲。
 * @note 仅在生产者和消费者都不访问时调用。
 */
void drone_log_ring_reset(drone_log_ring_t *ring);

/**
 * @brief 生产者写入一条记录。
 *
 * @param ring 环形缓冲。
 * @param record 待写入记录。
 * @return 0 表示成功，-1 表示缓冲已满（记录被丢弃）。
 */
int drone_log_ring_push(drone_log_ring_t *ring, const drone_log_record_t *record);

/**
 * @brief 消费者取出一条记录。
 *
 * @param ring 环形缓冲。
 * @param record 输出记录。
 * @return 1 表示取到记录，0 表示缓冲为空。
 */
int drone_log_ring_pop(drone_log_ring_t *ring, drone_log_record_t *record);

#endif
