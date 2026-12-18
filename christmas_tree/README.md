# Smart Christmas Tree

[中文](README_zh.md)

Smart Christmas Tree is a festive decoration example built on UniRTOS, using an EG800Z QuecZ development board, a 1.54-inch 240 × 240 ST7789 LCD, a 240-LED WS2812 strip, an AHT20 temperature/humidity sensor, a photoresistor module, and an HC-SR501 PIR motion sensor.

The project combines sensor sampling, an event-driven architecture, and LED rendering. The LCD shows a Christmas-themed UI (title, outline tree, dynamic snowfall animation) with live temperature/humidity and light status. The strip provides six effects — rainbow flow, chase, blink, breathing, comet, and candy cane — cycled by a button interrupt; the effect also advances automatically each time the strip turns on from off. The strip lights up when the photoresistor voltage exceeds a threshold or motion is detected, and turns off otherwise; the on-screen Light state stays in sync.

This example demonstrates UniRTOS dual-SPI cooperation, ADC, GPIO interrupts, PWM, message queues, subscribe/publish event decoupling, and multitasking, and serves as a reference for smart decorative lighting, sensor linkage, and event-driven applications.

<img src="./media/christmas_tree.png"  />

## Development Resources

| Resource | Quantity | Description | How to Obtain |
| :------- | :------- | :---------- | :------------ |
| QuecZ development board | 1 | EG800Z board; the project build configuration uses EG800ZCN_LA. | [Buy here](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| USB data cable | 1 | Connects the PC and development board; use a data-capable (not charge-only) USB-A to USB-C cable. | Self-provided |
| PC | 1 | Windows 10/Windows 11. | Self-provided |
| ST7789 LCD module | 1 | 1.54-inch 240 × 240 pixels, SPI interface, with CS/DC/RES/BLK pins. | [Reference link](https://item.taobao.com/item.htm?abbucket=4&id=926838660153&mi_id=0000GnSF5GYavY6ixB67qT7gJACrvyYrlQE2oLnvrReaTQw&ns=1&priceTId=2147828a17960020276161344e1e56&skuId=5974085779299&spm=a21n57.1.hoverItem.3&utparam={) |
| WS2812 LED strip | 1 | 240 LEDs, wound on a spiral tower frame in this example. | [Reference link](https://detail.tmall.com/item.htm?ali_refid=a3_mm_12852562_1778064_116286300242:1841647946:H:灯带夜市摆摊专用:b959ac652fa3ad0d1923eba18c67083b&ali_trackid=282_b959ac652fa3ad0d1923eba18c67083b&id=1093713035267&mi_id=00004Jr21aXlloU_W3KCNTbyARn1dtT5Fbr2aebJgfz6dAY&mm_sceneid=1_0_6845088244_0_1&priceTId=213e017c17957782515961489e2a5f&skuId=6152171737224&spm=a21n57.1.hoverItem.4&utparam={) |
| AHT20 module | 1 | Temperature/humidity sensor; the source of the readings in this example. | [Reference link](https://item.taobao.com/item.htm?abbucket=4&id=948969915117&mi_id=0000bBtE7IYj0KJyrq94y51hkmo2CYhmabfQy14U1ZJ2DqM&ns=1&priceTId=2147832817967188361045549e1ec9&skuId=6029708599450&spm=a21n57.1.hoverItem.2&utparam={) |
| Photoresistor module | 1 | Senses ambient light changes. | [Reference link](https://item.taobao.com/item.htm?abbucket=4&id=695188142448&mi_id=0000aMpVVzHarF2EPLX9z4J13j4mqgHoiK1dZM5hhf3uRYg&ns=1&priceTId=215047c917960038868653950e2013&skuId=4935274241781&spm=a21n57.1.hoverItem.4&utparam={) |
| HC-SR501 module | 1 | PIR motion sensor; detects human activity. | [Reference link](https://detail.tmall.com/item.htm?ali_refid=a3_mm_12852562_1778064_116286300242:1256430174:N:传感器红外线:a81be98c138df003fac813b375be50f5&ali_trackid=1_a81be98c138df003fac813b375be50f5&id=614313963358&mi_id=000082qbmo46rjPNBQmaCASisXg939gFCyq4Q35p4PMBZ5s&mm_sceneid=1_0_666480043_0_0&priceTId=215047c917960035030313554e2013&skuId=4320694984111&spm=a21n57.1.hoverItem.7&utparam={) |
| Jumper wires and power supply | As needed | Connect the peripherals and provide an independent supply sized for the strip load. | Self-provided |
| Christmas tree frame and accessories | 1 set | An acrylic base plate, acrylic tube, and clear fishing line can be used to build the spiral tower frame. | Self-provided |

## Quick Start

### Hardware Connection

Disconnect power before wiring. Pin numbers refer to the development board pins, not GPIO numbers.

| Peripheral Signal | Board Connection | Description |
| :---------------- | :--------------- | :---------- |
| LCD VCC/GND | 3.3 V/GND | Share ground with the board. |
| LCD SDA (MOSI) | PIN 63 | SPI1_MOSI, alternate function 1. |
| LCD SCL (SCLK) | PIN 49 | SPI1_SCLK, alternate function 1. |
| LCD CS | PIN 64 | SPI1_SSn0, alternate function 1, hardware chip select. |
| LCD DC | PIN 25 | GPIO26, alternate function 0. |
| LCD RES | PIN 66 | GPIO8, alternate function 0. |
| LCD BLK | PIN 62 | PWM0, alternate function 5, backlight dimming. |
| Strip VCC/GND | 5 V/GND | The 240 LEDs connect to the board's 5 V pin. |
| Strip DIN | PIN 67 | SPI0_MOSI, alternate function 1. |
| AHT20 VCC/GND | 3.3 V/GND | Share ground with the board. |
| AHT20 SCL | PIN 57 | Alternate function 4 (GPIO18), software I2C. |
| AHT20 SDA | PIN 58 | Alternate function 4 (GPIO19), software I2C. |
| Photoresistor AO | ADC0 | Analog output; default scale is 1/2 division, 3.2 V max. |
| HC-SR501 VCC/GND | 5 V/GND | Power per module specification; OUT is 3.3 V logic. |
| HC-SR501 OUT | PIN 22 | Alternate function 0 (GPIO1), input sampling. |
| Effect button | PIN 50 | Alternate function 0 (GPIO37), internal pull-up, falling-edge interrupt. |

1. Connect the peripherals as shown above, with a common ground.
2. The LCD uses SPI1 and the strip uses SPI0. SPI0 initialization muxes PIN 66 to SPI0_SSn0, stealing the LCD reset pin; the LCD driver verifies and restores the PIN 66 GPIO mux before every transfer. Do not remove this guard.
3. The HC-SR501 has an approximately one-minute warm-up period after power-on, during which the output may toggle repeatedly. This is normal.
4. The effect button triggers on press-to-ground; hardware debounce and a 300 ms software debounce are enabled.
5. Connect the development board to the PC with the USB data cable.

### Software Deployment

#### Setting Up the Development Environment

Refer to [UniRTOS Quick Start](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html) to install the development environment, and make sure unirtos-cli is available in PowerShell.

#### Pulling the Code

Open a new PowerShell window and run:

```PowerShell
unirtos-cli new -r unirtos-maker-examples
cd unirtos-maker-examples/christmas_tree
```

#### Project Structure

```text
christmas_tree/
├── main/
│   ├── inc/
│   │   └── config.h          # Pins, peripheral parameters, effect speeds, log switches
│   └── src/
│       ├── main.c            # Application entry: boot task starts all modules
│       ├── event_manager/    # Subscribe/publish events (module decoupling)
│       ├── app_logic/        # Light/PIR event linkage driving the strip
│       ├── lcd/              # ST7789 driver, Christmas UI, snowfall, Light state
│       ├── font/             # Proportional bitmap fonts (24px body / 32px title)
│       ├── ws2812/           # Strip driver, six effects, button ISR cycling
│       ├── aht20/            # Bit-bang I2C sensor driver and sampling task
│       ├── light_sensor/     # ADC0 photoresistor sampling task
│       └── pir_sensor/       # HC-SR501 level sampling task
├── menuconfig/               # Project feature configuration
├── CMakeLists.txt            # Project build script
├── env_config.json           # UniRTOS environment configuration
├── README.md                 # English instructions
└── README_zh.md              # Chinese instructions
```

#### Modifying Configuration Parameters

All hardware and application parameters are centralized in [main/inc/config.h](main/inc/config.h). The table below lists the commonly used parameters:

| Category | Configuration | Description |
| :------- | :------------ | :---------- |
| Panel geometry | `LCD_WIDTH/HEIGHT`, `LCD_MADCTL`, `LCD_X/Y_OFFSET` | Adjust when changing panels or fixing image shift/mirroring. |
| Strip size | `WS2812_LED_COUNT` | Number of LEDs, default 240. |
| Effect speed | `WS2812_FRAME_MS`, `WS2812_HUE_STEP_X256`, `WS2812_CHASE_STEP_MS`, `WS2812_BLINK_PERIOD_MS`, `WS2812_BREATH_PERIOD_MS`, `WS2812_COMET_*`, `WS2812_CANDY_*` | Frame rate and motion speed of each effect. |
| Brightness | `WS2812_BRIGHTNESS`, the `lcd_set_backlight()` call value | Strip and LCD backlight brightness. |
| Linkage threshold | `STRIP_LIGHT_ON_MV` | Strip lights when the photoresistor voltage exceeds this value (mV) or motion is detected; default 1700. |
| Power-on cycling | `WS2812_CYCLE_ON_POWER` | 1 = advance to the next effect on off-to-on; 0 = keep the last effect. |

#### Building the Project

Run the following in PowerShell:

```PowerShell
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA
```

The module selection matches [env_config.json](env_config.json). After a successful build, the end of the command line shows:

```Plain
SUCCESS: Unirtos project built successfully!
```

Flash the generated firmware to the development board with the QFlash tool.

#### Verifying the Project

1. Power on the board and use EPAT to capture logs from startup. Refer to the [log debugging tutorial](https://www.quectel.com.cn/unirtos/docs?docs_page=快速上手/日志调试/日志调试.html) for configuration, then search for `[tree]` to filter logs.
2. The screen should show the Christmas title, the tree with dynamic snowfall on the left, and Temp/Hum/Light rows on the right; temperature and humidity refresh every 3 seconds.
3. Shade or illuminate the photoresistor and watch the `[tree] light` voltage logs. When the voltage exceeds 1700 mV or you approach the HC-SR501 sensing area, the strip lights up and the screen shows `Light: on`; otherwise it turns off and shows `Light: off`.
4. Use the button to verify effect cycling; each change logs `effect -> name`.

| Operation | Expected Behavior |
| :-------- | :---------------- |
| Short press | Cycle through rainbow → chase → blink → breathing → comet → candy cane. |
| Strip off-to-on (linkage triggered) | Automatically advance to the next effect (when `WS2812_CYCLE_ON_POWER=1`). |
| Observe comet mode | A bright head with a fading tail spirals up the tower. |
| Observe breathing mode | Whole-strip brightness rises and falls over 3 seconds, changing color each cycle. |

The following log fragments are examples; actual values depend on the hardware and configuration:

```Plain
[tree] event_manager_init: event: manager ready
[tree] lcd_init: lcd: ready 240x240 offset=(0,0)
[tree] ws2812_init: ws2812: ready pin=67 func=1 leds=240 ...
[tree] pir_task_entry: pir: person detected
[tree] app_logic_refresh: logic: strip on (bright=0 person=1)
[tree] ws2812_set_on: ws2812: power-on cycle -> comet
```

If the screen stays blank, check the supply, common ground, and whether the PIN 66 reset mux is being restored (a `RST pin ... restore` warning indicates automatic recovery). If the strip stays dark, check the independent supply, common ground, DIN direction, and PIN 67 connection. If temperature/humidity shows `--`, check the AHT20 wiring and software I2C pin configuration.

## Effect Demonstration

### LCD Display

<img src="./media/lcd.jpg" style="zoom: 33%;" />

### Lighting Effects

[media/light_tree.mp4](./media/light_tree.mp4)

## Community & Support

- [UniRTOS Community](https://forumschinese.quectel.com/c/66-category/66): Ask questions and share projects in the official forum (Chinese).
- [Quectel Forums](https://forums.quectel.com/): Discuss Quectel modules in English.
- [Report an Issue](https://github.com/UniRTOS/unirtos-maker-examples/issues): Report code or documentation problems with reproduction steps.
- [Contribute a Fix or Example](https://github.com/UniRTOS/unirtos-maker-examples/pulls): Submit a pull request with a summary and verification results.

