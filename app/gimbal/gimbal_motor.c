/**
 * @file gimbal_motor.c
 * @brief 云台电机硬件层实现（三台电机注册、统一使能/失能保活与状态变化日志）
 */
#include "gimbal_motor.h"
#include "bsp_log.h"

#include <math.h>
#include <stdbool.h>

#include "comp_utils.h"
#include "dm_motor_ctrl.h"
#include "dm_motor_drv.h"

typedef struct {
  STM32CAN_t *can;
  motor_t *motor;
  bool enabled;
  bool startup_disabled;
  uint16_t keepalive_divider;
  uint16_t retry_divider;
} gimbal_dm_channel_t;

/* 云台电机总线与实例（小 yaw 与发射机构共享 CAN1 0x1FF 控制组） */
static dj_motor_bus_t *gimbal_bus;
static dj_motor_t gimbal_motor;
static gimbal_dm_channel_t gimbal_pitch_ch;
static gimbal_dm_channel_t gimbal_big_yaw_ch;

/* 电机与周期配置 */
#define GIMBAL_SMALL_YAW_MOTOR_ID (1U)
#define GIMBAL_FEEDBACK_TIMEOUT_MS (20U)      /* 小 yaw 反馈超时时间（ms） */
#define GIMBAL_DM_KEEPALIVE_DIVIDER (10U)     /* 2 ms 周期下 50 Hz 零力矩保活 */
#define GIMBAL_DM_ENABLE_RETRY_DIVIDER (100U) /* 未收到反馈时 5 Hz 重试使能 */
#define GIMBAL_DM_KEEPALIVE_TIMEOUT_MS (80U)  /* 50 Hz 保活反馈有效窗口（ms） */

/* 最近一轮云台三电机在线/使能观测快照（供变化日志使用） */
static bool gimbal_small_yaw_online_;
static bool gimbal_pitch_enabled_online_;
static bool gimbal_big_yaw_enabled_online_;

/** 更新小 yaw 在线状态并发送零命令（刷新 0x1FF 避免影响发射机构摩擦轮）。 */
static void gimbal_small_yaw_command_zero(void) {
  gimbal_small_yaw_online_ = false;
  if ((gimbal_bus == NULL) || !gimbal_bus->initialized ||
      !gimbal_motor.initialized) {
    return;
  }

  dj_motor_feedback_t feedback;
  const err_t fb_res = dj_motor_get_feedback(&gimbal_motor, &feedback);
  gimbal_small_yaw_online_ =
      (fb_res == OK) && feedback.valid &&
      dj_motor_is_online(&gimbal_motor, HAL_GetTick(),
                         GIMBAL_FEEDBACK_TIMEOUT_MS);

  (void)dj_motor_set_command(&gimbal_motor, 0);
  (void)dj_motor_force_flush_group(gimbal_bus, DJ_MOTOR_GROUP_1FF);
}

/** 统一管理单路达妙云台电机的失能、使能与 50 Hz 零力矩保活。 */
static void gimbal_dm_enable_update(gimbal_dm_channel_t *ch,
                                    bool enable_motor,
                                    bool *enabled_online_out) {
  *enabled_online_out = false;
  if ((ch == NULL) || (ch->can == NULL) || (ch->motor == NULL)) {
    return;
  }

  if (!enable_motor) {
    if (ch->enabled || !ch->startup_disabled) {
      dm_motor_disable(ch->can, ch->motor);
      ch->enabled = false;
      ch->startup_disabled = true;
      ch->keepalive_divider = 0U;
      ch->retry_divider = 0U;
    }
    return;
  }

  if (!ch->enabled) {
    ch->motor->feedback_valid = false;
    dm_motor_clear_para(ch->motor);
    dm_motor_enable(ch->can, ch->motor);
    ch->enabled = true;
    ch->startup_disabled = true;
    ch->keepalive_divider = 0U;
    ch->retry_divider = 0U;
    return;
  }

  /* 判断达妙电机反馈是否新鲜有效：有效则 50 Hz 零力矩保活，无效则 5 Hz 重试使能。 */
  const bool fb_fresh =
      ch->motor->feedback_valid &&
      ((uint32_t)(HAL_GetTick() - ch->motor->last_feedback_tick) <=
       GIMBAL_DM_KEEPALIVE_TIMEOUT_MS) &&
      isfinite(ch->motor->para.pos);

  if (fb_fresh) {
    ch->retry_divider = 0U;
    *enabled_online_out = true;
    if (++ch->keepalive_divider >= GIMBAL_DM_KEEPALIVE_DIVIDER) {
      ch->keepalive_divider = 0U;
      dm_motor_clear_para(ch->motor);
      dm_motor_ctrl_send(ch->can, ch->motor);
    }
  } else {
    ch->keepalive_divider = 0U;
    if (++ch->retry_divider >= GIMBAL_DM_ENABLE_RETRY_DIVIDER) {
      ch->retry_divider = 0U;
      dm_motor_clear_para(ch->motor);
      dm_motor_enable(ch->can, ch->motor);
    }
  }
}

