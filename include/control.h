#ifndef CONTROL_H
#define CONTROL_H

#include <stdio.h>
#include "ramp.h"
#include "chassis.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PAD_X_SCALE 5
#define PAD_Y_SCALE -5   
#define PAD_W_SCALE -1.5   

typedef struct {
    ramp_t vx_ramp,vy_ramp;         // 斜坡函数
    chassis_spd_t spd_input;        // 斜坡前速度
    chassis_spd_t spd_output;       // 斜坡后速度

    uint8_t rotate_able;
    uint8_t forward_yaw_sample_cnt; // 开启小陀螺前的yaw采样计数
    float forward_yaw_sum;          // 开启小陀螺前的yaw采样累加和
    float err_yaw;
    float forward_yaw;  // 小陀螺行进的yaw角
    float rotate_speed;
} control_t;

extern control_t control;

void control_init();

#ifdef __cplusplus
}
#endif

#endif
