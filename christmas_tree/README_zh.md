# 智能圣诞树

[English](README.md)

智能圣诞树是一个基于UniRTOS构建的节日装饰示例，使用EG800Z QuecZ开发板、1.54寸240×240 ST7789 LCD、240颗WS2812灯带、AHT20温湿度传感器、光敏模块和HC-SR501人体红外传感器。

本项目将传感器采集、事件驱动架构和灯光渲染结合：LCD显示圣诞主题界面（标题、线框圣诞树、动态下雪动画）与实时温湿度、灯光状态；灯带提供彩虹流动、跑马灯、闪烁、呼吸、彗星拖尾、圣诞红绿白六种效果，可通过按键中断循环切换，灯带每次由灭转亮时也会自动切换下一效果。光敏电压高于阈值或感应到人体活动时灯带自动点亮，反之熄灭，屏幕Light状态与灯带同步。

该项目重点展示UniRTOS在双SPI外设协同、ADC、GPIO中断、PWM、消息队列与事件订阅/发布解耦、多任务协同方面的能力，可作为智能装饰灯、传感器联动和事件驱动应用的参考示例。

<img src="./media/christmas_tree.png"  />

## 开发资源

| 资源名称         | 数量 | 简要描述                                            | 获取方法                                                     |
| :------- | :--- | :------- | :------- |
| QuecZ开发板      | 1    | EG800Z开发板，项目构建配置使用EG800ZCN_LA           | [点此购买](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| USB数据线        | 1    | 用于连接PC和开发板，非“仅充电”类型的USB-A转USB-C    | 自行准备                                                     |
| PC               | 1    | 系统为Windows 10/Windows 11                         | 自行准备                                                     |
| ST7789 LCD模块   | 1    | 1.54英寸、240×240像素，SPI接口，带CS/DC/RES/BLK引脚 | [参考链接](https://item.taobao.com/item.htm?abbucket=4&id=926838660153&mi_id=0000GnSF5GYavY6ixB67qT7gJACrvyYrlQE2oLnvrReaTQw&ns=1&priceTId=2147828a17960020276161344e1e56&skuId=5974085779299&spm=a21n57.1.hoverItem.3&utparam={) |
| WS2812灯带       | 1    | 240颗灯珠，灯带缠绕于螺旋塔支架                     | [参考链接](https://detail.tmall.com/item.htm?ali_refid=a3_mm_12852562_1778064_116286300242:1841647946:H:灯带夜市摆摊专用:b959ac652fa3ad0d1923eba18c67083b&ali_trackid=282_b959ac652fa3ad0d1923eba18c67083b&id=1093713035267&mi_id=00004Jr21aXlloU_W3KCNTbyARn1dtT5Fbr2aebJgfz6dAY&mm_sceneid=1_0_6845088244_0_1&priceTId=213e017c17957782515961489e2a5f&skuId=6152171737224&spm=a21n57.1.hoverItem.4&utparam={) |
| AHT20模块        | 1    | 温湿度传感器，本示例温湿度数据来源                  | [参考链接](https://item.taobao.com/item.htm?abbucket=4&id=948969915117&mi_id=0000bBtE7IYj0KJyrq94y51hkmo2CYhmabfQy14U1ZJ2DqM&ns=1&priceTId=2147832817967188361045549e1ec9&skuId=6029708599450&spm=a21n57.1.hoverItem.2&utparam={) |
| 光敏模块         | 1    | 感应环境光变化                                      | [参考链接](https://item.taobao.com/item.htm?abbucket=4&id=695188142448&mi_id=0000aMpVVzHarF2EPLX9z4J13j4mqgHoiK1dZM5hhf3uRYg&ns=1&priceTId=215047c917960038868653950e2013&skuId=4935274241781&spm=a21n57.1.hoverItem.4&utparam={) |
| HC-SR501模块     | 1    | 人体红外感应，探测人体活动                          | [参考链接](https://detail.tmall.com/item.htm?ali_refid=a3_mm_12852562_1778064_116286300242:1256430174:N:传感器红外线:a81be98c138df003fac813b375be50f5&ali_trackid=1_a81be98c138df003fac813b375be50f5&id=614313963358&mi_id=000082qbmo46rjPNBQmaCASisXg939gFCyq4Q35p4PMBZ5s&mm_sceneid=1_0_666480043_0_0&priceTId=215047c917960035030313554e2013&skuId=4320694984111&spm=a21n57.1.hoverItem.7&utparam={) |
| 杜邦线及电源     | 按需 | 用于外设连接，并提供满足灯带负载要求的独立电源      | 自行准备                                                     |
| 圣诞树支架及辅材 | 1套  | 可使用亚克力底盘、亚克力管、透明鱼线搭建螺旋塔支架  | 自行准备                                                     |

## 快速上手

### 硬件连接

接线前请断电。引脚编号为开发板引脚编号，而非GPIO编号。

| 外设信号         | 开发板连接 | 说明                                      |
| :------- | :--------- | :--- |
| LCD VCC/GND      | 3.3 V/GND  | 与开发板共地                              |
| LCD SDA（MOSI）  | PIN 63     | SPI1_MOSI，复用功能1                      |
| LCD SCL（SCLK）  | PIN 49     | SPI1_SCLK，复用功能1                      |
| LCD CS           | PIN 64     | SPI1_SSn0，复用功能1，硬件片选            |
| LCD DC           | PIN 25     | GPIO26，复用功能0                         |
| LCD RES          | PIN 66     | GPIO8，复用功能0                          |
| LCD BLK          | PIN 62     | PWM0，复用功能5，背光调光                 |
| 灯带VCC/GND      | 5 V/GND    | 240颗灯珠接开发板5 V引脚                  |
| 灯带DIN          | PIN 67     | SPI0_MOSI，复用功能1                      |
| AHT20 VCC/GND    | 3.3 V/GND  | 与开发板共地                              |
| AHT20 SCL        | PIN 57     | 复用功能4（GPIO18），软件模拟I2C          |
| AHT20 SDA        | PIN 58     | 复用功能4（GPIO19），软件模拟I2C          |
| 光敏模块AO       | ADC0       | 模拟输出，量程默认1/2分压，最大3.2 V      |
| HC-SR501 VCC/GND | 5 V/GND    | 按模块规格供电，OUT为3.3 V电平            |
| HC-SR501 OUT     | PIN 22     | 复用功能0（GPIO1），输入采集              |
| 效果按键         | PIN 50     | 复用功能0（GPIO37），内部上拉，下降沿中断 |

1. 按上表连接各外设，确保所有部分共地。
2. LCD使用SPI1，灯带使用SPI0。SPI0初始化会将PIN 66复用为SPI0_SSn0，抢占LCD复位脚；LCD驱动在每次发送前校验并恢复PIN 66的GPIO复用，请勿移除该防护逻辑。
3. HC-SR501上电后约1分钟为预热期，期间输出可能反复跳变，属正常现象。
4. 灯带效果按键按下接地触发，硬件消抖与300 ms软件消抖已启用。
5. 使用USB数据线连接开发板和PC。

### 软件部署

#### 开发环境搭建

参考[UniRTOS快速入门](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html)完成开发环境安装，并确认unirtos-cli可在PowerShell中使用。

#### 代码拉取

新开启PowerShell窗口，执行以下命令：

```PowerShell
unirtos-cli new -r unirtos-maker-examples
cd unirtos-maker-examples/christmas_tree
```

#### 项目结构

```text
christmas_tree/
├── main/
│   ├── inc/
│   │   └── config.h          # 引脚、外设参数、灯效速度及日志开关
│   └── src/
│       ├── main.c            # 应用入口：启动任务拉起各模块
│       ├── event_manager/    # 事件订阅/发布（模块间解耦）
│       ├── app_logic/        # 光敏/人体事件联动灯带开关
│       ├── lcd/              # ST7789驱动、圣诞UI、下雪动画、Light状态
│       ├── font/             # 比例宽度点阵字库（正文24px/标题32px）
│       ├── ws2812/           # 灯带驱动、六种灯效、按键中断切换
│       ├── aht20/            # 软件I2C温湿度驱动与采集任务
│       ├── light_sensor/     # ADC0光敏采集任务
│       └── pir_sensor/       # HC-SR501电平采集任务
├── menuconfig/               # 项目功能配置
├── CMakeLists.txt            # 项目构建脚本
├── env_config.json           # UniRTOS环境配置
├── README.md                 # 英文说明
└── README_zh.md              # 中文说明
```

#### 修改配置参数

全部硬件与应用参数集中在[main/inc/config.h](main/inc/config.h)。下表为常用配置参数：

| 配置类别 | 配置项 | 说明 |
| :------- | :----- | :--- |
| 屏幕几何 | `LCD_WIDTH/HEIGHT`、`LCD_MADCTL`、`LCD_X/Y_OFFSET` | 换屏或画面偏移/镜像时调整。 |
| 灯带规模 | `WS2812_LED_COUNT` | 灯珠数量，默认240。 |
| 灯效速度 | `WS2812_FRAME_MS`、`WS2812_HUE_STEP_X256`、`WS2812_CHASE_STEP_MS`、`WS2812_BLINK_PERIOD_MS`、`WS2812_BREATH_PERIOD_MS`、`WS2812_COMET_*`、`WS2812_CANDY_*` | 各效果的帧率与运动速度。 |
| 亮度 | `WS2812_BRIGHTNESS`、`lcd_set_backlight()`调用值 | 灯带与屏幕背光亮度。 |
| 联动阈值 | `STRIP_LIGHT_ON_MV` | 光敏电压高于此值(mV)或感应到人时点亮灯带，默认1700。 |
| 上电换效 | `WS2812_CYCLE_ON_POWER` | 1=灯带灭转亮时自动切换下一效果；0=保持上次效果。 |

#### 构建项目

在PowerShell中执行：

```PowerShell
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA
```

编译型号与[env_config.json](env_config.json)保持一致。构建成功后，命令行末尾将显示：

```Plain
SUCCESS: Unirtos project built successfully!
```

通过QFlash工具将生成的固件烧录至开发板。

#### 验证项目

1. 开发板开机后，使用EPAT从上电开始抓取日志，配置方法参考[日志调试教程](https://www.quectel.com.cn/unirtos/docs?docs_page=快速上手/日志调试/日志调试.html)，搜索`[tree]`过滤日志。
2. 屏幕应显示Christmas标题、左侧圣诞树与动态下雪动画，右侧Temp/Hum/Light三行数据；温湿度每3秒刷新。
3. 遮挡/照射光敏模块，观察`[tree] light`电压日志变化；电压高于1700 mV或走近HC-SR501感应区时，灯带点亮且屏幕显示`Light: on`，反之熄灭显示`Light: off`。
4. 使用按键验证效果切换，切换时日志输出`effect -> 名称`。

| 操作 | 预期行为 |
| :--- | :------- |
| 短按按键 | 按彩虹 → 跑马灯 → 闪烁 → 呼吸 → 彗星 → 圣诞色的顺序循环切换。 |
| 灯带由灭转亮（联动触发） | 自动切换到下一效果（`WS2812_CYCLE_ON_POWER=1`时）。 |
| 观察彗星效果 | 亮头带渐暗尾沿螺旋塔盘旋上升。 |
| 观察呼吸效果 | 全带亮度3秒周期起伏，每周期换色。 |

以下为日志片段示例，实际数值随硬件和配置变化：

```Plain
[tree] event_manager_init: event: manager ready
[tree] lcd_init: lcd: ready 240x240 offset=(0,0)
[tree] ws2812_init: ws2812: ready pin=67 func=1 leds=240 ...
[tree] pir_task_entry: pir: person detected
[tree] app_logic_refresh: logic: strip on (bright=0 person=1)
[tree] ws2812_set_on: ws2812: power-on cycle -> comet
```

屏幕不显示时，优先检查供电、共地、PIN 66复位脚复用是否被恢复（日志有`RST pin ... restore`告警属自动修复）。灯带不亮时，检查独立供电、共地、DIN方向和PIN 67接线。温湿度显示`--`时，检查AHT20接线与软件I2C引脚配置。

## 效果演示

### LCD显示

<img src="./media/lcd.jpg" style="zoom: 33%;" />

### 灯光效果

[media/light_tree.mp4](./media/light_tree.mp4)

## 社区与支持

- [UniRTOS 社区](https://forumschinese.quectel.com/c/66-category/66)：在官方中文论坛交流问题、分享项目。
- [移远英文论坛](https://forums.quectel.com/)：使用英文交流移远模组相关问题。
- [问题反馈](https://github.com/UniRTOS/unirtos-maker-examples/issues)：反馈代码或文档问题，并提供复现步骤。
- [贡献修复或新示例](https://github.com/UniRTOS/unirtos-maker-examples/pulls)：提交 Pull Request，附上改动说明和验证结果。
