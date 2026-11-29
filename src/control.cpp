#include "control.h"
#include "web_control.h"
#include "chassis.h"
#include "imu.h"
#include <math.h>

control_t control;

/* 开启小陀螺前采样yaw的次数，取平均保证forward_yaw准确 */
#define ROTATE_YAW_SAMPLE_NUM 10

void mode_switch() {
    if(web_control.circle && imu.online) {
        if(!control.rotate_able) {
            /* 先多次采样yaw，采样完成后再取平均并开启小陀螺 */
            if(control.forward_yaw_sample_cnt < ROTATE_YAW_SAMPLE_NUM) {
                control.forward_yaw_sum += imu.yaw;
                control.forward_yaw_sample_cnt++;
            }
            if(control.forward_yaw_sample_cnt >= ROTATE_YAW_SAMPLE_NUM) {
                control.forward_yaw = control.forward_yaw_sum / ROTATE_YAW_SAMPLE_NUM;
                control.rotate_speed = 500;
                control.rotate_able = 1;
            }
        }
    }
    else {
        /* 未开启小陀螺时清除采样，保证下次重新采样 */
        control.forward_yaw_sample_cnt = 0;
        control.forward_yaw_sum = 0.0f;
    }
    if(web_control.cross) {
        control.rotate_able = 0;
        control.forward_yaw_sample_cnt = 0;
        control.forward_yaw_sum = 0.0f;
    }
}

/* 平动限速旋转参数（线性缩放，力控/速控通用） */
#define CHASSIS_VXY_LIMIT_START_RPM   0.0f      // 平动速度低于此值，旋转不减速
#define CHASSIS_VXY_LIMIT_END_RPM     300.0f    // 平动速度高于此值，旋转缩放到最低
#define CHASSIS_VW_SCALE_MIN          0.5f      // 旋转速度最低缩放系数
#define CHASSIS_VW_SCALE_SLOPE        ((CHASSIS_VW_SCALE_MIN - 1.0f) / (CHASSIS_VXY_LIMIT_END_RPM - CHASSIS_VXY_LIMIT_START_RPM))

// float circle_error(float set,float get,float circle_para)
// {
//     float error;
//     if(set > get)
//     {
//         if(set - get> circle_para/2)
//             error = set - get - circle_para;
//         else
//             error = set - get;
//     }
//     else if(set < get)
//     {
//         if(set - get<-1*circle_para/2)
//             error = set - get +circle_para;
//         else
//             error = set - get;
//     }
//     else	error = 0;

//     return error;
// }

static void chassis_rotate_speed_down(void) {
	float vxy_max = fabs(control.spd_output.vx) > fabs(control.spd_output.vy) ? 
		fabs(control.spd_output.vx) : fabs(control.spd_output.vy);
	if (vxy_max > CHASSIS_VXY_LIMIT_START_RPM) {
		float vw_scale;
		if (vxy_max >= CHASSIS_VXY_LIMIT_END_RPM) {
			vw_scale = CHASSIS_VW_SCALE_MIN;
		} else {
			vw_scale = 1.0f + CHASSIS_VW_SCALE_SLOPE * (vxy_max - CHASSIS_VXY_LIMIT_START_RPM);
			if (vw_scale < CHASSIS_VW_SCALE_MIN)
				vw_scale = CHASSIS_VW_SCALE_MIN;
		}
		control.spd_output.vw *= vw_scale;
	}
}

void remote_control() {
    float vx,vy,vw;
    vx = web_control.ly * PAD_X_SCALE;
    vy = web_control.lx * PAD_Y_SCALE;
    vw = web_control.rx * PAD_W_SCALE;

    if(web_control.up)vx = 100 * PAD_X_SCALE;
    if(web_control.down)vx = -100 * PAD_X_SCALE;
    if(web_control.left)vy = -100 * PAD_Y_SCALE;
    if(web_control.right)vy = 100 * PAD_Y_SCALE;

    control.spd_input.vx = vx;
    control.spd_input.vy = vy;
    control.spd_input.vw = vw;

    /* 速度斜坡 */
    control.spd_output.vx = ramp_calc(&control.vx_ramp,control.spd_input.vx);
    control.spd_output.vy = ramp_calc(&control.vy_ramp,control.spd_input.vy);
    control.spd_output.vw = control.spd_input.vw;

    /* imu姿态获取 */
    control.err_yaw = control.forward_yaw - imu.yaw;
    control.err_yaw = fmodf(control.err_yaw,360.0f);
    if(control.err_yaw < 0)control.err_yaw += 360;
    float yaw_rad = control.err_yaw*PI/180.0f;

    if(control.rotate_able) {
        chassis.spd_set.vx =  control.spd_output.vx  * cos(yaw_rad) + control.spd_output.vy * sin(yaw_rad);
        chassis.spd_set.vy = -control.spd_output.vx  * sin(yaw_rad) + control.spd_output.vy * cos(yaw_rad);
        chassis.spd_set.vw = control.rotate_speed;
        chassis_rotate_speed_down();
    }
    else {
        chassis.spd_set.vx = control.spd_output.vx;
        chassis.spd_set.vy = control.spd_output.vy;
        chassis.spd_set.vw = control.spd_output.vw;
    }
}

void control_task(void * args) {
    TickType_t wake_time = xTaskGetTickCount();
    const TickType_t delay_time = pdMS_TO_TICKS(10);
    for(;;) {
        mode_switch();
        remote_control();
        // remote_control_test();

        vTaskDelayUntil(&wake_time, delay_time);
    }
}

void control_init() {
    ramp_init(&control.vx_ramp,5,15,-530,530);
    ramp_init(&control.vy_ramp,5,15,-530,530);
    xTaskCreate(control_task, "control_task", 1024 * 4,(void* ) 0, 10, NULL);
}
