/**
 * @file gimbal_motor.h
 * @brief 云台电机硬件层接口（与遥控器解耦，供手动/自动控制共用）
 */
#pragma once

#include "bsp_can.h"
#include "dj_motor_ctrl.h"

/* 云台总使能开关：注释本行则全部云台电机强制失能/零力矩；取消注释则允许使能 */
#define GIMBAL_ENABLE_SWITCH

/** 云台电机索引枚举 */
typedef enum {
  GIMBAL_MOTOR_SMALL_YAW = 0, /**< 小 yaw（CAN1 GM6020 ID=1） */
  GIMBAL_MOTOR_PITCH = 1,     /**< pitch（CAN1 DM4310 0x10/0x20） */
  GIMBAL_MOTOR_BIG_YAW = 2    /**< 大 yaw（CAN2 DM4310 0x21/0x50） */
} gimbal_motor_index_e;

/**
 * @brief 初始化云台总线绑定与三台云台电机（须在 CAN Start 之前调用）
 * @param can1_motor_bus 发射机构创建的共享 CAN1 大疆电机总线
 * @param can1 CAN1 BSP 设备（pitch DM 电机所在总线）
 * @param can2 CAN2 BSP 设备（大 yaw DM 电机所在总线）
 * @return OK 成功；其他为错误码
 */
err_t gimbal_motor_init(dj_motor_bus_t *can1_motor_bus,
                        STM32CAN_t *can1,
                        STM32CAN_t *can2);

/**
 * @brief 统一停止并失能全部云台电机（小 yaw 发零命令并刷 0x1FF，pitch/大 yaw 失能）
 */
void gimbal_motor_stop_all(void);

/**
 * @brief 统一使能全部云台电机并维持零力矩保活（受 GIMBAL_ENABLE_SWITCH 保护）
 */
void gimbal_motor_enable_zero_torque(void);

/**
 * @brief 获取已注册的小 yaw 大疆电机实例（供上层 PID 设备绑定；未初始化返回 NULL）
 */
dj_motor_t *gimbal_motor_get_small_yaw(void);

/**
 * @brief 刷新小 yaw 所在的 CAN1 0x1FF 控制组（保留同组发射机构摩擦轮槽位）
 * @return OK 成功；其他为错误码
 */
err_t gimbal_motor_flush_small_yaw_group(void);
