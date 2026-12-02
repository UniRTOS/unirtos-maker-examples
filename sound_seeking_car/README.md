# Sound Seeking Car

[简体中文](README_zh.md)

The Sound Seeking Car is a sound-localization autonomous car demo built on UniRTOS.

Running on a Quectel QuecDuino development board carrying the EG800ZCN_LA module, the demo receives angle reports from a sound localization module over UART0, parses the sound bearing relative to the car body, and forwards it as single-byte commands over UART1 to the Arduino UNO main board of the car. The UNO firmware drives the motors through a 74HCT595 shift register and PWM, so the car follows the sound and drives forward.

Operating mode: align to the reported bearing, drive forward one cycle, then wait for the next trigger. A new sound source that appears while the car is moving interrupts the current cycle, and the car re-aligns to the new bearing.

## Features

- Turns and moves toward the direction of the sound, then stops and waits for the next source
- A new sound source detected during motion interrupts the cycle: the car stops and re-aligns immediately, with the same forward duration
- Waits a configurable cooldown after each cycle so the sound module can settle before the next one

<img src="./media/sound_seeking_car.png" style="zoom: 50%;" />

## Development Resources

| Resource | Quantity | Description | How to Obtain |
| :--- | :--- | :--- | :--- |
| QuecDuino development board | 1 | Hardware platform for the demo; must carry the "EG800ZCN_LA" module. | [Buy here](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| Arduino UNO obstacle-avoidance car | 1 set | Car chassis with an Arduino UNO main board, a 74HCT595-based motor driver board, DC motors, and an HC-SR04 ultrasonic sensor. | [Reference link](https://item.taobao.com/item.htm?id=1030778130041&mi_id=0000RuW-gDmYqmdl1xP_rNbPzhjG1Bqte_7GIh7RXYUYrQs&spm=tbpc.boughtlist.suborder_itemtitle.1.116d2e8dwXaRi6&skuId=6210011631699) |
| Sound localization module | 1 | Periodically reports an `angle:xxx.0 deg` angle frame over UART. | [Reference link](https://item.taobao.com/item.htm?id=1059251787010&mi_id=0000sO1UDpwOVECbLgBHAACZStU1Kh60rdCvjSuSFZqO0cM&spm=tbpc.boughtlist.suborder_itemtitle.1.491b2e8ddXxyqR) |
| Logic level shifter | 1 | Recommended. The module UART runs at 3.3 V while the UNO runs at 5 V. | Prepare separately |
| Dupont wires | Several | Connect module UART0 to the sound localization module and module UART1 to the UNO serial port. | Prepare separately |
| USB data cable | 2 | One USB-A to USB-C data cable for the development board and one MicroUSB cable for the UNO; charge-only cables are not supported. | Prepare separately |
| PC | 1 | Windows 10 or Windows 11 for development, firmware flashing, and UNO programming. | Prepare separately |

In addition to the hardware, the following software resources are required:

| Resource | Description |
| :--- | :--- |
| Arduino IDE | Compiles and uploads the UNO firmware [uno_car.ino](uno_fw/uno_car.ino). |
| Sound localization module manual | Confirms the module baud rate, report format, and the orientation of the angle zero point. |

## Quick Start

### Hardware Connection

#### Sound Localization Module Wiring

Connect the sound localization module to UART0 of the development board:

| Module Pin | Development Board Pin | Notes |
| :--- | :--- | :--- |
| VCC | 3.3 V | Confirm the module's rated voltage |
| GND | GND | Common ground |
| TX | PIN 38 (UART0 RX) | Angle frames flow from module to board |

#### UNO Wiring

Connect the development board to the Arduino UNO with a level shifter in between:

| Development Board Pin | UNO Pin | Notes |
| :--- | :--- | :--- |
| PIN 18 (UART1 TX) | RX (D0) | Command downlink, 3.3 V to 5 V |
| PIN 17 (UART1 RX) | TX (D1) | Optional acknowledgment uplink, 5 V to 3.3 V |
| GND | GND | Common ground |

If the acknowledgment line is not wired, set *CAR_CFG_UNO_ACK_ENABLE* to 0 (it is already 0 by default); the firmware then does not wait for acknowledgements.

### Software Deployment

#### Development Environment Setup

Follow the [UniRTOS Quick Start](https://docs.quectel.com/en/UniRTOS/UniRTOS%20Documents/Quick%20Start/Quick%20Start.html) to install the development environment, and confirm that *unirtos-cli* is available in PowerShell. Compiling and flashing the UNO firmware additionally requires Arduino IDE.

#### Get the Code

```bash
unirtos-cli new -r unirtos-maker-examples
cd unirtos-maker-examples/sound_seeking_car
```

#### Project Structure

```text
main/
├── inc/                      #User configuration (the only directory you need to edit)
│   └── car_config.h          #All tunables: UART pins, control law, barge-in, task params
└── src/                      #Implementation (normally untouched)
    ├── app_main.c            #App entry: sets GPIO voltage and starts car control
    ├── common/               #Shared helpers: log macros, millisecond timers
    └── car/                  #Car motion control
        ├── car_control.c/.h  #Control state machine + public API (mode, seek, raw command)
        └── uart/             UART transport layer
            ├── car_uart_sound.c/.h  #UART0: sound module line parsing
            └── car_uart_uno.c/.h    #UART1: UNO command uplink with optional CMD acknowledgment
```

#### Configure the Parameters

All tunables live in [main/inc/car_config.h](main/inc/car_config.h). The most important ones:

| Item | Default | Description |
| :--- | :--- | :--- |
| *CAR_CFG_SOUND_UART_TX_PIN* / *CAR_CFG_SOUND_UART_RX_PIN* | 39 / 38 | UART0 pins for the sound localization module; update the wiring if you change them. |
| *CAR_CFG_UNO_UART_TX_PIN* / *CAR_CFG_UNO_UART_RX_PIN* | 18 / 17 | UART1 pins for the UNO; update the wiring if you change them. |
| *CAR_CFG_TURN_MS_PER_DEG* | 11 | Milliseconds per degree of in-place turning, **must be calibrated by measurement**. |
| *CAR_CFG_DEAD_ZONE_DEG* | 10 | Alignment dead zone; no turn when the deviation is within it. |
| *CAR_CFG_TURN_DIR_INVERT* | 1 | 0 = bearing 0~180 deg turns right and 180~360 deg turns left; 1 = swap left and right. Set to 1 when the car drives away from the sound. |
| *CAR_CFG_TURN_SETTLE_MS* | 50 | Settling time between the end of turning and the start of driving forward. |
| *CAR_CFG_FORWARD_MS* | 2000 | Forward duration of each cycle. |

Calibrating *CAR_CFG_TURN_MS_PER_DEG*:

1. Flash the firmware and disconnect the sound localization module to avoid angle frames interfering.
2. Keep the UNO executing `L` or `R` for 2000 ms and measure the angle θ the car actually turns.
3. Compute *CAR_CFG_TURN_MS_PER_DEG* = 2000 ÷ θ, round it, and rebuild.

For example, choose 11 when θ is 180 degrees, and 10 when θ is 200 degrees. If the in-place turning speed is uneven, calibrate both directions separately and use the average.

#### Build the Project

```bash
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA
```

When the build succeeds, the command line ends with:

```Plain
SUCCESS: Unirtos project built successfully!
```

#### Program the UNO

Open [uno_fw/uno_car.ino](uno_fw/uno_car.ino) in the Arduino IDE, select the correct board and port, and upload.

The UNO firmware recognises these single-byte commands: `F` plain forward, `A` ultrasonic avoidance forward, `B` backward, `L` turn left, `R` turn right, `S` stop, `+`/`-` speed up/down (levels 0~10).

### Verify the Project

1. Long-press the board power button (S1) to power on, then use EPAT to capture the log from power-up. See the [log debugging guide](https://www.quectel.com/unirtos/docs?docs_page=Quick%20Start/Log%20Debugging/Log%20Debugging.html) for configuration, and filter the log by *[car]*.
2. *[car] [sound] [init] UART0 ready, tx=pin39 rx=pin38 baud=115200* means the sound channel is ready; *[car] [uno] [init] UART1 ready, tx=pin18 rx=pin17 baud=9600* means the UNO channel is ready.
3. Clap or play a sound in front of the sound localization module, and confirm that the log prints *[car][sound][rx] angle=xxx.x deg*.
4. Disconnect USB, power the car from a battery, power it on, then clap or play a sound in front of the module and check whether the car drives toward the sound.

If the car never moves, work through the log:

| Log line not printed | Likely cause |
| -------------------- | ------------ |
| [sound] [rx] angle=  | Sound module wiring or baud rate is wrong |
| [ctrl] [stable]      | Bearing unstable, or frame count / time window not satisfied |
| [ctrl] [plan]        | Trigger conditions not met |
| [uno] [tx]           | UNO wiring or baud rate is wrong |

### How It Runs

#### Boot Sequence

1. `car_control_start()` initializes UART0 (sound module) and UART1 (UNO).
2. The control task starts in auto mode, waiting for a stable bearing.

#### Cycle Lifecycle

```text
IDLE
  | 4 consistent angle frames within 3 s
  v
TURN (skip when inside the dead zone) -> SETTLE -> FORWARD
  | duration reached
  v
COOLDOWN (CAR_CFG_COOLDOWN_MS) -> IDLE
```

- **Bearing validation.** Frames enter a ring buffer. Once *CAR_CFG_STABLE_FRAMES* frames all lie within *CAR_CFG_STABLE_SPREAD_DEG* of each other **and** all arrived within *CAR_CFG_STABLE_WINDOW_MS*, the mean bearing is used. A set spread over a longer span is stale and is not acted on. Straddling 0/360 degrees is handled with shortest-arc differences.
- **Sound source interruption.** Frames keep entering the ring buffer during the cycle. When a consistent set differs from the bearing being executed by more than *CAR_CFG_BARGE_DELTA_DEG*, the car stops and restarts the cycle toward the new bearing. The forward duration is unchanged, so the car never keeps driving indefinitely. Requiring a real bearing change is what stops straight driving from interrupting itself.
- **Cooldown.** Each cycle ends with a pause so motor noise can fade before the sound module is trusted again.

## Application Demo

Speak near the sound-source localization module: the car first turns in place to face the sound source. Once the turn completes it stops, holds still for 50 ms, then moves forward for 2000 ms, after which it stops and enters a 500 ms cooldown. A clap during the cooldown will not trigger an immediate start; the next direction is only responded to after the cooldown ends. If the new direction differs from the current heading by more than 40 degrees and enough consistent frames have accumulated, the car aborts its current action and restarts the cycle with the new direction.

For a detailed video demonstration, refer to *media/sound_seeking_example.mp4*.

## Community and Support

- [UniRTOS community](https://forumschinese.quectel.com/c/66-category/66): discuss issues and share projects on the official Chinese forum.
- [Quectel English forum](https://forums.quectel.com/): discuss Quectel module topics in English.
- [Report an issue](https://github.com/UniRTOS/unirtos-maker-examples/issues): report code or documentation problems and include reproduction steps.
- [Contribute a fix or a new example](https://github.com/UniRTOS/unirtos-maker-examples/pulls): submit a pull request with a change description and verification results.
