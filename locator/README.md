# Smart Locator Demo

[中文](./README_zh.md)

The smart locator demo is a GNSS positioning and track-reporting solution built on UniRTOS.

With UniRTOS as the core runtime platform, this project obtains the position from the GNSS function built into the module and periodically reports it to the cloud over the cellular network using MQTT. The gnss-map service in the cloud receives the position, shows the device location in real time on the AMap (Gaode) map in a browser, saves the history, and lets you replay the route by time range. The device locates and reports once every 3 minutes; after each round it turns off GNSS and allows the system to enter low power, which reduces the power consumption of the whole device. Relying on the API-rich UniRTOS, the solution has good cross-module adaptability, making it suitable for scenarios such as vehicle, asset and personnel tracking prototypes and cellular IoT product development.

# Development Resources

| Accessory Name         | Quantity | Description                                                                                                  | How to Obtain |
| :---------------------- | :------- | :------------------------------------------------------------------------------------------------------------ | :------------- |
| Development board       | 1        | Hardware platform for running the project; must carry module model "EG800ZCN_LG" and support GNSS.            | [Buy here](https://www.quecmall.com/goods-detail/2c90800b9e4a2da8019e71fa2b3000df) |
| SIM card                | 1        | Must have an active data service, used to access the MQTT broker.                                             | Self-provided |
| Cellular antenna        | 1        | A cellular antenna matching the development board.                                                            | Self-provided |
| GNSS antenna            | 1        | An active GNSS antenna matching the development board; place it outdoors or by a window.                      | Self-provided |
| Cloud server            | 1        | Used to deploy the MQTT broker (mosquitto) and the gnss-map service; the MQTT and web ports must be open.     | Self-provided |
| AMap Web (JS API) key   | 1        | Used to show the map on the web page; apply for it on the AMap open platform.                                 | [AMap Open Platform](https://lbs.amap.com/) |
| PC                      | 1        | System: Windows 10/Windows 11.                                                                                | Self-provided |
| USB data cable          | 1        | Used to connect the PC and the development board; must not be a "charge-only" cable.                          | Self-provided |

# System Architecture

```Plain
Locator (UniRTOS) --MQTT (TCP:1883)--> mosquitto --subscribe gnss/location/+--> gnss-map service --WebSocket--> Browser (AMap)
                                                                                    |
                                                                                    +--> data/history.jsonl (history track)
```

- Device: in every cycle it starts GNSS and, once a fix is obtained, publishes the position to the topic `gnss/location/<deviceId>`.
- Server: subscribes to `gnss/location/+`, converts the reported WGS-84 coordinates into the GCJ-02 coordinates used by AMap, pushes them to the web page and saves the history track.
- Web page: shows the device location in real time and the history route for a selected time range.

# Quick Start

## Hardware Connection

1. Insert the SIM card into the development board and connect the cellular antenna.
2. Connect the GNSS antenna and place it outdoors or by a window (positioning usually fails indoors).
3. Connect the development board and the PC with the data cable.

## Server Deployment

### Deploying the MQTT Broker

Deploy mosquitto on the cloud server and create the accounts used by the devices. A sample configuration is in [gnss-map/mqtt/mosquitto.conf](gnss-map/mqtt/mosquitto.conf). Open the MQTT port (TCP 1883 by default) in the security group of the cloud server.

### Deploying the gnss-map Service

1. In [gnss-map/public/index.html](gnss-map/public/index.html), replace the `key=` parameter in the AMap script URL with your own Web (JS API) key, and configure the domain whitelist for the key on the AMap open platform (enter the server address). If your key requires a security key, also add the `_AMapSecurityConfig` setting to the page.

2. In the *gnss-map* directory, build and run the container:

```PowerShell
docker build -t gnss-map .
docker run -d --name gnss-map -p 18082:8080 `
  -e MQTT_URL=mqtt://<MQTT server address>:1883 `
  -e MQTT_USER=<server account> `
  -e MQTT_PASS=<server password> `
  -v gnss-data:/app/data `
  gnss-map
```

3. Open `http://<server address>:18082` in a browser. The connection status on the page shows "已连接" (connected) when everything works.

Server environment variables:

| Variable     | Default                | Description |
| :------------ | :---------------------- | :----------- |
| PORT         | 8080                   | Port the service listens on |
| MQTT_URL     | mqtt://127.0.0.1:1883  | MQTT broker address |
| MQTT_USER    | app                    | Account used by the server to subscribe |
| MQTT_PASS    | empty                  | Password used by the server to subscribe |
| DATA_DIR     | ./data                 | Directory where the history track is saved |
| HISTORY_DAYS | 7                      | Number of days the history track is kept |

Notes:

- The history track is saved in `DATA_DIR/history.jsonl` and is read back automatically after the service restarts. When deploying with Docker, this directory must be mounted (such as `-v gnss-data:/app/data` above), otherwise the history is lost when the container is recreated.
- At most 20000 track points are kept for each device.

## Software Deployment

### Setting Up the Development Environment

Refer to the [UniRTOS Quick Start](https://docs.quectel.com/zh/UniRTOS/UniRTOS文档/快速上手/快速上手.html) documentation to learn how to set up the development environment and complete the basic development workflow.

### Pulling the Code

Open a new PowerShell window and run the following commands:

```Plain
# Pull the example repository
unirtos-cli new -r unirtos-maker-examples
# Enter the project directory
cd unirtos-maker-examples/unirtos_locator
```

### Configuring the Project

The device parameters are at the beginning of [locator_demo.c](locator_demo.c). Modify them as needed:

```c
#define LOCATOR_LOCATE_INTERVAL_MS    (3 * 60 * 1000)   /* report cycle: 3 minutes */
#define LOCATOR_FIX_TIMEOUT_MS        90000             /* longest wait for a fix in each round */

#define LOCATOR_CLOUD_HOST            "<MQTT server address>"
#define LOCATOR_CLOUD_PORT            1883
#define LOCATOR_CLOUD_CLIENT_ID       "<device ID>"
#define LOCATOR_CLOUD_USERNAME        "<device account>"
#define LOCATOR_CLOUD_PASSWORD        "<device password>"
#define LOCATOR_CLOUD_TOPIC           "gnss/location/<device ID>"
```

Notes:

- The device ID may only contain `A-Z a-z 0-9 _ -`, with a length of 1 to 32, and must be unique for each device. Keep the device ID in the topic the same as `LOCATOR_CLOUD_CLIENT_ID`.
- The device account needs publish permission on the broker, and the server account needs subscribe permission.
- If the device is used in a place where positioning is slow (such as indoors), increase `LOCATOR_FIX_TIMEOUT_MS`. After a timeout nothing is reported in that round, and the next round locates again.
- The project uses SIM 0 and PDP channel 1 (`LOCATOR_SIM_ID`, `LOCATOR_PDP_CID`). Modify them if your network configuration is different.

### Building the Project

Continue running the environment initialization command in the open PowerShell window:

```PowerShell
unirtos-cli env-setup
```

Then run the firmware build command (if the module model is not EG800ZCN_LG, replace it with the model you actually build for):

```PowerShell
unirtos-cli build -m EG800ZCN_LG -d <project directory>
```

After the build finishes, the end of the PowerShell window will show the firmware build result:

```Plain
SUCCESS: Unirtos project built successfully!
```

After the firmware builds successfully, flash it to the development board with QFlash.

### On-Board Verification

1. After the development board powers on, the device waits for network registration and then connects to the MQTT broker.
2. After the first successful fix (a cold start usually takes tens of seconds to one or two minutes, make sure the GNSS antenna can see the sky), `publish ok` appears in the log.
3. Open the web page. The device appears in the device list and its position is shown on the map.
4. The device keeps reporting at the 3-minute cycle. As the position changes, a history track line gradually forms on the map.

# Data Format

The device publishes a JSON message (UTF-8) to the topic `gnss/location/<deviceId>`, for example:

```JSON
{"lng":117.115588,"lat":31.821793,"speed":1.06,"alt":113.10,"ts":1796376645}
```

| Field | Type   | Description |
| :----- | :----- | :----------- |
| lng   | number | Longitude, WGS-84, decimal degrees |
| lat   | number | Latitude, WGS-84, decimal degrees |
| speed | number | Ground speed, taken from the GNSS interface, in knots |
| alt   | number | Altitude, in meters |
| ts    | number | Device system time, in seconds |

Notes:

- The device formats the longitude and latitude with integer arithmetic and does not depend on `%f` output. The GNSS interface returns the NMEA degrees-minutes format (`ddmm.mmmm`), which the code converts to decimal degrees before reporting.
- The server receives WGS-84 by default and converts it to the GCJ-02 coordinates used by AMap.
- For the complete device access description, see [gnss-map/DEVICE_API.md](gnss-map/DEVICE_API.md).

# Server API

| API | Description |
| :--- | :----------- |
| `GET /api/devices` | Latest position of all devices |
| `GET /api/history/<deviceId>?from=<ms>&to=<ms>&limit=<n>` | History track points of a device. `from` and `to` are the server receive time in milliseconds, `limit` defaults to 5000, GCJ-02 coordinates are returned |
| `DELETE /api/devices` | Clear all devices and history tracks |
| `GET /healthz` | Health check |

# Running Log

When the device is running normally, a log tool can capture a running log similar to the one below:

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

- `$GNRMC`: the recommended minimum GNSS sentence. The third field `A` means the fix is valid and `V` means no fix. Only RMC sentences are printed to keep the log short.
- `fix ok after xxxxms`: the time from starting GNSS to a successful fix in this round. On timeout, `no fix within ...ms, skip publish` is printed.
- `publish ok`: the module has sent the message out. The message uses QoS 0, so it does not guarantee that the server received it; check the web page and `/api/devices`.
- `stop requested, enter low power`: this round is done, GNSS is turned off and the system is allowed to sleep.

# Behavior Summary

- **Boot**: starts GNSS, waits for network registration (up to 30 seconds), connects to the MQTT broker (up to 10 seconds), initializes the low-power configuration and then enters the main loop.
- **Locate and report**: in each round GNSS is started and the device waits up to 90 seconds for a fix. If it succeeds, the position is reported once; otherwise nothing is reported in that round.
- **Report cycle**: 3 minutes, counted from the start of each round.
- **Low power**: after each round GNSS is turned off and the system is allowed to sleep. GNSS is started again at the beginning of the next round.
- **Reconnection**: if the MQTT connection is lost during sleep, the device reconnects before the next report.
- **History track**: the web page can show the track of the last 1 hour, 6 hours, 24 hours, 7 days or all. A device is drawn as a line with direction arrows and a start marker. Clicking a device shows the number of track points and the travelled distance.

# FAQ

- **The log always shows `$GNRMC,...,V,...` and `sat=0`**: GNSS has no fix. Check the GNSS antenna connection and move the device outdoors or by a window.
- **`no fix within 90000ms` in every round**: GNSS is restarted in every round, so after the ephemeris is lost it is close to a cold start and the first fix takes longer. Increase `LOCATOR_FIX_TIMEOUT_MS`, or check whether the hardware supports backup power to keep the ephemeris (`backup_power_enable`).
- **`gnss notify=5, err=9` in the log**: a firmware-loading notification that appears each time GNSS starts. It can be ignored as long as `fix acquired` follows and positioning works.
- **`mqtt not connected, skip publish` in the log**: MQTT is not connected. Check the network, the broker address, the account and password, and the security-group port.
- **The device log shows `publish ok` but the web page has no data**: with QoS 0, `publish ok` only means the module has sent it. Check that `MQTT_USER` of the server has subscribe permission, that the topic matches `gnss/location/<deviceId>`, and check `/api/devices`.
- **The map is blank or reports a key error**: configure the domain whitelist for the JS API key on the AMap open platform. If the key requires a security key, add `_AMapSecurityConfig` to the page and refresh.
- **The history track is lost after the service restarts**: the `DATA_DIR` directory is not mounted. Mount a data volume when deploying with Docker, such as `-v gnss-data:/app/data`.
- **The device shows as offline on the map**: the web page marks a device offline if it has not reported for 90 seconds. Since this project reports every 3 minutes, the device appears offline between two reports; this is normal, and the offline threshold in the page can be adjusted.
- **The speed on the page looks small**: the reported `speed` comes from the GNSS interface in knots (1 knot is about 1.852 km/h), while [gnss-map/DEVICE_API.md](gnss-map/DEVICE_API.md) specifies km/h. Multiply by 1.852 on the device, or convert on the server, if you need km/h.
- **Whether low power works**: there is no direct sleep print in the log. Call `qosa_lpm_set_sleep_debug()` to enable sleep logs, or measure the current during the sleep period.