/** 仅在三台电机在线/使能结果变化时输出一行简洁 RTT 状态日志。 */
static void gimbal_log_enable_status(void) {
  static bool initialized;
  static bool last_small_yaw_online;
  static bool last_pitch_en;
  static bool last_big_yaw_en;

  const bool changed = !initialized ||
                       (gimbal_small_yaw_online_ != last_small_yaw_online) ||
                       (gimbal_pitch_enabled_online_ != last_pitch_en) ||
                       (gimbal_big_yaw_enabled_online_ != last_big_yaw_en);

  if (changed) {
    initialized = true;
    last_small_yaw_online = gimbal_small_yaw_online_;
    last_pitch_en = gimbal_pitch_enabled_online_;
    last_big_yaw_en = gimbal_big_yaw_enabled_online_;
    LOG_INFO("云台状态", "small_yaw=%u pitch=%u big_yaw=%u",
             (unsigned)gimbal_small_yaw_online_,
             (unsigned)gimbal_pitch_enabled_online_,
             (unsigned)gimbal_big_yaw_enabled_online_);
  }
}

err_t gimbal_motor_init(dj_motor_bus_t *can1_motor_bus,
                        STM32CAN_t *can1,
                        STM32CAN_t *can2) {
  if ((can1_motor_bus == NULL) || !can1_motor_bus->initialized ||
      (can1_motor_bus->can == NULL) || can1_motor_bus->can->started_ ||
      (can1 == NULL) || can1->started_ ||
      (can2 == NULL) || can2->started_) {
    LOG_FATAL("云台电机", "CAN1/CAN2 电机总线未初始化或已启动 err=%d",
              (int)STATE_ERR);
    VERIFY(false);
    return STATE_ERR;
  }

  /* 注册小 yaw GM6020（CAN1，共享发射机构 0x1FF 控制组，1 号电机） */
  gimbal_bus = can1_motor_bus;
  const err_t result = dj_motor_init(&gimbal_motor, gimbal_bus, DJ_MOTOR_GM6020,
                                     (uint8_t)GIMBAL_SMALL_YAW_MOTOR_ID, false);
  if (result != OK) {
    LOG_FATAL("云台电机", "CAN1 电机初始化失败 axis=小yaw motor=%u err=%d",
              (unsigned)GIMBAL_SMALL_YAW_MOTOR_ID, (int)result);
    VERIFY(result == OK);
    return result;
  }

  /* 绑定 pitch DM4310（CAN1，Motor1：命令 0x10 / 反馈 0x20，MIT 模式） */
  gimbal_pitch_ch = (gimbal_dm_channel_t){
      .can = can1,
      .motor = &motor[Motor1],
  };
  gimbal_pitch_ch.motor->ctrl.mode = mit_mode;
  dm_motor_clear_para(gimbal_pitch_ch.motor);

  /* 绑定大 yaw DM4310（CAN2，Motor2：命令 0x21 / 反馈 0x50，MIT 模式） */
  gimbal_big_yaw_ch = (gimbal_dm_channel_t){
      .can = can2,
      .motor = &motor[Motor2],
  };
  gimbal_big_yaw_ch.motor->ctrl.mode = mit_mode;
  dm_motor_clear_para(gimbal_big_yaw_ch.motor);
  return OK;
}

void gimbal_motor_stop_all(void) {
  gimbal_small_yaw_command_zero();
  gimbal_dm_enable_update(&gimbal_pitch_ch, false,
                          &gimbal_pitch_enabled_online_);
  gimbal_dm_enable_update(&gimbal_big_yaw_ch, false,
                          &gimbal_big_yaw_enabled_online_);
  gimbal_log_enable_status();
}

void gimbal_motor_enable_zero_torque(void) {
#ifndef GIMBAL_ENABLE_SWITCH
  gimbal_motor_stop_all();
#else
  gimbal_small_yaw_command_zero();
  gimbal_dm_enable_update(&gimbal_pitch_ch, true,
                          &gimbal_pitch_enabled_online_);
  gimbal_dm_enable_update(&gimbal_big_yaw_ch, true,
                          &gimbal_big_yaw_enabled_online_);
  gimbal_log_enable_status();
#endif /* GIMBAL_ENABLE_SWITCH */
}

dj_motor_t *gimbal_motor_get_small_yaw(void) {
  return gimbal_motor.initialized ? &gimbal_motor : NULL;
}

err_t gimbal_motor_flush_small_yaw_group(void) {
  if ((gimbal_bus == NULL) || !gimbal_bus->initialized) {
    return STATE_ERR;
  }
  return dj_motor_force_flush_group(gimbal_bus, DJ_MOTOR_GROUP_1FF);
}
