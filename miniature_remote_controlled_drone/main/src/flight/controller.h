/**
 * @file controller.h
 * @brief 姿态控制器接口。
 *
 * @details
 * 把遥控指令和姿态误差转换成四路电机输出，包含油门死区与倾角限幅。
 */

#ifndef DRONE_FLIGHT_CONTROLLER_H
#define DRONE_FLIGHT_CONTROLLER_H

#include "flight/estimate.h"
#include "flight/mixer.h"
#include "flight/pid.h"
#include "flight/safety.h"

/** 三轴角速度控制器状态与可调参数。 */
typedef struct {
    drone_pid_t roll_rate;    /**< 横滚角速度环 */
    drone_pid_t pitch_rate;   /**< 俯仰角速度环 */
    drone_pid_t yaw_rate;     /**< 偏航角速度环 */
    float angle_p_rp;         /**< 横滚/俯仰角度环 P，单位 (rad/s)/rad */
    float angle_p_yaw;        /**< 偏航角度环 P */
    float tilt_max;           /**< 摇杆满量程对应的倾角，单位 rad */
    float trim_roll;          /**< 横滚配平角，单位 rad，叠加到目标倾角 */
    float trim_pitch;         /**< 俯仰配平角，单位 rad */
    float pitch_torque_offset; /**< 叠加到俯仰力矩的固定偏置，负值抬头 */
    float roll_torque_offset; /**< 叠加到横滚力矩的固定偏置，负值加大右侧电机 */
    float integral_throttle;  /**< 油门低于此值时 roll/pitch 积分清零，0 为禁用 */
    float yaw_target;         /**< 锁定的偏航目标角，用于抑制漂移 */
    int yaw_valid;            /**< 1 表示 yaw_target 有效 */
} drone_controller_t;

typedef struct {
    float pid[3][3];
    float raw_motors[DRONE_MOTOR_COUNT];
    unsigned int clip_low;
    unsigned int clip_high;
    int active;
    int mixer_valid;
} drone_controller_snapshot_t;

void drone_controller_snapshot(const drone_controller_t *controller, const drone_control_frame_t *frame,
                               int armed, drone_controller_snapshot_t *snapshot);

/**
 * @brief 初始化三轴角速度 PID 与偏航目标。
 *
 * @param controller 待初始化的控制器。
 */
void drone_controller_init(drone_controller_t *controller);

/**
 * @brief 清除三轴 PID 历史并作废偏航目标，保留增益与配平参数。
 *
 * @param controller 控制器状态。
 */
void drone_controller_reset(drone_controller_t *controller);

/**
 * @brief 计算姿态自稳所需的四路电机输出。
 *
 * @param controller 控制器状态。
 * @param estimate 当前姿态估计。
 * @param frame 遥控控制帧。
 * @param armed 解锁标志。
 * @param dt 控制周期，单位秒。
 * @param motors 四路电机输出。
 * @return 0 表示已输出，-1 表示输入非法。
 * @note 未解锁或油门低于 5% 时不做姿态闭环，只输出 BOARD_MOTOR_IDLE_THRUST。
 */
int drone_controller_step(drone_controller_t *controller, const drone_estimator_t *estimate,
                          const drone_control_frame_t *frame, int armed, float dt,
                          float motors[DRONE_MOTOR_COUNT]);

#endif