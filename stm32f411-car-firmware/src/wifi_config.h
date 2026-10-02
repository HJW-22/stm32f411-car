/**
 * @file    wifi_config.h
 * @brief   WiFi / TCP 调试通道配置 —— 只改这一个文件
 *
 *  改完记得重新编译 + 烧录：
 *      powershell -ExecutionPolicy Bypass -File build.ps1
 *      powershell -ExecutionPolicy Bypass -File flash-dap.ps1
 */
#ifndef __WIFI_CONFIG_H
#define __WIFI_CONFIG_H

/* ---------------------------------------------------------------- 车要连的 WiFi */
#define WIFI_SSID               "ZTE-kZzeDz"
#define WIFI_PWD                "Hjwa3b9c"

/* ---------------------------------------------------------------- 电脑（TCP 服务器）
 * 笔记本当前 WLAN 地址 = 192.168.5.44
 * ⚠️ 换网络 / 路由器重新分配 IP 后要改这里，然后重烧
 *    （查本机 IP：ipconfig 看 "无线局域网适配器 WLAN" 的 IPv4 地址）
 */
#define WIFI_SRV_IP             "192.168.5.44"
#define WIFI_SRV_PORT           "8080"

/* ---------------------------------------------------------------- 行为参数 */
#define WIFI_UART_BAUD          115200U     /* ATK-MW8266D 出厂 AT 固件默认 115200 */
#define WIFI_AUTO_CONNECT       1           /* 1 = 上电自动连 */
#define WIFI_RETRY_MS           10000U      /* 连不上时每 10 s 重试一次 */

/* 收到 TCP 命令时的占空比上限
 * 台架扫死区用 1.0f（轮子必须架空）；
 * 落地跑车时建议改回 0.5f 或更低，防止手滑满速。 */
#define CMD_DUTY_MAX            1.0f

#endif /* __WIFI_CONFIG_H */
