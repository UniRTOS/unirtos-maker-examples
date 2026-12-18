# 智能定位器 Demo

[English](./README.md)

智能定位器是一个基于 UniRTOS 构建的 GNSS 定位与轨迹上报方案。

本项目以 UniRTOS 作为核心运行平台，通过模组内置的 GNSS 定位功能获取位置，并经蜂窝网络以 MQTT 协议周期上报到云端。云端的 gnss-map 服务接收位置后，在浏览器的高德地图上实时显示设备位置，并保存历史数据，可按时间范围回看行程路线。设备每 3 分钟定位并上报一次，每轮上报完成后关闭 GNSS 并允许系统进入低功耗，以降低整机功耗。依托 API 接口丰富的 UniRTOS，方案具备良好的跨模组适配能力，适用于车辆、资产、人员追踪原型验证及蜂窝联网物联网产品开发等场景。

## 开发资源

| 配件名称         | 数量 | 简要描述                                                                 | 获取方法 |
| :--------------- | :--- | :------------------------------------------------------------------------ | :------- |
| 开发板           | 1    | 项目运行硬件平台，需搭载模块型号"EG800ZCN_LG"，且支持 GNSS 定位。          | [点此购买](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| SIM 卡           | 1    | 带数据业务的 SIM 卡，用于访问 MQTT 服务器。                                | 自行准备 |
| 蜂窝天线         | 1    | 与开发板匹配的蜂窝天线。                                                   | 自行准备 |
| GNSS 天线        | 1    | 与开发板匹配的 GNSS 有源天线，需放置在室外或窗边。                         | 自行准备 |
| 云服务器         | 1    | 用于部署 MQTT Broker（mosquitto）和 gnss-map 服务，需开放 MQTT 和网页端口。 | 自行准备 |
| 高德地图 Web 端（JS API）Key | 1 | 用于网页显示地图，需在高德开放平台申请。                              | [高德开放平台](https://lbs.amap.com/) |
| PC               | 1    | 系统为 Windows 10/Windows 11。                                             | 自行准备 |
| USB 数据线       | 1    | 用于连接 PC 和开发板，非"仅充电"类型。                                     | 自行准备 |

## 系统架构

```Plain
定位器(UniRTOS) --MQTT(TCP:1883)--> mosquitto --订阅 gnss/location/+--> gnss-map服务 --WebSocket--> 浏览器(高德地图)
                                                                           |
                                                                           +--> data/history.jsonl（历史轨迹）
```

- 设备端：每个周期启动 GNSS，定位成功后将位置发布到主题 `gnss/location/<deviceId>`。
- 服务端：订阅 `gnss/location/+`，把设备上报的 WGS-84 坐标转换为高德使用的 GCJ-02 坐标，并推送到网页，同时保存历史轨迹。
- 网页端：实时显示设备位置，并可按时间范围显示历史行程路线。

## 快速上手

### 硬件连接

1. 插入 SIM 卡并接好蜂窝天线。
2. 接好 GNSS 天线，并放在室外或靠窗位置（室内通常无法定位）。
3. 使用数据线连接开发板和电脑。

### 服务端部署

#### 部署 MQTT Broker

在云服务器上部署 mosquitto，并创建设备使用的账号。示例配置见 [gnss-map/mqtt/mosquitto.conf](gnss-map/mqtt/mosquitto.conf)。请在云服务器安全组放行 MQTT 端口（默认 TCP 1883）。

#### 部署 gnss-map 服务

1. 在 [gnss-map/public/index.html](gnss-map/public/index.html) 中，把引入高德地图脚本的地址里的 `key=` 参数替换为自己申请的 Web 端（JS API）Key，并在高德开放平台为该 Key 配置域名白名单（填写服务器地址）。若所用 Key 要求安全密钥，还需在页面中补充 `_AMapSecurityConfig` 配置。

2. 在 *gnss-map* 目录下构建并运行容器：

```PowerShell
docker build -t gnss-map .
docker run -d --name gnss-map -p 18082:8080 `
  -e MQTT_URL=mqtt://<MQTT服务器地址>:1883 `
  -e MQTT_USER=<服务端账号> `
  -e MQTT_PASS=<服务端密码> `
  -v gnss-data:/app/data `
  gnss-map
```

3. 浏览器访问 `http://<服务器地址>:18082`，页面上的连接状态显示"已连接"即为正常。

服务端环境变量说明：

| 变量         | 默认值                 | 说明 |
| :----------- | :--------------------- | :--- |
| PORT         | 8080                   | 服务监听端口 |
| MQTT_URL     | mqtt://127.0.0.1:1883  | MQTT Broker 地址 |
| MQTT_USER    | app                    | 服务端订阅使用的账号 |
| MQTT_PASS    | 空                     | 服务端订阅使用的密码 |
| DATA_DIR     | ./data                 | 历史轨迹保存目录 |
| HISTORY_DAYS | 7                      | 历史轨迹保留天数 |

说明：

- 历史轨迹保存在 `DATA_DIR/history.jsonl` 中，重启服务后会自动读回。使用 Docker 部署时必须挂载该目录（如上面的 `-v gnss-data:/app/data`），否则重建容器后历史会丢失。
- 每台设备最多保留 20000 个轨迹点。

### 软件部署

#### 开发环境搭建

参考 [UniRTOS 快速上手](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html)文档，了解如何搭建开发环境并完成基本开发流程。

#### 代码拉取

新开启一个 PowerShell 窗口，执行以下命令：

```Plain
# 拉取示例仓库
unirtos-cli new -r unirtos-maker-examples
# 进入该项目
cd unirtos-maker-examples/unirtos_locator
```

#### 配置项目

设备端参数位于 [locator_demo.c](locator_demo.c) 文件开头，按实际情况修改：

```c
#define LOCATOR_LOCATE_INTERVAL_MS    (3 * 60 * 1000)   /* 上报周期：3分钟 */
#define LOCATOR_FIX_TIMEOUT_MS        90000             /* 每轮最长等待定位时间 */

#define LOCATOR_CLOUD_HOST            "<MQTT服务器地址>"
#define LOCATOR_CLOUD_PORT            1883
#define LOCATOR_CLOUD_CLIENT_ID       "<设备ID>"
#define LOCATOR_CLOUD_USERNAME        "<设备账号>"
#define LOCATOR_CLOUD_PASSWORD        "<设备密码>"
#define LOCATOR_CLOUD_TOPIC           "gnss/location/<设备ID>"
```

说明：

- 设备 ID 只允许使用 `A-Z a-z 0-9 _ -`，长度 1~32，每台设备应唯一。主题中的设备 ID 和 `LOCATOR_CLOUD_CLIENT_ID` 建议保持一致。
- 设备账号需要在 Broker 上有发布权限，服务端账号需要有订阅权限。
- 如果在室内等定位较慢的环境使用，可把 `LOCATOR_FIX_TIMEOUT_MS` 调大。超时后该轮不上报，下一轮重新定位。
- 工程使用 SIM 卡 0 和 PDP 通道 1（`LOCATOR_SIM_ID`、`LOCATOR_PDP_CID`），如与实际网络配置不同，请相应修改。

#### 构建项目

在开启的 PowerShell 窗口中继续执行环境初始化命令：

```PowerShell
unirtos-cli env-setup
```

然后执行固件编译命令（如使用的模块型号非 EG800ZCN_LG，请替换为实际需要编译的型号）：

```PowerShell
unirtos-cli build -m EG800ZCN_LG -d <项目目录>
```

等待编译结束后，PowerShell 窗口末尾会提示固件编译结果：

```Plain
SUCCESS: Unirtos project built successfully!
```

固件编译成功后，通过 QFlash 烧录到开发板中。

#### 板上验证

1. 开发板上电后，设备等待驻网，随后连接 MQTT 服务器。
2. 设备首次定位成功后（冷启动一般需要几十秒到一两分钟，请保证 GNSS 天线能看到天空），日志中出现 `publish ok`。
3. 打开网页，设备列表中出现该设备，地图上显示其位置。
4. 设备按 3 分钟的周期持续上报，位置变化后，地图上会逐步形成历史轨迹线。

## 数据格式

设备向主题 `gnss/location/<deviceId>` 发布 JSON 消息（UTF-8），示例：

```JSON
{"lng":117.115588,"lat":31.821793,"speed":1.06,"alt":113.10,"ts":1796376645}
```

| 字段  | 类型   | 说明 |
| :---- | :----- | :--- |
| lng   | number | 经度，WGS-84，十进制度 |
| lat   | number | 纬度，WGS-84，十进制度 |
| speed | number | 地面速度，取自 GNSS 接口，单位为节 |
| alt   | number | 海拔，单位为米 |
| ts    | number | 设备系统时间，单位为秒 |

说明：

- 设备端使用整数运算格式化经纬度，不依赖 `%f` 格式输出；GNSS 接口返回的是 NMEA 度分格式（`ddmm.mmmm`），代码中已转换为十进制度后再上报。
- 服务端默认按 WGS-84 接收，并自动转换为高德使用的 GCJ-02 坐标。
- 完整的接入说明见 [gnss-map/DEVICE_API.md](gnss-map/DEVICE_API.md)。

## 服务端接口

| 接口 | 说明 |
| :--- | :--- |
| `GET /api/devices` | 当前所有设备的最新位置 |
| `GET /api/history/<deviceId>?from=<ms>&to=<ms>&limit=<n>` | 设备历史轨迹点，`from`、`to` 为服务器接收时间（毫秒），`limit` 默认 5000，返回 GCJ-02 坐标 |
| `DELETE /api/devices` | 清空所有设备及历史轨迹 |
| `GET /healthz` | 健康检查 |

## 运行日志

设备正常运行时，通过日志工具可抓取到类似如下的运行日志：

```Plain
[locator_demo_log] [APP] loop tick
[locator_demo_log] [GNSS] start requested
[locator_demo_log] [GNSS] $GNRMC,093045.571,A,3149.32121,N,11706.89890,E,0.000,0.000,041226,,,A,S*02
[locator_demo_log] [GNSS] fix acquired
[locator_demo_log] [LOC] fix ok after 72000ms, sat=10 cloud_connected=1
[locator_demo_log] [CLOUD] topic=gnss/location/<deviceId> payload={"lng":117.115588,"lat":31.821793,"speed":1.06,"alt":113.10,"ts":1796376645}
[locator_demo_log] [CLOUD] publish request ok, msg_id=1
[locator_demo_log] [CLOUD] publish ok
[locator_demo_log] [GNSS] stop requested, enter low power
```

- `$GNRMC`：GNSS 推荐定位语句，第 3 个字段为 `A` 表示定位有效，`V` 表示未定位。设备仅打印 RMC 语句，避免日志过多。
- `fix ok after xxxxms`：本轮从启动 GNSS 到定位成功的等待时间；超时则打印 `no fix within ...ms, skip publish`。
- `publish ok`：模组已把消息发出。采用 QoS0，不代表服务器一定收到，请以网页和 `/api/devices` 的结果为准。
- `stop requested, enter low power`：本轮完成，已关闭 GNSS 并允许系统休眠。

## 行为概述

- **开机**：启动 GNSS，等待驻网（最长 30 秒），连接 MQTT 服务器（最长等待 10 秒），初始化低功耗配置，然后进入主循环。
- **定位上报**：每轮启动 GNSS，最长等待 90 秒定位成功；定位成功则上报一次，未定位成功则本轮不上报。
- **上报周期**：以每轮开始时间计，周期为 3 分钟。
- **低功耗**：每轮上报完成后关闭 GNSS 并允许系统休眠，下一轮开始时重新启动 GNSS。
- **断线重连**：休眠期间 MQTT 连接断开时，下一轮上报前会自动重新连接。
- **历史轨迹**：网页可选择显示最近 1 小时、6 小时、24 小时、7 天或全部轨迹，设备在地图上以带方向箭头的线条显示，起点有"起"标记；点击设备可查看轨迹点数和行程里程。

## 常见问题

- **日志一直是 `$GNRMC,...,V,...` 且 `sat=0`**：GNSS 未定位。检查 GNSS 天线连接，并把设备放到室外或窗边。
- **每轮都超时 `no fix within 90000ms`**：GNSS 每轮重新启动，星历丢失后接近冷启动，首次定位耗时较长。可适当增大 `LOCATOR_FIX_TIMEOUT_MS`，或查看硬件是否支持备用电保持星历（`backup_power_enable`）。
- **日志出现 `gnss notify=5, err=9`**：每次启动 GNSS 都会出现的固件加载结果通知，只要随后能收到 `fix acquired` 并正常定位，可以忽略。
- **日志出现 `mqtt not connected, skip publish`**：MQTT 未连接。检查网络、Broker 地址、账号密码及安全组端口。
- **设备日志显示 `publish ok` 但网页没有数据**：QoS0 的 `publish ok` 只表示模组已发出。检查服务端 `MQTT_USER` 是否有订阅权限，主题是否符合 `gnss/location/<deviceId>`，并访问 `/api/devices` 确认。
- **网页地图不显示或提示 Key 错误**：到高德开放平台为 JS API Key 配置域名白名单，若 Key 要求安全密钥则在页面中补充 `_AMapSecurityConfig`，然后刷新页面。
- **重启服务后历史轨迹丢失**：未挂载 `DATA_DIR` 目录。使用 Docker 部署时需挂载数据卷，如 `-v gnss-data:/app/data`。
- **地图上的设备显示为离线**：设备超过 90 秒未上报时，网页会将其标记为离线。由于本项目每 3 分钟上报一次，设备在两次上报之间会显示为离线，这是正常现象，可根据需要调整网页中的离线判定时间。
- **网页上的速度数值偏小**：设备上报的 `speed` 取自 GNSS 接口，单位为节（1 节约等于 1.852 km/h），而 [gnss-map/DEVICE_API.md](gnss-map/DEVICE_API.md) 中约定的单位为 km/h。如需按 km/h 显示，可在设备端乘以 1.852 后再上报，或在服务端转换。
- **低功耗是否生效**：日志中没有直接的休眠打印。可调用 `qosa_lpm_set_sleep_debug()` 打开休眠日志，或测量休眠段的电流确认。
