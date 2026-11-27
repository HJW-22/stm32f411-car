#ifndef __WIFI_CONFIG_H
#define __WIFI_CONFIG_H

/* 复制为 wifi_config.h，填入实际 2.4 GHz 热点及其局域网地址。 */
#define WIFI_SSID               "YOUR_HOTSPOT_NAME"
#define WIFI_PWD                "YOUR_HOTSPOT_PASSWORD"
#define WIFI_SRV_IP             "192.168.137.1"
#define WIFI_SRV_PORT           "8080"

#define WIFI_UART_BAUD          115200U
#define WIFI_AUTO_CONNECT       1
#define WIFI_RETRY_MS           10000U

/* 小车地址须空闲，并与调试电脑、热点网关处于同一网段。 */
#define WIFI_STATIC_IP          "192.168.137.100"
#define WIFI_STATIC_GW          "192.168.137.1"
#define WIFI_STATIC_MASK        "255.255.255.0"

#define CMD_DUTY_MAX            1.0f

#endif /* __WIFI_CONFIG_H */
