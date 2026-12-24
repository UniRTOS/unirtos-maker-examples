# Miniature Remote-Controlled Drone

[中文](./README_zh.md)

With UniRTOS as the core runtime platform, this project reads the MPU6500 over SPI0, runs attitude estimation and PID control, and drives four motor outputs through PWM, while exchanging control and telemetry frames with a browser remote-control page over Alibaba Cloud MQTT. The flight stack includes six-face accelerometer calibration, gyro bias estimation, quaternion integration attitude estimation with slow gravity correction, PID angle/rate control, motor mixing, arming / disarming / emergency-stop logic, and a text-command diagnostic interface. The browser page provides dual virtual joysticks, connection status, and a debug console. Relying on the API-rich UniRTOS, the solution has good cross-module adaptability, making it suitable for scenarios such as drone education, flight-control prototyping and cellular-connected UAV development.

- Remove every propeller before power-on, calibration, arming, motor tests, or tuning.
- Motor outputs and arming are enabled. Prepare a test environment that can immediately disconnect motor power.
- Battery monitoring is disabled. There is no low-voltage protection in the current configuration; check the battery voltage before flight.

![](media/drone.png)

## Development Resources

| Accessory Name | Quantity | Description | How to Obtain |
| :--- | :--- | :--- | :--- |
| Pico development board | 1 | Hardware platform for running the project; must carry module model "EG800ZCN_LA". | [Buy here](https://www.quecmall.com/goods-detail/2c90800b987f06090198aca7bde100a6) |
| MPU6500 six-axis sensor | 1 | SPI-connected inertial measurement unit used for attitude measurement. | Self-provided |
| Motor driver / MOSFET | 4 | Verified 3.3 V-level motor driver or MOSFET stage; | Self-provided |
| Brushed motors and propellers | 4 | Four drive motors and matching propellers; remove all propellers during bench testing. | Self-provided |
| Drone frame | 1 | Used to mount the motors, the driver stages and the development board. | Self-provided |
| SIM card | 1 | SIM card with an active data plan, used to connect to the Alibaba Cloud MQTT broker. | Self-provided |
| Dupont wires | Several | Used to connect the development board, the IMU, the motor driver and the power supply. | Self-provided |
| USB data cable | 1 | Used to connect the PC and the development board; a USB-A to USB-C cable of the non "charge-only" type. | Self-provided |
| PC | 1 | System: Windows 10/Windows 11. | Self-provided |

In addition to the hardware, the following software and cloud resources are required:

| Resource | Description |
| :--- | :--- |
| Alibaba Cloud IoT Platform instance | Used for authentication and message forwarding between the drone device and the web device; record the MQTT endpoint of the instance. |

## Quick Start

### Hardware Connection

Connect the development board to the IMU and the motor driver as follows (the numbers are **module pins**). Use the Pico EVB pinout or schematic to confirm the corresponding header positions.

| Signal | Module pin | Function |
| --- | ---: | --- |
| Rear-left motor RL | 30 | Function 5 / PWM0 |
| Rear-right motor RR | 31 | Function 5 / PWM1 |
| Front-right motor FR | 32 | Function 5 / PWM2 |
| Front-left motor FL | 33 | Function 5 / PWM3 |
| IMU SPI0 CS | 66 | Function 0 / GPIO8, software CS |
| IMU SPI0 MOSI | 67 | Function 1 / SPI0_MOSI |
| IMU SPI0 MISO | 28 | Function 1 / SPI0_MISO |
| IMU SPI0 SCK | 29 | Function 1 / SPI0_SCLK |

1. Keep the development board and the motor system unpowered while wiring.
2. Connect the MPU6500 to the SPI0 pins above. Module pin 66 (`QOSA_GPIO_8`) is the software-controlled chip select pin.
3. Connect each PWM output to a verified motor driver or MOSFET. Verify motor location, rotation direction, flyback protection, supply current and common ground.
4. Insert the SIM card.
5. Connect the development board Type-C port to the PC.

### Software Deployment

#### Setting Up the Development Environment

Refer to the [UniRTOS Quick Start](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html) documentation to learn how to set up the development environment and complete the basic development workflow.

Verify the installed CLI version before continuing:

```powershell
unirtos-cli version
```

#### Pulling the Code

Open a new PowerShell window and run the following commands:

```Plain
# Pull the example repository
unirtos-cli new -r unirtos-maker-examples
# Enter the project directory
cd unirtos-maker-examples/miniature_remote-controlled_drone
```

#### Configuring Alibaba Cloud IoT

This system uses two separate devices in one Alibaba Cloud IoT product:

- the **drone device**, connected by the firmware over MQTT;
- the **web device**, connected by the browser over MQTT.

Both devices publish to their own `/user/update` topic and subscribe to their own `/user/get` topic. Create a cloud product rule / router so that updates from the web device are forwarded to the drone device's `/user/get` topic, and updates from the drone are forwarded to the web device's `/user/get` topic.

Example routing logic:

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

Use the actual instance, product, device names, data-destination ID, and topic permissions. Keep all device secrets out of version control.

#### Configuring the Project

1. Put the drone device endpoint (server address), ProductKey, DeviceName, and DeviceSecret in `main/inc/drone_cloud_config.h`.

```c
#define CAR_CLOUD_SERVER_ADDR    "your instance MQTT endpoint"
#define CAR_CLOUD_PRODUCT_KEY    "your ProductKey"
#define CAR_CLOUD_DEVICE_NAME    "drone_dev"
#define CAR_CLOUD_DEVICE_SECRET  "DeviceSecret of the drone device"
```

2. Review every value in `main/inc/board_config.h`, especially:
   - `BOARD_IO_VOLTAGE_MV=3300`;
   - the four motor pin / function / channel assignments;
   - MPU6500 SPI0 and the sensor-to-body rotation matrix;

3. The default sensor mapping is `body.x = sensor.y`, `body.y = -sensor.x`, `body.z = sensor.z`. Confirm the axis signs and every motor direction on the actual assembly.

#### Building the Project

Continue running the environment initialization command in the open PowerShell window:

```PowerShell
unirtos-cli env-setup
```

Then run the firmware build command:

```PowerShell
unirtos-cli build -m EG800ZCN_LA
```

After the build finishes, the end of the PowerShell window will show the firmware build result:

```Plain
SUCCESS: Unirtos project built successfully!
```

After the firmware builds successfully, flash it to the development board with QFlash.

### Configuring the Remote-Control Page

The maintained web source is `web/index.html`:

1. Open `web/index.html` in a local browser, serve `web/` from a static web server, or deploy the directory to a static host.
2. Select **Settings** and enter the Alibaba Cloud instance endpoint, ProductKey, the **web device** DeviceName, the web device DeviceSecret, and the connection protocol.
3. Use `wss` for encrypted browser transport. `ws` is unencrypted, and an HTTPS page cannot connect to `ws`.
4. Confirm that the configured web device name and permissions match the cloud routing script. The browser stores the settings and the web device secret.

`web/drone_remote.html` is generated output for direct use on mobile devices, for example by opening it in a phone browser to control the drone. Regenerate it after changing `index.html`, `style.css`, or the remote JavaScript files. A browser can open the generated file directly, while fullscreen and screen Wake Lock support depend on the browser and secure-context rules.

### Verify the Project

Perform all verification on a restrained, propeller-removed bench with independently accessible motor power:

1. Power the EVB and peripherals, confirm a 3.3 V GPIO domain, and verify that cloud and drone status appear in the page.
2. On a cold start with no valid calibration record, follow the six-face accelerometer prompts: level, nose up, nose down, right down, left down, then inverted. Keep the unit still for each face; each face includes a delay and sample period.
3. Calibration begins only when no valid record is available or when `CA` is issued from the web debug panel. A valid stored record skips the six-face sequence, but gyro bias is still measured while the unit is level, upright, and motionless.
4. After calibration, check `PS` and confirm MPU6500 readiness, axis signs, stable attitude, and expected temperature / chip-ID data.
5. Keep controls low and the arm button disabled until the page reports the device online and ready. Arming with throttle below 5% currently applies an idle motor output of 0.10; verify expected behavior before energizing the drivers.
6. Run `MFL`, `MFR`, `MRL`, and `MRR` one at a time from the disarmed debug panel. Verify wiring, location, direction, and supply behavior, and cut motor power immediately on unexpected motion. Tests are not hardware-synchronized and are not protected by a hardware watchdog.
7. Test disarm, emergency stop, cloud disconnect, and deliberate IMU failure with propellers removed. Note that a successful page send only indicates an attempted MQTT publish, not proof that the drone received it.
8. Stop if any axis, motor, power supply, link, or safety behavior is unexpected. Do not proceed to flight.

### Running Log

After the development board boots, use the EPAT tool to capture logs from power-up; refer to the [log debugging guide](https://docs.quectel.com/zh/UniRTOS/UniRTOS%E6%96%87%E6%A1%A3/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B/%E6%97%A5%E5%BF%97%E8%B0%83%E8%AF%95/%E6%97%A5%E5%BF%97%E8%B0%83%E8%AF%95.html) for configuration, and filter the log with `[drone]`. Use the log to confirm whether boot, cloud link and calibration states are normal:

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

`[cloud][ready] channel is up, waiting downlink commands` means the cloud channel is up. `face n/6 accepted` confirms that the calibration face passed; if a face is rejected, the log prints a readiness, movement or gravity-direction error and the flight control stays locked. Startup logs also print `[boot] flight arm=... motor output=... battery adc=...`; when the credentials are empty, `[cloud][init] credentials are not configured` is printed and the cloud service is not started.

See [DEBUGGING.md](DEBUGGING.md) for detailed field descriptions, calibration output, link and safety events, PID parameters, `PS`/`PG`/`PV`/`LOG` formats, filtering, and timing interpretation.

## Effect Demonstration

The actual demonstration video is located at media/drone.mp4

Web remote-control interface:

![](media/control.png)

## Project Structure

```text
main/inc/board_config.h       Pin, voltage-domain, PWM, battery, and safety settings
main/inc/drone_cloud_config.h Alibaba Cloud connection settings
main/src/app_main.c           Startup and main flight-control coordination
main/src/drivers/             SPI IMU, PWM, board I/O, storage, and calibration UART
main/src/flight/              Calibration, estimation, control, mixing, and safety
main/src/cloud/               MQTT transport, control frames, and remote-link handling
main/src/diag/                Diagnostics, command handling, and log buffering
web/index.html                Maintained remote-control page
web/drone_remote.html         Generated single-file mobile page
web/build_single.py           Generates the single-file page from web sources
DEBUGGING.md                  Detailed diagnostics, logging, tuning, and timing reference
```

## FAQ

- **Unstable flight attitude of the drone**: Make sure the `CA` calibration command has been sent; if the problem persists, adjust the PID parameters yourself.
- **The cloud never connects**: Check the log for `[drone][cloud][init] credentials are not configured` (an empty field in `main/inc/drone_cloud_config.h`) or `[drone][cloud][retry] open failed` / `connect timeout` / `link closed`. Confirm `CAR_CLOUD_SERVER_ADDR`, `CAR_CLOUD_PRODUCT_KEY`, `CAR_CLOUD_DEVICE_NAME` and `CAR_CLOUD_DEVICE_SECRET`, and verify the SIM card, antenna and cellular signal.
- **The web page shows cloud not connected**: Check whether the endpoint, ProductKey, web device name and secret in the settings panel are correct. Confirm that the web device and the drone device are created in the same product and that the cloud routing rule is active.
- **`MPU6500 WHO_AM_I` reads wrong or IMU initialization fails**: Check the SPI0 wiring (PIN66 / PIN67 / PIN28 / PIN29), the MPU6500 power supply, and whether the IO voltage is 3.3 V.
- **Motors do not spin or spin the wrong way**: With the drone disarmed and propellers removed, run `MFL` / `MFR` / `MRL` / `MRR` one at a time from the debug panel to verify each output. Check the PWM pin assignment, driver wiring, direction and common ground.
- **The drone drifts after arming**: This project has no position hold and only performs attitude correction, so it only keeps the drone's attitude stable and cannot stop the drone from moving.
- **Calibration never completes**: Make sure the unit is held still on each face and complete the six faces in the prompted order. Check the progress messages in the debug console.
- **The arm button stays unavailable**: The drone must be online, the cloud link connected, and a fresh challenge value received. Check that both the drone device and the web device are connected, and that the cloud routing rule forwards messages correctly.

## Community & Support

- [UniRTOS Community](https://forumschinese.quectel.com/c/66-category/66): Discuss issues and share projects on the official Chinese forum.
- [Quectel Forums](https://forums.quectel.com/): Discuss Quectel module topics in English.
- [Report an Issue](https://github.com/UniRTOS/unirtos-maker-examples/issues): Report code or documentation problems with reproduction steps.
- [Contribute a Fix or New Example](https://github.com/UniRTOS/unirtos-maker-examples/pulls): Submit a pull request with a summary of changes and verification results.
