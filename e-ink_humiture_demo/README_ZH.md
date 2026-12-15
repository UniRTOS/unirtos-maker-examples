[English](README.md) | [简体中文](README_ZH.md)

# EG800Z-CN：墨水屏温湿度 Demo

## 工程概述

本工程是基于 UniRTOS 的外部应用，在 3.7 英寸电子纸上显示 AHT20
温湿度及通过 MQTT 接收的短文本。传感器任务周期采集数据，显示任务
在收到新数据或标签后更新画面。

## 功能特性

- 通过 GPIO 模拟 I2C 读取 AHT20 温湿度。
- 通过 SPI 控制墨水屏并发送画面数据。
- 订阅 MQTT 消息，将文本显示在屏幕标签区域。
- 初始化时全屏刷新，后续按区域刷新。
- 显示队列最多缓存 8 条标签；队列满时丢弃最旧的一条。

## 开发准备

### 硬件要求

- 移远 EG800Z-CN Pico 开发板。
- 3.7 英寸墨水屏模块（EPD_3IN7）。
- AHT20 温湿度传感器。
- 可联网的 SIM 卡和蜂窝数据连接。
- USB 数据线、合适的接线及电源。

### 硬件连接

下表为**模组物理 PIN 编号**，不一定是 Pico 排针编号。部分引脚没有
引出到 Pico 排针，或与板载功能（包括 SIM 接口）共用；接线前请根据
实际开发板原理图和硬件核对。

#### AHT20 温湿度传感器

| AHT20 引脚 | EG800Z-CN 连接 | 说明 |
| --- | --- | --- |
| VCC | 3.3 V | 传感器电源 |
| GND | GND | 共地 |
| SCL | 模组 PIN 28 | 软件 I2C 时钟 |
| SDA | 模组 PIN 25 | 软件 I2C 数据 |

#### EPD_3IN7 电子纸模块

| 电子纸引脚 | EG800Z-CN 连接 | 说明 |
| --- | --- | --- |
| VCC | 3.3 V 或 5 V，按屏幕板规格选择 | 接线前核对屏幕板标识或手册 |
| GND | GND | 共地 |
| DIN | 模组 PIN 63 | SPI MOSI |
| CLK | 模组 PIN 49 | SPI 时钟 |
| CS | 模组 PIN 64 | 片选信号 |
| DC | 模组 PIN 67 | 数据/命令选择 |
| RST | 模组 PIN 66 | 复位 |
| BUSY | 模组 PIN 29 | 忙状态输出 |

AHT20 驱动和电子纸接口配置为 3.3 V I/O。所有设备需要共地；上电前
请确认电子纸转接板允许的供电电压。

### 软件要求

- UniRTOS SDK 1.0.5（见 `env_config.json`）。
- UniRTOS 命令行构建环境。
- 用于发送测试消息的 MQTT 客户端，以及受支持的设备日志查看工具。

## 快速上手

### 1. 搭建开发环境

