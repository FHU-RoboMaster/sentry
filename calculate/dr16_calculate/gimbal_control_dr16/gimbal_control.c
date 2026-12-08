/**
 * @file gimbal_control.c
 * @brief DR16 云台控制实现（电机注册与使能底座已下沉至 app/gimbal/gimbal_motor）
 */
#include "gimbal_control.h"
#include "bsp_log.h"

#include <math.h>
#include <stdbool.h>

#include "comp_utils.h"
#include "dr16.h"
#include "pid_incremental.h"

/* DR16 task owns the decoded command and updates it periodically. */
extern DR16_t *dr16;

/* 速度环与位置环 PID 实例（保留原有增量式参数，待后续重构控制使用） */
static PIDInstance_jie pid_speed;
static PIDInstance_jie pid_location;
static pid_device_t gimbal_pid_device;

/* 云台状态与控制目标 */
static gimbal_control_state_t gimbal_control_state_;

static void gimbal_pid_init_single(PIDInstance_jie *pid, float kp, float ki,
                                   float kd, float max_out, float output_rc) {
  ASSERT(pid != NULL);
  ASSERT(isfinite(kp) && isfinite(ki) && isfinite(kd));
  ASSERT(max_out > 0.0f);
  PID_Init_Params_jie(
      pid, kp, ki, kd, 0.0002f, max_out, 3000.0f, 0.0f,
      PID_INC_INTEGRAL_LIMIT | PID_INC_DERIVATIVE_ON_MEASUREMENT |
          PID_INC_OUTPUT_FILTER | PID_INC_DERIVATIVE_FILTER);
  pid->Output_LPF_RC = output_rc;
}

void gimbal_speed_pid_init(void) {
  gimbal_pid_init_single(&pid_speed, 240.0f, 0.0f, 0.0f, 12000.0f, 0.02f);
  gimbal_pid_init_single(&pid_location, 120.0f, 0.0f, 0.0f, 12000.0f, 0.02f);

  dj_motor_t *small_yaw = gimbal_motor_get_small_yaw();
  if (small_yaw != NULL) {
    const err_t result = pid_device_init(
        &gimbal_pid_device, small_yaw, PID_DEVICE_INCREMENTAL, &pid_speed,
        &pid_location);
    if (result != OK) {
      LOG_FATAL("云台计算", "CAN1 PID绑定失败 axis=小yaw motor=%u err=%d",
                (unsigned)small_yaw->device_id, (int)result);
      VERIFY(result == OK);
    }
  }
}

pid_device_t *gimbal_get_pid_device(uint8_t motor_index) {
  return (motor_index == (uint8_t)GIMBAL_MOTOR_SMALL_YAW) &&
                 (gimbal_pid_device.motor != NULL)
             ? &gimbal_pid_device
             : NULL;
}

static void gimbal_stop(void) {
  gimbal_control_state_.command.small_yaw = 0.0f;
  gimbal_control_state_.command.pitch = 0.0f;
  gimbal_control_state_.command.big_yaw = 0.0f;
  gimbal_control_state_.enabled = 0U;

  gimbal_motor_stop_all();
}

#ifdef GIMBAL_ENABLE_SWITCH
static void gimbal_control(void) {
  gimbal_control_state_.enabled = 1U;

  /* 当前仅统一使能零力矩，后续重构 DR16 正常控制逻辑直接填在此处。 */
  gimbal_motor_enable_zero_torque();
}

/**
 * @brief 小陀螺模式云台入口（预留）
 *
 * 左拨杆 DOWN 时：当前保持安全失能，后续重构小陀螺云台锁定/控制直接在此填入。
 */
static void gimbal_small_gyro_control(void) {
  gimbal_stop();
}
#endif /* GIMBAL_ENABLE_SWITCH */

void Gimbal_Mode(void) {
  static uint8_t last_mode = 0xFFU;
  uint8_t mode = 0U;

#ifndef GIMBAL_ENABLE_SWITCH
  mode = 5U;
  if (mode != last_mode) {
    LOG_INFO("云台计算", "云台使能开关已关闭，保持停止模式");
    last_mode = mode;
  }
  gimbal_stop();
  return;
#else
  /* 接收机掉线：DR16 手动模式下云台必须停止并失能 */
  if ((dr16 == NULL) || !dr16->online_) {
    mode = 0U;
    if (mode != last_mode) {
      LOG_WARN("云台计算", "遥控器%s，云台进入停止模式",
               dr16 == NULL ? "对象为空" : "离线");
      last_mode = mode;
    }
    gimbal_stop();
    return;
  }

  if (dr16->dr16_cmd.sw_l == CMD_SW_MID) {
    mode = 1U;
    if (mode != last_mode) {
      LOG_INFO("云台计算", "进入正常云台使能模式");
      last_mode = mode;
    }
    gimbal_control();
  } else if (dr16->dr16_cmd.sw_l == CMD_SW_DOWN) {
    mode = 2U;
    if (mode != last_mode) {
      LOG_INFO("云台计算", "左拨杆处于 DOWN，云台进入停止模式");
      last_mode = mode;
    }
    gimbal_small_gyro_control();
  } else {
    mode = dr16->dr16_cmd.sw_l == CMD_SW_UP ? 3U : 4U;
    if (mode != last_mode) {
      if (dr16->dr16_cmd.sw_l == CMD_SW_UP) {
        LOG_INFO("云台计算", "左拨杆处于 UP，云台进入停止模式");
      } else {
        LOG_WARN("云台计算", "左拨杆档位非法 sw_l=%u，云台停止",
                 (unsigned)dr16->dr16_cmd.sw_l);
      }
      last_mode = mode;
    }
    /* UP 或异常状态：安全停止并失能 */
    gimbal_stop();
  }
#endif /* GIMBAL_ENABLE_SWITCH */
}
