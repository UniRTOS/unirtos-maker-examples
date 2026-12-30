# 微型遥控无人机

[English](./README.md)

本项目以 UniRTOS 作为核心运行平台，通过 SPI0 读取 MPU6500，运行姿态估计与 PID 控制，使用 PWM 驱动四路电机输出，同时通过阿里云 MQTT 与浏览器远程控制页面交换控制与遥测帧。飞控包含六面加速度计校准、陀螺仪偏置估计、基于四元数积分与慢速重力修正的姿态估计、姿态/角速度 PID 控制、电机混控、解锁/上锁/急停逻辑以及文本命令调试接口。浏览器页面提供双虚拟摇杆、连接状态显示和调试控制台。依托 API 接口丰富的 UniRTOS，方案具备良好的跨模组适配能力，适用于无人机教学、飞控原型验证及蜂窝联网无人机开发等场景。

- 上电、校准、解锁、电机测试或调参前必须卸下所有螺旋桨。
- 电机输出和解锁功能处于启用状态。必须预先准备测试环境，可确保立即切断电机电源。
- 电池监测已禁用。当前配置没有低电压保护，飞行前注意电池电压。

![](media/drone.png)

## 开发资源

| 配件名称 | 数量 | 简要描述 | 获取方法 |
| :--- | :--- | :--- | :--- |
| Pico 开发板 | 1 | 项目运行硬件平台，需搭载模组型号 "EG800ZCN_LA"。 | [点此购买](https://www.quecmall.com/goods-detail/2c90800b987f06090198aca7bde100a6) |
| 无人机套件 | 1 | 包含MPU6500传感器、无人机主体、四个空心杯电机、四个螺旋桨、一块3.8v锂电池 | [参考链接](https://detail.tmall.com/item.htm?id=1060487124922&mi_id=00004nTqAuIUGQ_nUfTbGH-Nmv2oUhm7_LN-fUgEf33rX2g&spm=tbpc.boughtlist.suborder_itemtitle.1.622a2e8dU6DxDS) |
| SIM 卡 | 1 | 已开通数据业务的 SIM 卡，用于连接阿里云 MQTT 服务器。 | 自行准备 |
| 杜邦线 | 若干 | 用于连接开发板、IMU、电机驱动器和电源。 | 自行准备 |
| USB 数据线 | 1 | 用于连接 PC 和开发板，非"仅充电"类型 USB-A 转 USB-C。 | 自行准备 |
| PC | 1 | 系统为 Windows 10/Windows 11。 | 自行准备 |

除硬件外，还需要准备以下软件和云端资源：

| 资源 | 说明 |
| :--- | :--- |
| 阿里云物联网平台实例 | 用于无人机设备与网页设备的身份认证和消息流转，需记录实例的 MQTT 接入地址。 |

## 快速上手

### 硬件连接

按下表将开发板与 IMU、电机驱动器连接（数字为**模块引脚**）。请使用 Pico EVB 引脚图或原理图确认对应的排针位置。

| 信号 | 模块引脚 | 功能 |
| --- | ---: | --- |
| 左后电机 RL | 30 | Function 5 / PWM0 |
| 右后电机 RR | 31 | Function 5 / PWM1 |
| 右前电机 FR | 32 | Function 5 / PWM2 |
| 左前电机 FL | 33 | Function 5 / PWM3 |
| IMU SPI0 CS | 66 | Function 0 / GPIO8，软件 CS |
| IMU SPI0 MOSI | 67 | Function 1 / SPI0_MOSI |
| IMU SPI0 MISO | 28 | Function 1 / SPI0_MISO |
| IMU SPI0 SCK | 29 | Function 1 / SPI0_SCLK |

1. 接线时保持开发板和电机系统断电。
2. 按上述 SPI0 引脚连接 MPU6500。模块引脚 66（`QOSA_GPIO_8`）是软件控制的片选引脚。
3. 将每路 PWM 输出连接到已验证的电机驱动器或 MOSFET。核实电机位置、旋转方向、续流保护、电源电流和公共接地。
4. 插入 SIM 卡。
5. 连接开发板 Type-C 接口和PC。

### 软件部署

#### 开发环境搭建

参考 [UniRTOS 快速入门](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html) 文档，了解如何搭建开发环境并完成基本开发流程。

继续之前，请检查已安装的 CLI 版本：

```powershell
unirtos-cli version
```

#### 代码拉取

新开启一个 PowerShell 窗口，执行以下命令：

```Plain
# 拉取示例仓库
unirtos-cli new -r unirtos-maker-examples
# 进入该项目
cd unirtos-maker-examples/miniature_remote_controlled_drone
```

#### 配置阿里云 IoT

本系统在同一个阿里云 IoT 产品中使用两个独立设备：

- **无人机设备**，由固件通过 MQTT 连接；
- **网页设备**，由浏览器通过 MQTT连接。

两个设备都向各自的 `/user/update` 主题发布，并订阅各自的 `/user/get` 主题。请创建云产品规则/路由，将网页设备的更新转发到无人机设备的 `/user/get` 主题，并将无人机设备的更新转发到网页设备的 `/user/get` 主题。阿里云路由逻辑示例：

```javascript
var DEST_ID = 1000;
var PRODUCT_KEY = "your-product-key";
var WEB_DEVICE = "web_remote";
var DRONE_DEVICE = "drone_dev";
var data = payload("json");
var sender = deviceName();

if (sender == WEB_DEVICE) {
  writeIotTopic(DEST_ID, "/" + PRODUCT_KEY + "/" + DRONE_DEVICE + "/user/get", data);
} else if (sender == DRONE_DEVICE) {
  writeIotTopic(DEST_ID, "/" + PRODUCT_KEY + "/" + WEB_DEVICE + "/user/get", data);
}
```

请使用实际的实例、产品、设备名称、数据目的 ID 和主题权限。严禁将任何设备密钥提交到版本控制。

#### 配置项目

1. 将无人机设备的 endpoint（接入地址）、ProductKey、DeviceName 和 DeviceSecret 填入 `main/inc/drone_cloud_config.h`。

```c
#define CAR_CLOUD_SERVER_ADDR    "实例MQTT接入地址"
#define CAR_CLOUD_PRODUCT_KEY    "你的ProductKey"
#define CAR_CLOUD_DEVICE_NAME    "drone_dev"
#define CAR_CLOUD_DEVICE_SECRET  "无人机设备的DeviceSecret"
```

2. 检查 `main/inc/board_config.h` 中的每项值，尤其是：
   - `BOARD_IO_VOLTAGE_MV=3300`；
   - 四个电机的引脚/功能/通道分配；
   - MPU6500 SPI0 和传感器到机体的旋转矩阵；

3. 默认传感器映射为 `body.x = sensor.y`、`body.y = -sensor.x`、`body.z = sensor.z`。请在实际机体上确认坐标轴符号和每个电机的方向。

#### 构建项目

在开启的 PowerShell 窗口中继续执行环境初始化命令：

```PowerShell
unirtos-cli env-setup
```

然后执行固件编译命令：

```PowerShell
unirtos-cli build -m EG800ZCN_LA 
```

等待编译结束后，PowerShell 窗口末尾会提示固件编译结果：

```Plain
SUCCESS: Unirtos project built successfully!
```

固件编译成功后通过 QFlash 烧录到开发板中。

### 配置远程控制页面

受维护的网页源文件为 `web/index.html`：

1. 在本地浏览器中打开 `web/index.html`、通过静态 Web 服务器提供 `web/`，或将该目录部署到静态托管服务。
2. 选择 **设置**，输入阿里云实例 endpoint、ProductKey、**网页设备** DeviceName、网页设备 DeviceSecret 和连接协议。
3. 使用 `wss` 以加密浏览器传输。`ws` 未加密，且 HTTPS 页面无法连接 `ws`。
4. 确认配置的网页设备名称和权限与云端路由脚本一致。浏览器会存储设置和网页设备密钥。

`web/drone_remote.html` 是生成文件供移动端直接使用，例如在手机浏览器打开该文件用以控制无人机。修改 `index.html`、`style.css` 或远控 JavaScript 文件后必须重新生成。浏览器可直接打开生成的文件，但全屏和屏幕 Wake Lock 支持取决于浏览器及安全上下文规则。

### 验证项目

所有验证都必须在已约束、已卸下螺旋桨且能独立接触电机电源的台架上进行：

1. 为 EVB 和外设供电，确认 GPIO 电压域为 3.3 V，并确认页面中出现云端和无人机状态。
2. 冷启动且没有有效校准记录时，按照六面加速度计提示操作：水平、机头朝上、机头朝下、右侧朝下、左侧朝下、倒置。每个面的校准期间保持设备静止；每面均包含延迟和采样周期。
3. 仅在没有有效记录或从网页调试面板发送 `CA` 时才开始校准。有效的已存记录会跳过六面步骤，但设备保持水平、正立且静止时仍会测量陀螺仪偏置。
4. 校准后检查 `PS`，确认 MPU6500 就绪、坐标轴符号、稳定姿态以及预期的温度/芯片 ID 数据。
5. 在页面报告设备在线且就绪之前，保持低控量并禁用解锁按钮。当前油门低于 5% 时解锁会施加 0.10 的怠速电机输出；给驱动器通电前核实预期行为。
6. 在解锁关闭状态下，从调试面板逐个运行 `MFL`、`MFR`、`MRL` 和 `MRR`。检查接线、位置、方向和电源行为；出现意外动作时立即切断电机电源。测试并非硬件同步，也没有硬件看门狗保护。
7. 在卸下螺旋桨的情况下测试解锁关闭、紧急停止、云端断连和主动 IMU 故障。注意网页发送成功只表示尝试进行 MQTT 发布，不代表无人机已接收。
8. 若任一轴、电机、电源、链路或安全行为异常，立即停止。不得继续进入飞行阶段。

### 运行日志

开发板开机后，可使用EPAT软件从上电开始抓取日志，配置方法参考[日志调试教程](https://docs.quectel.com/zh/UniRTOS/UniRTOS%E6%96%87%E6%A1%A3/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B/%E6%97%A5%E5%BF%97%E8%B0%83%E8%AF%95/%E6%97%A5%E5%BF%97%E8%B0%83%E8%AF%95.html)，搜索`[drone]`过滤日志。用于确认启动、云端链路和校准等状态是否正常：

```Plain
[drone][cloud][init] channel init done, sub=/<ProductKey>/drone_dev/user/get pub=/<ProductKey>/drone_dev/user/update
[drone][cloud][step0] task started, wait 3s for network
[drone][cloud][step1] open <endpoint>:1883
[drone][cloud][step2] open event, result=0
[drone][cloud][step3] connect event, result=0 code=0
[drone][cloud][step4] subscribe requested, topic=/<ProductKey>/drone_dev/user/get
[drone][cloud][step5] suback, result=0
[drone][cloud][ready] channel is up, waiting downlink commands
[drone][imu] SPI sensor ready; calibrating gyro
[drone][imu][cal] face 1/6: 水平放置，底面朝下；保持静止，5秒后采样。; keep still
[drone][imu][cal] face 1/6 accepted
[drone][imu][cal] face 2/6: 机头朝上，尾部朝下；保持静止，5秒后采样。; keep still
[drone][imu][cal] face 2/6 accepted
[drone][imu][cal] six-face calibration complete
[drone][log] L,<t_ms>,<gx>,<gy>,<gz>,<rx>,<ry>,<rz>,<roll>,<pitch>,<yaw>,<cmd_r>,<cmd_p>,<cmd_t>,<m_rl>,<m_rr>,<m_fr>,<m_fl>,<dt_ms>,<flags>
```

`[cloud][ready] channel is up, waiting downlink commands` 表示云端通道已就绪；`face n/6 accepted` 表示该面校准通过，若某面被拒绝，日志会打印就绪、抖动或重力方向错误，且飞控保持锁定。启动日志还会打印 `[boot] flight arm=... motor output=... battery adc=...`；当凭据为空时打印 `[cloud][init] credentials are not configured`，云端服务不会启动。

有关字段说明、校准输出、链路和安全事件、PID 参数、`PS`/`PG`/`PV`/`LOG` 格式、过滤和时序解释，请参阅 [DEBUGGING_zh.md](DEBUGGING_zh.md)。

## 效果说明

实际演示视频位于media/drone.mp4

网页遥控界面：

![](media/control.png)

## 项目结构

```text
main/inc/board_config.h       引脚、电压域、PWM、电池和安全设置
main/inc/drone_cloud_config.h 阿里云连接设置
main/src/app_main.c           启动及主飞控协调
main/src/drivers/             SPI IMU、PWM、板级 I/O、存储及校准 UART
main/src/flight/              校准、估计、控制、混控和安全
main/src/cloud/               MQTT 传输、控制帧和远程链路处理
main/src/diag/                诊断、命令处理和日志缓冲
web/index.html                受维护的远控页面
web/drone_remote.html         生成的单文件手机版页面
web/build_single.py           从网页源文件生成单文件页面
DEBUGGING_zh.md               详细诊断、日志、调参和时序参考
```

## 常见问题

- **无人机飞行姿态不稳**：确认已发送过CA校准命令进行校准，若现象仍存在需自行调整PID参数。
- **云端一直连不上**：检查日志中是否出现 `[drone][cloud][init] credentials are not configured`（表示 `main/inc/drone_cloud_config.h` 中存在空字段）或 `[drone][cloud][retry] open failed` / `connect timeout` / `link closed`。确认 `CAR_CLOUD_SERVER_ADDR`、`CAR_CLOUD_PRODUCT_KEY`、`CAR_CLOUD_DEVICE_NAME` 和 `CAR_CLOUD_DEVICE_SECRET`，并检查 SIM 卡、天线和蜂窝信号。
- **网页显示“云端未连接”**：检查设置面板中的 endpoint、ProductKey、网页设备名称和密钥是否正确。确认网页设备与无人机设备创建在同一个产品下，且云端路由规则已生效。
- **`MPU6500 WHO_AM_I` 读数错误或 IMU 初始化失败**：检查 SPI0 接线（PIN66 / PIN67 / PIN28 / PIN29）、MPU6500 供电以及 IO 电压是否为 3.3 V。
- **电机不转或转向相反**：在解锁关闭、卸下螺旋桨时，通过调试面板逐个运行 `MFL` / `MFR` / `MRL` / `MRR` 验证每路输出。检查 PWM 引脚分配、驱动器接线、方向和公共接地。
- **解锁后无人机漂移**：本项目无定点悬停，仅有姿态修正，只保持无人机姿态稳定，并不能控制无人机不移动。
- **校准一直无法完成**：确认每个面放置时设备保持静止，并按提示顺序完成六个面。通过调试控制台查看进度消息。
- **解锁按钮一直不可用**：无人机必须在线、云端链路已连接，并收到新的 challenge 值。检查无人机设备和网页设备是否均已连接，以及云端路由规则是否正确转发消息。

## 社区与支持

- [UniRTOS 社区](https://forumschinese.quectel.com/c/66-category/66)：在官方中文论坛交流问题、分享项目。
- [移远英文论坛](https://forums.quectel.com/)：使用英文交流移远模组相关问题。
- [问题反馈](https://github.com/UniRTOS/unirtos-maker-examples/issues)：反馈代码或文档问题，并提供复现步骤。
- [贡献修复或新示例](https://github.com/UniRTOS/unirtos-maker-examples/pulls)：提交 Pull Request，附上改动说明和验证结果。
