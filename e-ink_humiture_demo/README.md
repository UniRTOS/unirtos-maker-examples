[English](README.md) | [简体中文](README_ZH.md)

# EG800Z-CN: E-Paper Temperature and Humidity Demo

## Project Overview

This UniRTOS external application displays AHT20 temperature and humidity
readings and short text received over MQTT on a 3.7-inch e-paper display. A
sensor task periodically samples the AHT20; a display task updates the screen
when sensor data or a label is available.

## Features

- Read AHT20 temperature and humidity through software I2C using GPIO.
- Control the e-paper display over SPI.
- Subscribe to MQTT messages and display their text in the label area.
- Perform an initial full-screen refresh followed by regional refreshes.
- Buffer up to 8 labels; discard the oldest when the queue is full.

## Development Preparation

### Hardware Requirements

- Quectel EG800Z-CN Pico development board.
- 3.7-inch e-paper module supported by the EPD_3IN7 driver.
- AHT20 temperature and humidity sensor.
- A usable SIM card and cellular data connection.
- USB data cable, suitable wiring and power supply.

### Hardware Connections

The numbers below are **module physical PINs**, not necessarily Pico header
numbers. Some are not exposed on the Pico headers or may be shared with onboard
functions, including the SIM interface. Check the actual board schematic and
wiring before connecting them.

#### AHT20 Temperature and Humidity Sensor

| AHT20 pin | EG800Z-CN connection | Description |
| --- | --- | --- |
| VCC | 3.3 V | Sensor power |
| GND | GND | Common ground |
| SCL | Module PIN 28 | Software-I2C clock |
| SDA | Module PIN 25 | Software-I2C data |

#### EPD_3IN7 E-Paper Module

| E-paper pin | EG800Z-CN connection | Description |
| --- | --- | --- |
| VCC | 3.3 V or 5 V, according to the display board specification | Check the board label/manual |
| GND | GND | Common ground |
| DIN | Module PIN 63 | SPI MOSI |
| CLK | Module PIN 49 | SPI clock |
| CS | Module PIN 64 | Chip select |
| DC | Module PIN 67 | Data/command select |
| RST | Module PIN 66 | Reset |
| BUSY | Module PIN 29 | Busy status output |

The AHT20 driver and e-paper interface use 3.3 V I/O. Connect all grounds
together and verify the display adapter's supported supply voltage before
powering on.

### Software Requirements

- UniRTOS SDK 1.0.5, as configured in `env_config.json`.
- UniRTOS command-line build environment.
- An MQTT client for sending test messages and a supported device log viewer.

## Quick Start

### 1. Set Up the Development Environment