参考 [UniRTOS 快速入门](https://docs.quectel.com/zh/UniRTOS/UniRTOS%E6%96%87%E6%A1%A3/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B.html)，
安装工具链并准备 SDK。

### 2. 项目结构

```text
humiture_demo/
├── main/
│   ├── inc/humiture_demo.h       # 共享配置及标签接口
│   ├── src/humiture_demo.c       # 温湿度采集和显示任务
│   ├── src/humiture_mqtt.c       # MQTT 连接与订阅
│   ├── aht20/                    # AHT20 软件 I2C 驱动
│   └── eink_sdk/                 # 屏幕驱动、字库及绘图功能
├── media/                        # 图片
├── menuconfig/                   # 应用配置
├── CMakeLists.txt                # 外部应用目标和源文件收集
├── env_config.json               # UniRTOS SDK 与模组配置
├── README.md                     # 英文说明
└── README_ZH.md                  # 中文说明
```

### 3. 配置 MQTT 并构建项目

构建前，请在 [`main/src/humiture_mqtt.c`](main/src/humiture_mqtt.c)
中替换示例配置：

- 将 `MQTT_SERVER_ADDR` 和 `MQTT_SERVER_PORT` 改为自己的服务器域名
  和 TLS 端口，`MQTT_CLIENT_NAME` 改为设备客户端 ID，
  `MQTT_USERNAME` / `MQTT_PASSWORD` 改为设备账号和密码。
- 如需使用其他主题，将 `MQTT_CONTROL_TOPIC` 改为自己的订阅主题。
- 将 `g_mqtt_ca_cert` 中的占位内容替换为验证服务器证书所需的
  PEM 格式 CA 证书。占位内容不是可用证书；请保留 TLS 服务端验证。

程序使用 MQTT 3.1.1、SIM ID 0 和 PDP 上下文 1。填写真实凭据后，
**不要把修改后的源文件提交到公开仓库**；建议使用权限受限的设备专用
账号。CA 公钥证书不是私钥：不要将 CA 私钥等秘密放进仓库。编入
固件的账号密码也可能被从设备中提取。

在项目目录下准备环境并构建：

```powershell
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA -v EG800ZCNLAR01A01_OCPU_20261104
```

固件版本号仅作示例，请替换为本机 SDK 已安装的版本。

### 4. 运行与查看日志

烧录固件，连接电子纸和 AHT20 后给开发板上电。设备连接成功后以
QoS 0 订阅 `MQTT_CONTROL_TOPIC`（默认 `humiture_subscribe`）。
使用连接同一服务器的 MQTT 客户端向该主题发布纯文本，例如 `Hello`；
不需要换行符或 JSON 包装。

每条标签最多取前 27 字节，超出部分会被截断。标签使用 ASCII 字体，
请发送可打印英文和数字，不支持直接显示中文。日志中的采样值和
文本长度随实际数据变化，例如：

```text
[emqx-humiture] subscribed to humiture_subscribe
[e-ink_humiture_demo] Sample: temperature=24.6 C, humidity=57.2%
[e-ink_humiture_demo] MQTT label queued, length=5/27
```

若没有显示，请检查蜂窝数据连接、服务器配置、凭据、CA 证书及主题，
并查看设备日志。当前代码会记录连接关闭，但没有实现应用层自动重连。

## 代码概览

### 应用流程

```mermaid
flowchart TD
    app["UniRTOS 应用注册表"] --> humiture_init["温湿度 Demo 初始化"]
    app --> mqtt_init["MQTT 任务初始化"]
    humiture_init --> sync["创建互斥锁和显示信号量"]
    sync --> sensor_task["创建传感器任务"]
    sync --> display_task["创建显示任务"]

    sensor_task --> sample["AHT20 软件 I2C 采样"]
    sample --> sample_ok{"采样成功？"}
    sample_ok -->|是| update["加锁更新温湿度"]
    sample_ok -->|否| delay["等待下一次采样"]
    update --> sensor_signal["释放显示信号量"]
    sensor_signal --> delay
    delay --> sample

    mqtt_init --> mqtt_connect["连接服务器并订阅主题"]
    mqtt_connect --> mqtt_rx["接收 MQTT 消息"]
    mqtt_rx --> queue["标签进入显示队列"]
    queue --> mqtt_signal["释放显示信号量"]

    display_task --> display_init["初始化电子纸"]
    display_init --> wait["等待显示信号量"]
    sensor_signal -. 通知 .-> wait
    mqtt_signal -. 通知 .-> wait
    wait --> read["读取最新温湿度及一条待显示标签（如有）"]
    read --> refresh["绘制并刷新：首次全屏，后续局部"]
    refresh --> wait
```

### 主要模块

**应用协调（`main/src/humiture_demo.c`、`main/inc/humiture_demo.h`）**：
初始化共享数据和同步机制，启动采集与显示任务，并将标签加入队列。

**温湿度采集（`main/aht20/`）**：初始化和读取 AHT20；配置的采样
间隔为 3 秒。

**MQTT 文本输入（`main/src/humiture_mqtt.c`）**：连接服务器、订阅
配置的主题，并将收到的文本送入显示队列。

**电子纸显示（`main/eink_sdk/`）**：管理底层引脚、SPI、屏幕控制器、
绘图和字库；应用首次全屏绘制后按更新内容刷新相应区域。

## 实物效果

![电子纸实际显示效果](media/eink-display-demo.png)


## 注意事项

- 请按实际开发板确认引脚映射和供电电压。
- MQTT 标签最多取 27 字节，建议使用可打印 ASCII 文本。
- 构建命令中的固件版本号为示例。
