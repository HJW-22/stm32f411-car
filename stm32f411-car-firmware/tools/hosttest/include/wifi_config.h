/**
 * wifi_config.h —— 主机测试桩：只保留 cmd.c 真正用到的两个宏。
 * ⚠️ 值要和固件那份**一致**：
 *     CMD_DUTY_MAX 现在是 1.0f（落地跑之前应改回 0.5f）
 *     BT_BAUD 在 board.h 里是 115200（Q B 可切成 9600）
 */
#ifndef __HOSTTEST_WIFI_CONFIG_H
#define __HOSTTEST_WIFI_CONFIG_H

#define CMD_DUTY_MAX 1.0f
#define BT_BAUD      115200U

#endif
