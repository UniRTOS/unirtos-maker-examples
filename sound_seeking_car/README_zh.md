# 循声小车

[English](README.md)

循声小车是基于 UniRTOS 的声源定位自动行驶小车Demo。

本示例运行在搭载 EG800ZCN_LA 模组的移远 QuecDuino 开发板上，通过 UART0 接收声源定位模块上报的角度帧，解析出声源相对车体的方位，再通过 UART1 以单字节指令转发给小车的 Arduino UNO 主板。UNO 固件经 74HCT595 移位寄存器与 PWM 驱动电机，从而实现跟随声音前进。

小车工作模式：对准上报的方位，前进一个周期，然后等待下一次触发。运动期间如果出现新的声源，会打断当前周期并按新方位重新对准。

## 功能特性

- 朝声源方向转向并前进一个周期，随后停车等待下一个声源
- 运动期间检测到新声源可打断当前周期：立即停车并按新方位重新对准，前进时长保持不变
- 每个动作周期停车后有可配置的冷却时间，让声源模块恢复稳定

<img src="./media/sound_seeking_car.png" style="zoom: 50%;" />

## 开发资源

| 资源 | 数量 | 说明 | 获取方式 |
| :--- | :--- | :--- | :--- |
| QuecDuino 开发板 | 1 块 | 示例的硬件平台，必须搭载"EG800ZCN_LA"模组。 | [购买链接](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| Arduino UNO 避障小车 | 1 套 | 含 Arduino UNO 主板、74HCT595 电机驱动板、直流电机与 HC-SR04 超声波传感器的小车底盘。 | [参考链接](https://item.taobao.com/item.htm?id=1030778130041&mi_id=0000RuW-gDmYqmdl1xP_rNbPzhjG1Bqte_7GIh7RXYUYrQs&spm=tbpc.boughtlist.suborder_itemtitle.1.116d2e8dwXaRi6&skuId=6210011631699) |
| 声源定位模块 | 1 个 | 通过串口周期性上报 `angle:xxx.0 deg` 角度帧。 | [参考链接](https://item.taobao.com/item.htm?id=1059251787010&mi_id=0000sO1UDpwOVECbLgBHAACZStU1Kh60rdCvjSuSFZqO0cM&spm=tbpc.boughtlist.suborder_itemtitle.1.491b2e8ddXxyqR) |
| 逻辑电平转换模块 | 1 个 | 建议配置。模块串口为 3.3 V，UNO 为 5 V。 | 自行准备 |
| 杜邦线 | 若干 | 连接模组 UART0 与声源定位模块、模组 UART1 与 UNO 串口。 | 自行准备 |
| USB 数据线 | 2 根 | 1 根 USB-A 转 Type-C 数据线连接开发板，1 根 MicroUSB 线连接 UNO；不支持仅充电线。 | 自行准备 |
| PC | 1 台 | Windows 10 或 Windows 11，用于开发、烧录固件和给 UNO 编程。 | 自行准备 |

除硬件外，还需要以下软件资源：

| 资源 | 说明 |
| :--- | :--- |
| Arduino IDE | 编译并上传 UNO 固件 [uno_car.ino](uno_fw/uno_car.ino)。 |
| 声源定位模块手册 | 确认模块波特率、上报格式与角度零点朝向。 |

## 快速上手

### 硬件连接

#### 声源定位模块接线

把声源定位模块接到开发板的 UART0：

| 模块引脚 | 开发板引脚 | 说明 |
| :--- | :--- | :--- |
| VCC | 3.3 V | 确认模块额定电压 |
| GND | GND | 共地 |
| TX | PIN 38（UART0 RX） | 角度帧由模块流向开发板 |

#### UNO 接线

开发板与 Arduino UNO 之间需串接电平转换模块：

| 开发板引脚 | UNO 引脚 | 说明 |
| :--- | :--- | :--- |
| PIN 18（UART1 TX） | RX（D0） | 指令下行，3.3 V 转 5 V |
| PIN 17（UART1 RX） | TX（D1） | 可选回执上行，5 V 转 3.3 V |
| GND | GND | 共地 |

若未接回执线，请把 *CAR_CFG_UNO_ACK_ENABLE* 置 0（默认即为 0），此时固件不会等待回执确认。

### 软件部署

#### 软件环境搭建

参考[UniRTOS快速入门](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html)完成开发环境安装，并确认*unirtos-cli*可在PowerShell中使用。编译并下载UNO固件另需安装Arduino IDE。

#### 代码拉取

```bash
unirtos-cli new -r unirtos-maker-examples
cd unirtos-maker-examples/sound_seeking_car
```

#### 项目结构

代码按模块分层：

```text
main/
├── inc/                      #用户配置（唯一需要修改的目录）
│   └── car_config.h          #全部可调参数：串口引脚、控制律、打断判定、任务参数
└── src/                      #实现部分（正常无需改动）
    ├── app_main.c            #应用入口：设置 GPIO 电压并启动小车控制
    ├── common/               #公共组件：日志宏、毫秒计时
    └── car/                  #小车运动控制
        ├── car_control.c/.h  #控制状态机 + 对外接口（模式、循声、原始指令）
        └── uart/             #串口传输层
            ├── car_uart_sound.c/.h  #UART0：声源模块行解析
            └── car_uart_uno.c/.h    #UART1：向 UNO 下发指令，可选 CMD 回执
```

#### 修改配置参数

全部可调参数集中在 [main/inc/car_config.h](main/inc/car_config.h)。最常用的几项：

| 配置项 | 默认值 | 说明 |
| :--- | :--- | :--- |
| *CAR_CFG_SOUND_UART_TX_PIN* / *CAR_CFG_SOUND_UART_RX_PIN* | 39 / 38 | 声源定位模块 UART0 引脚，改动后需同步调整接线。 |
| *CAR_CFG_UNO_UART_TX_PIN* / *CAR_CFG_UNO_UART_RX_PIN* | 18 / 17 | UNO UART1 引脚，改动后需同步调整接线。 |
| *CAR_CFG_TURN_MS_PER_DEG* | 11 | 原地每转 1 度所需毫秒数，**必须实测标定**。 |
| *CAR_CFG_DEAD_ZONE_DEG* | 10 | 对准死区，偏差不超过该值时不转向。 |
| *CAR_CFG_TURN_DIR_INVERT* | 1 | 0 = 角度 0~180° 右转、180~360° 左转；1 = 左右互换。实测小车朝反方向走时置 1。 |
| *CAR_CFG_TURN_SETTLE_MS* | 50 | 转向结束到开始前进之间的静置时长。 |
| *CAR_CFG_FORWARD_MS* | 2000 | 每个动作周期前进的时长。 |

标定 *CAR_CFG_TURN_MS_PER_DEG* 的方法：

1. 烧录固件后断开声源定位模块，避免角度帧干扰。
2. 让 UNO 持续执行 `L` 或 `R`，保持 2000 ms，量出车体实际转过的角度 θ。
3. 计算 *CAR_CFG_TURN_MS_PER_DEG* = 2000 ÷ θ，取整后写入配置文件并重新编译。

例如 θ 为 180 度时取 11，θ 为 200 度时取 10。若原地转向速度不均匀，可在两个方向上分别标定后取均值。

#### 编译工程

```bash
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA
```

构建成功后，命令行末尾将显示：

```Plain
SUCCESS: Unirtos project built successfully!
```

#### 烧录 UNO

用 Arduino IDE 打开 [uno_fw/uno_car.ino](uno_fw/uno_car.ino)，选择正确的板型与端口后上传。

UNO 固件识别的单字节指令：`F` 纯前进、`A` 超声波避障前进、`B` 后退、`L` 左转、`R` 右转、`S` 停车、`+`/`-` 加减速（0~10 档）。

### 验证项目

1. 长按开发板电源键（S1）开机，使用EPAT从上电开始抓取日志，配置方法参考[日志调试教程](https://www.quectel.com.cn/unirtos/docs?docs_page=快速上手/日志调试/日志调试.html)，按*[car]*过滤日志。
2. 出现*[car] [sound] [init] UART0 ready, tx=pin39 rx=pin38 baud=115200*表示声源通道就绪；出现*[car] [uno] [init] UART1 ready, tx=pin18 rx=pin17 baud=9600*表示UNO通道就绪。
3. 在声源定位模块前拍手或播放声音，确认日志打印*[car][sound][rx] angle=xxx.x deg*。
4. 断开 USB，使用电池供电，开机后在声源定位模块前拍手或播放声音，观察小车是否跟着声音方向前进。

若小车始终不动，请按日志打印排查：

| 日志未打印内容      | 可能原因                      |
| ------------------- | ----------------------------- |
| [sound] [rx] angle= | 声源模块接线或波特率不对      |
| [ctrl] [stable]     | 方位不稳定或帧数/时间窗凑不满 |
| [ctrl] [plan]       | 触发条件没有满足              |
| [uno] [tx]          | UNO 接线或波特率不对          |

### 运行说明

#### 启动流程

1. `car_control_start()` 依次初始化 UART0（声源模块）与 UART1（UNO）。
2. 控制任务以自动模式启动，等待稳定的方位。

#### 动作周期

```text
IDLE（空闲）
  | 4 帧一致角度（3 秒内）
  v
TURN（偏差在死区内则跳过）-> SETTLE -> FORWARD
  | 时长到
  v
COOLDOWN（CAR_CFG_COOLDOWN_MS）-> IDLE
```

- **方位校验**：角度帧进入环形缓存。凑满 *CAR_CFG_STABLE_FRAMES* 帧、彼此偏差都在 *CAR_CFG_STABLE_SPREAD_DEG* 以内，**且全部落在 *CAR_CFG_STABLE_WINDOW_MS* 时间窗内**，才取均值作为方位。跨度更长的组合属于过期数据，不会触发动作。跨越 0/360 度时按最短弧差处理，不会误判。
- **声源打断**：动作期间角度帧继续进入环形缓存。当一组一致帧的方位与正在执行的方位相差超过 *CAR_CFG_BARGE_DELTA_DEG* 时，立即停车并按新方位重新开始周期。前进时长不变，因此不会持续前进。要求方位确实发生变化，是为了避免直行时角度不变导致不断自我打断。
- **冷却时间**：每个周期结束先静置，等电机噪声散去再重新信任声源模块。

# 应用演示

在声源定位模块附近说话，小车先原地转向对准声源，转向到点停车、静置 50 ms 后前进 2000 ms，随后停车并进入 500 ms 冷却；冷却期间再次拍手不会立刻起步，冷却结束后才响应下一个方位。若新方位与当前对准方向相差超过 40 度且凑满一致帧，小车会中断当前动作、按新方位重新开始周期。

详细视频演示请参考 *media/sound_seeking_example.mp4*。

## 社区与支持

- [UniRTOS 社区](https://forumschinese.quectel.com/c/66-category/66)：在官方中文论坛交流问题、分享项目。
- [移远英文论坛](https://forums.quectel.com/)：使用英文交流移远模组相关问题。
- [问题反馈](https://github.com/UniRTOS/unirtos-maker-examples/issues)：反馈代码或文档问题，并提供复现步骤。
- [贡献修复或新示例](https://github.com/UniRTOS/unirtos-maker-examples/pulls)：提交 Pull Request，附上改动说明和验证结果。
