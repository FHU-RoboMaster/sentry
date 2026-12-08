/**
 * @file gimbal_control.h
 * @brief 云台控制接口 (DR16 遥控器)
 */
#pragma once

#include "comp_cmd.h"
#include "gimbal_motor.h"
#include "pid_device.h"

typedef struct {
  float small_yaw; /**< 小 yaw 目标（预留，待后续重构控制功能） */
  float pitch;     /**< pitch 目标（预留，待后续重构控制功能） */
  float big_yaw;   /**< 大 yaw 目标（预留，待后续重构控制功能） */
} gimbal_control_command_t;

typedef struct {
  gimbal_control_command_t command;
  uint8_t enabled;
} gimbal_control_state_t;

/**
 * @brief 初始化云台电机 PID 参数
 */
void gimbal_speed_pid_init(void);

/**
 * @brief 获取小 yaw 公共 PID 设备；索引 GIMBAL_MOTOR_SMALL_YAW 返回设备，其余返回 NULL
 * @note 控制前须完成 gimbal_motor_init 和 gimbal_speed_pid_init
 */
pid_device_t *gimbal_get_pid_device(uint8_t motor_index);

/**
 * @brief 云台模式控制（周期调用）
 */
void Gimbal_Mode(void);
