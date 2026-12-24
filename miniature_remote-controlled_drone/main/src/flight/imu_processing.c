/**
 * @file imu_processing.c
 * @brief IMU 数据处理与校准实现。
 *
 * @details
 * 负责三件事：把原始样本按安装矩阵转换到机体坐标、维护六面加速度校准的
 * 偏置与比例、在静止且正立时累积陀螺仪零偏。六面校准要求每个姿态面的重力
 * 方向正确且模长接近 1 g，正反对应轴的跨度需接近 2 g，否则判定采集失败。
 */

#include "flight/imu_processing.h"
#include "board_config.h"

#if (BOARD_IMU_M00 * BOARD_IMU_M00 + BOARD_IMU_M01 * BOARD_IMU_M01 + BOARD_IMU_M02 * BOARD_IMU_M02 != 1) || \
    (BOARD_IMU_M10 * BOARD_IMU_M10 + BOARD_IMU_M11 * BOARD_IMU_M11 + BOARD_IMU_M12 * BOARD_IMU_M12 != 1) || \
    (BOARD_IMU_M20 * BOARD_IMU_M20 + BOARD_IMU_M21 * BOARD_IMU_M21 + BOARD_IMU_M22 * BOARD_IMU_M22 != 1) || \
    (BOARD_IMU_M00 * BOARD_IMU_M10 + BOARD_IMU_M01 * BOARD_IMU_M11 + BOARD_IMU_M02 * BOARD_IMU_M12 != 0) || \
    (BOARD_IMU_M00 * BOARD_IMU_M20 + BOARD_IMU_M01 * BOARD_IMU_M21 + BOARD_IMU_M02 * BOARD_IMU_M22 != 0) || \
    (BOARD_IMU_M10 * BOARD_IMU_M20 + BOARD_IMU_M11 * BOARD_IMU_M21 + BOARD_IMU_M12 * BOARD_IMU_M22 != 0) || \
    (BOARD_IMU_M00 * (BOARD_IMU_M11 * BOARD_IMU_M22 - BOARD_IMU_M12 * BOARD_IMU_M21) - \
     BOARD_IMU_M01 * (BOARD_IMU_M10 * BOARD_IMU_M22 - BOARD_IMU_M12 * BOARD_IMU_M20) + \
     BOARD_IMU_M02 * (BOARD_IMU_M10 * BOARD_IMU_M21 - BOARD_IMU_M11 * BOARD_IMU_M20) != 1)
#error Invalid IMU rotation matrix
#endif

#define DRONE_ACCEL_SCALE (9.80665f / 8192.0f)
#define DRONE_GYRO_SCALE (0.01745329252f / 16.4f)
#define DRONE_GRAVITY 9.80665f
#define DRONE_ACCEL_FACE_MASK ((1u << DRONE_ACCEL_FACE_COUNT) - 1u)

/**
 * @brief 初始化六面加速度计校准的极值和面标记。
 *
 * @details
 * 最小值置为大正数、最大值置为大负数，使第一次采样即可覆盖；
 * 面标记清零表示尚未采集任何姿态。
 *
 * @param calibration 六面校准状态。
 */
void drone_accel_calibration_init(drone_accel_calibration_t *calibration)
{
    drone_accel_calibration_t initial = { { 1000000.0f, 1000000.0f, 1000000.0f },
                                          { -1000000.0f, -1000000.0f, -1000000.0f }, 0u };
    if (calibration) *calibration = initial;
}

/**
 * @brief 校验并记录一个姿态面的平均重力向量。
 *
 * @details
 * 同一个面重复提交会被拒绝；重力模长必须落在 0.75 g 至 1.25 g 之间；
 * 目标轴分量必须大于 0.8 g 且方向正确；另外两轴需接近 0（+/-2.5 m/s^2），
 * 以确认机身确实摆正而不是随手拿着。通过后更新该轴的最小/最大值。
 *
 * @param calibration 六面校准状态。
 * @param face 当前姿态面编号。
 * @param average_accel 该面平均加速度，已转换到机体坐标，单位 m/s^2。
 * @return 0 表示接受，-1 表示重复、方向错误或模长异常。
 */