Follow the [UniRTOS Quick Start](https://docs.quectel.com/zh/UniRTOS/UniRTOS%E6%96%87%E6%A1%A3/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B/%E5%BF%AB%E9%80%9F%E4%B8%8A%E6%89%8B.html)
to install the toolchain and prepare the SDK.

### 2. Project Structure

```text
humiture_demo/
├── main/
│   ├── inc/humiture_demo.h       # Shared settings and label interface
│   ├── src/humiture_demo.c       # Sampling and display tasks
│   ├── src/humiture_mqtt.c       # MQTT connection and subscription
│   ├── aht20/                    # AHT20 software-I2C driver
│   └── eink_sdk/                 # Display driver, fonts and drawing functions
├── media/                        # Images
├── menuconfig/                   # Application configuration
├── CMakeLists.txt                # External-app target and source collection
├── env_config.json               # UniRTOS SDK and module configuration
├── README.md                     # English documentation
└── README_ZH.md                  # Chinese documentation
```

### 3. Configure MQTT and Build

Before building, replace the example values in
[`main/src/humiture_mqtt.c`](main/src/humiture_mqtt.c):

- Set `MQTT_SERVER_ADDR` and `MQTT_SERVER_PORT` to your broker's hostname and
  TLS port, `MQTT_CLIENT_NAME` to your device's client ID, and
  `MQTT_USERNAME` / `MQTT_PASSWORD` to its credentials.
- Set `MQTT_CONTROL_TOPIC` to the topic you want to subscribe to, if different.
- Replace the placeholder `g_mqtt_ca_cert` content with the PEM-encoded CA
  certificate that verifies your broker's server certificate. The placeholder
  is not a usable certificate. Keep TLS server verification enabled.

The code uses MQTT 3.1.1, SIM ID 0 and PDP context 1. Do not commit the edited
source file with real credentials; use a device-specific account with limited
permissions. CA public certificates are not private keys: never put a CA
private key or other secret in the repository. Credentials compiled into
firmware may also be extracted from the device.

Prepare the environment and build from the project directory:

```powershell
unirtos-cli env-setup
unirtos-cli build -m EG800ZCN_LA -v EG800ZCNLAR01A01_OCPU_20261104
```

The firmware version is an example; use the version installed in your SDK.

### 4. Run and View Logs

Flash the firmware, connect the e-paper display and AHT20, and power on the
board. Once connected, the device subscribes at QoS 0 to `MQTT_CONTROL_TOPIC`
(`humiture_subscribe` by default). Use an MQTT client connected to the same
broker to publish plain text such as `Hello` to that topic. No newline or JSON
wrapper is required.

The display accepts up to 27 bytes per label; longer payloads are truncated.
Use printable ASCII: the label uses an ASCII font, not a Chinese font. Sensor
values and label length in logs vary with actual input:

```text
[emqx-humiture] subscribed to humiture_subscribe
[e-ink_humiture_demo] Sample: temperature=24.6 C, humidity=57.2%
[e-ink_humiture_demo] MQTT label queued, length=5/27
```

If no message appears, check cellular data connectivity, broker settings,
credentials, CA certificate and topic, then inspect the device logs. The
current code logs connection closure but does not implement application-level
automatic reconnection.

## Code Overview

### Application Workflow

```mermaid
flowchart TD
    app["UniRTOS application registry"] --> humiture_init["Initialize temperature/humidity demo"]
    app --> mqtt_init["Initialize MQTT task"]
    humiture_init --> sync["Create mutex and display semaphore"]
    sync --> sensor_task["Create sensor task"]
    sync --> display_task["Create display task"]

    sensor_task --> sample["Sample AHT20 via software I2C"]
    sample --> sample_ok{"Sample successful?"}
    sample_ok -->|Yes| update["Update temperature and humidity under mutex"]
    sample_ok -->|No| delay["Wait for next sampling interval"]
    update --> sensor_signal["Release display semaphore"]
    sensor_signal --> delay
    delay --> sample

    mqtt_init --> mqtt_connect["Connect to broker and subscribe"]
    mqtt_connect --> mqtt_rx["Receive MQTT message"]
    mqtt_rx --> queue["Enqueue label for display"]
    queue --> mqtt_signal["Release display semaphore"]

    display_task --> display_init["Initialize e-paper display"]
    display_init --> wait["Wait for display semaphore"]
    sensor_signal -. Notify .-> wait
    mqtt_signal -. Notify .-> wait
    wait --> read["Read latest temperature/humidity and a queued label, if available"]
    read --> refresh["Draw and refresh: full screen initially, then partial updates"]
    refresh --> wait
```

### Main Modules

**Application coordination (`main/src/humiture_demo.c`, `main/inc/humiture_demo.h`)**:
initializes shared state and synchronization, starts the sampling and display
tasks, and queues labels for display.

**Temperature and humidity sampling (`main/aht20/`)**: initializes and reads
the AHT20. The configured sampling interval is 3 seconds.

**MQTT text input (`main/src/humiture_mqtt.c`)**: connects to the broker,
subscribes to the configured topic and forwards received text to the display
queue.

**E-paper display (`main/eink_sdk/`)**: manages pins, SPI, the display
controller, drawing and fonts. The application refreshes the relevant regions
after the initial full-screen draw.

## Actual Display

![Actual e-paper display output](media/eink-display-demo.png)


## Notes

- Verify the actual board pin mapping and supply voltages before wiring.
- MQTT label text is limited to 27 bytes and intended for printable ASCII.
- The build command's firmware version is an example.
