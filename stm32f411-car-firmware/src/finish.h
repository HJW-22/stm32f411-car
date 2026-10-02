/**
 * @file    finish.h
 * @brief   终点检测 + 自动掉头（让小车在直线赛道上自己来回跑，见 finish.c 的说明）
 *
 *  用途：**自动调巡线环时不用人手搬车**。
 *        跑到头（TOF < 阈值 或 丢线太久）→ 自动 180° 掉头 → 继续巡线往回跑，
 *        来回往复；调用方只需发命令、倒数据、改参数。
 */
#ifndef __FINISH_H
#define __FINISH_H

#include <stdint.h>

void        fin_init(void);        /* 可选：初始化（当前只是清状态）*/
void        fin_enable(uint8_t on);/* 开/关自动往返（开=从巡线状态开始盯终点）*/
uint8_t     fin_enabled(void);
uint8_t     fin_tick(void);        /* 每个横向控制周期调一次（10 ms）；1 = 本模块在接管速度 */
uint16_t    fin_laps(void);        /* 掉头次数（来回几趟）*/
void        fin_set_mm(uint16_t mm);/* 终点判定距离（默认 250 mm）*/
uint16_t    fin_mm(void);
const char *fin_state_name(void);
void        finish_cmd(char sub, float val);  /* 'F' 命令的子命令处理（main.c 只管分发）*/

#endif /* __FINISH_H */