int drone_accel_calibration_add_face(drone_accel_calibration_t *calibration,
                                     drone_accel_face_e face, drone_vector_t average_accel)
{
    float components[3] = { average_accel.x, average_accel.y, average_accel.z };
    float magnitude_squared;
    unsigned int axis;
    int direction;
    unsigned int bit;
    if (!calibration || face < 0 || face >= DRONE_ACCEL_FACE_COUNT) return -1;
    bit = 1u << (unsigned int)face;
    if (calibration->face_mask & bit) return -1;
    magnitude_squared = average_accel.x * average_accel.x + average_accel.y * average_accel.y +
                        average_accel.z * average_accel.z;
    if (!(magnitude_squared > 0.75f * 0.75f * DRONE_GRAVITY * DRONE_GRAVITY &&
          magnitude_squared < 1.25f * 1.25f * DRONE_GRAVITY * DRONE_GRAVITY)) return -1;
    axis = (unsigned int)face / 2u;
    direction = (face & 1) ? -1 : 1;
    if (!(components[axis] * (float)direction > 0.8f * DRONE_GRAVITY)) return -1;
    for (unsigned int index = 0; index < 3u; ++index) {
        if (index != axis && !(components[index] > -2.5f && components[index] < 2.5f)) return -1;
    }
    if (average_accel.x < calibration->minimum.x) calibration->minimum.x = average_accel.x;
    if (average_accel.y < calibration->minimum.y) calibration->minimum.y = average_accel.y;
    if (average_accel.z < calibration->minimum.z) calibration->minimum.z = average_accel.z;
    if (average_accel.x > calibration->maximum.x) calibration->maximum.x = average_accel.x;
    if (average_accel.y > calibration->maximum.y) calibration->maximum.y = average_accel.y;
    if (average_accel.z > calibration->maximum.z) calibration->maximum.z = average_accel.z;
    calibration->face_mask |= bit;
    return 0;
}

/**
 * @brief 由六面极值计算加速度计偏置与比例。
 *
 * @details
 * 六个面必须全部采集完成。每个轴要求最大值与最小值之差落在
 * 15 至 24.5 m/s^2（约 2 g），否则说明摆动幅度不对或某面数据错误。
 * 偏置取中点，比例按 2 g 与实测跨度之比计算。
 *
 * @param accel_calibration 六面校准状态。
 * @param imu_calibration 接收偏置与比例；同时置位 accel_ready。
 * @return 0 表示成功，-1 表示面未采全或跨度异常。
 */
int drone_accel_calibration_finish(const drone_accel_calibration_t *accel_calibration,
                                   drone_imu_calibration_t *imu_calibration)
{
    float ranges[3];
    float minimums[3];
    float maximums[3];
    float *biases[3];
    float *scales[3];
    if (!accel_calibration || !imu_calibration || accel_calibration->face_mask != DRONE_ACCEL_FACE_MASK) return -1;
    ranges[0] = accel_calibration->maximum.x - accel_calibration->minimum.x;
    ranges[1] = accel_calibration->maximum.y - accel_calibration->minimum.y;
    ranges[2] = accel_calibration->maximum.z - accel_calibration->minimum.z;
    minimums[0] = accel_calibration->minimum.x;
    minimums[1] = accel_calibration->minimum.y;
    minimums[2] = accel_calibration->minimum.z;
    maximums[0] = accel_calibration->maximum.x;
    maximums[1] = accel_calibration->maximum.y;
    maximums[2] = accel_calibration->maximum.z;
    biases[0] = &imu_calibration->accel_bias.x;
    biases[1] = &imu_calibration->accel_bias.y;
    biases[2] = &imu_calibration->accel_bias.z;
    scales[0] = &imu_calibration->accel_scale.x;
    scales[1] = &imu_calibration->accel_scale.y;
    scales[2] = &imu_calibration->accel_scale.z;
    for (unsigned int axis = 0; axis < 3u; ++axis) {
        float scale;
        if (!(ranges[axis] > 15.0f && ranges[axis] < 24.5f)) return -1;
        scale = (2.0f * DRONE_GRAVITY) / ranges[axis];
        *biases[axis] = (maximums[axis] + minimums[axis]) * 0.5f;
        *scales[axis] = scale;
    }
    imu_calibration->accel_ready = 1;
    return 0;
}

