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
 * ⚠️ 路由器重启 / 重新分配地址后这个 IP 会变，必须跟着改，否则小车连不上！
 *    查本机 IP：ipconfig 看 "无线局域网适配器 WLAN" 的 IPv4 地址
 *
 *  📌 2026-10-02 17:2x 变更：重启路由器后 DHCP 重新分配 ——
 *       本机 192.168.5.44 → 192.168.5.4
 *       小车 ESP 192.168.5.46 → 192.168.5.3（路由器管理页里叫 espressive）
 *     改完必须重新编译 + 烧录！
 *
 *  📌 强烈建议：在路由器管理页给这台电脑做「IP 与 MAC 绑定」（静态 DHCP），
 *     以后重启路由器地址就不会再变，不用每次都重烧固件。
 */
#define WIFI_SRV_IP             "192.168.5.4"
#define WIFI_SRV_PORT           "8080"

/* ---------------------------------------------------------------- 行为参数 */
#define WIFI_UART_BAUD          115200U     /* ATK-MW8266D 出厂 AT 固件默认 115200 */
#define WIFI_AUTO_CONNECT       1           /* 1 = 上电自动连 */
#define WIFI_RETRY_MS           10000U      /* 连不上时每 10 s 重试一次 */

/* ---------------------------------------------------------------- 静态 IP（已重新启用）
 * 📌 2026-10-02 曾加过 AT+CIPSTA 静态地址来绕开 DHCP 拿不到地址的问题，
 *    但随 esp8266.c 整体还原成正点原子原版后**已不再使用**（原版走 DHCP）。
 *    这三个宏先留在这里备查，不要删 —— 如果以后再遇到"关联成功但拿不到 IP"，
 *    按下面注释把它们接回 AT+CWJAP 之前即可。
 *
 *    当时实测：模块回 "WIFI CONNECTED" 但等不到 "WIFI GOT IP"，
 *    加静态地址后能连上；同时 join 的等待关键字要**从 "WIFI GOT IP" 改成
 *    "WIFI CONNECTED"**（配了静态 IP 就永远不会有 WIFI GOT IP）—— 这两条要一起改。
 */
#define WIFI_STATIC_IP          "192.168.5.50"
#define WIFI_STATIC_GW          "192.168.5.1"
#define WIFI_STATIC_MASK        "255.255.255.0"

/* 收到 TCP 命令时的占空比上限
 * 台架扫死区用 1.0f（轮子必须架空）；
 * 落地跑车时建议改回 0.5f 或更低，防止手滑满速。 */
#define CMD_DUTY_MAX            1.0f

#endif /* __WIFI_CONFIG_H */