/**
 * @brief 重置全部 IMU 校准参数。
 *
 * @details
 * 加速度比例初始为 1，表示不做缩放；六面结果一并清除。
 * 只希望重新采集陀螺仪偏置时，应改用 drone_gyro_calibration_reset()。
 *
 * @param calibration 校准状态。
 */
void drone_imu_calibration_init(drone_imu_calibration_t *calibration)
{
    drone_imu_calibration_t initial = { 0 };
    *calibration = initial;
    calibration->accel_scale.x = 1.0f;
    calibration->accel_scale.y = 1.0f;
    calibration->accel_scale.z = 1.0f;
}

/**
 * @brief 只重置陀螺仪偏置采样，保留六面加速度校准结果。
 *
 * @details
 * 静止判据不满足（例如机身仍倒置）时会反复调用本函数；若改用全量
 * 初始化，刚完成的六面 bias/scale 会被清掉。
 *
 * @param calibration 校准状态。
 */
void drone_gyro_calibration_reset(drone_imu_calibration_t *calibration)
{
    if (!calibration) return;
    calibration->sum.x = calibration->sum.y = calibration->sum.z = 0.0f;
    calibration->bias.x = calibration->bias.y = calibration->bias.z = 0.0f;
    calibration->samples = 0;
    calibration->ready = 0;
}

/**
 * @brief 将原始加速度按安装矩阵转换到机体坐标并换算单位。
 *
 * @param sample 原始 IMU 样本。
 * @param accel 输出加速度，单位 m/s^2。
 * @return 0 表示成功，-1 表示参数为空。
 */
int drone_imu_accel_to_body(const drone_imu_sample_t *sample, drone_vector_t *accel)
{
    if (!sample || !accel) return -1;
    accel->x = (BOARD_IMU_M00 * sample->accel_x + BOARD_IMU_M01 * sample->accel_y + BOARD_IMU_M02 * sample->accel_z) * DRONE_ACCEL_SCALE;
    accel->y = (BOARD_IMU_M10 * sample->accel_x + BOARD_IMU_M11 * sample->accel_y + BOARD_IMU_M12 * sample->accel_z) * DRONE_ACCEL_SCALE;
    accel->z = (BOARD_IMU_M20 * sample->accel_x + BOARD_IMU_M21 * sample->accel_y + BOARD_IMU_M22 * sample->accel_z) * DRONE_ACCEL_SCALE;
    return 0;
}

/**
 * @brief 应用加速度校准、估算陀螺仪偏置并输出机体系数据。
 *
 * @details
 * 先按 BOARD_IMU_Mxx 矩阵旋转到机体坐标，再减去六面得到的偏置并乘以比例。
 * 陀螺仪尚未校准时，要求机身正立、水平、静止（加速度接近 1 g、
 * 横轴接近 0、角速度在 +/-5 deg/s 内）才累积样本；任一条件不满足会
 * 仅重置陀螺仪采样。累积到 DRONE_GYRO_CALIBRATION_SAMPLES 后取均值作为偏置。
 *
 * @param calibration 校准状态。
 * @param sample 原始 IMU 样本。
 * @param accel 输出加速度，单位 m/s^2。
 * @param gyro 输出角速度，单位 rad/s。
 * @return 0 表示陀螺仪已校准并输出了有效数据，-1 表示仍在采样或输入无效。
 */
int drone_imu_process(drone_imu_calibration_t *calibration, const drone_imu_sample_t *sample,
                      drone_vector_t *accel, drone_vector_t *gyro)
{
    drone_vector_t raw_gyro;
    float accel_squared;
    if (!calibration || !sample || !accel || !gyro) return -1;
    if (drone_imu_accel_to_body(sample, accel) != 0) return -1;
    accel->x = (accel->x - calibration->accel_bias.x) * calibration->accel_scale.x;
    accel->y = (accel->y - calibration->accel_bias.y) * calibration->accel_scale.y;
    accel->z = (accel->z - calibration->accel_bias.z) * calibration->accel_scale.z;
    raw_gyro.x = (BOARD_IMU_M00 * sample->gyro_x + BOARD_IMU_M01 * sample->gyro_y + BOARD_IMU_M02 * sample->gyro_z) * DRONE_GYRO_SCALE;
    raw_gyro.y = (BOARD_IMU_M10 * sample->gyro_x + BOARD_IMU_M11 * sample->gyro_y + BOARD_IMU_M12 * sample->gyro_z) * DRONE_GYRO_SCALE;
    raw_gyro.z = (BOARD_IMU_M20 * sample->gyro_x + BOARD_IMU_M21 * sample->gyro_y + BOARD_IMU_M22 * sample->gyro_z) * DRONE_GYRO_SCALE;
    if (!calibration->ready) {
        accel_squared = accel->x * accel->x + accel->y * accel->y + accel->z * accel->z;
        if (!(accel_squared > 77.9f && accel_squared < 116.4f) ||
            !(accel->z > 8.8f) || !(accel->x > -0.5f && accel->x < 0.5f) ||
            !(accel->y > -0.5f && accel->y < 0.5f) ||
            !(raw_gyro.x > -0.0873f && raw_gyro.x < 0.0873f) ||
            !(raw_gyro.y > -0.0873f && raw_gyro.y < 0.0873f) ||
            !(raw_gyro.z > -0.0873f && raw_gyro.z < 0.0873f)) {
            drone_gyro_calibration_reset(calibration);
            return -1;
        }
        calibration->sum.x += raw_gyro.x;
        calibration->sum.y += raw_gyro.y;
        calibration->sum.z += raw_gyro.z;
        if (++calibration->samples < DRONE_GYRO_CALIBRATION_SAMPLES) return -1;
        calibration->bias.x = calibration->sum.x / calibration->samples;
        calibration->bias.y = calibration->sum.y / calibration->samples;
        calibration->bias.z = calibration->sum.z / calibration->samples;
        calibration->ready = 1;
    }
    gyro->x = raw_gyro.x - calibration->bias.x;
    gyro->y = raw_gyro.y - calibration->bias.y;
    gyro->z = raw_gyro.z - calibration->bias.z;
    return 0;
}

/**
 * @brief 用一阶低通把残余角速度并入陀螺仪零偏。
 *
 * @details 等价于原版 gyroBiasFilter.update(raw)：bias += alpha * (raw - bias)，
 * 其中 raw - bias 就是已去零偏的角速度。只应在确认落地静止时调用。
 *
 * @param calibration 校准状态，需已完成初始零偏。
 * @param gyro 已去零偏的角速度，单位 rad/s。
 * @param alpha 低通系数 [0, 1]。
 */
void drone_gyro_bias_track(drone_imu_calibration_t *calibration, drone_vector_t gyro, float alpha)
{
    if (!calibration || !calibration->ready || !(alpha > 0.0f && alpha <= 1.0f)) return;
    calibration->bias.x += alpha * gyro.x;
    calibration->bias.y += alpha * gyro.y;
    calibration->bias.z += alpha * gyro.z;
}