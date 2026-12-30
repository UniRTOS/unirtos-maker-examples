# Miniature Remote-Controlled Drone Debugging Guide
[中文](DEBUGGING_zh.md)

[Back to README.md](README.md)

> **WARNING: PROPELLER-REMOVED BENCH TESTING ONLY. NO FLIGHT.**
> The current configuration has **no battery monitor** and **no verified independent hardware watchdog**. Keep an independent motor-power disconnect within reach. A stalled task, blocked call, SPI failure, or software timeout must not be treated as proof that physical power was removed. PWM drives only verified motor-driver/MOSFET inputs, never a motor directly.

This guide describes the current firmware, not a flight qualification. Software logs do not prove real PWM synchronization, command latency, motor speed or thrust, hardware power behavior, or flight stability.

## Calibration and Startup

The flight task waits 5 seconds before initialization, configures the 3.3 V I/O domain, starts diagnostics and cloud handling, loads an MPU6500 calibration record if present, and opens PWM only when `BOARD_MOTOR_OUTPUT_ENABLED`, `BOARD_FLIGHT_ARM_ENABLED`, I/O, and the bench-without-watchdog condition permit it. `BOARD_BATTERY_MONITOR_ENABLED=0` means battery health is always treated as ready; the page reports the battery as unmonitored.

Startup behavior:

1. A valid nonvolatile six-face accelerometer record is loaded and the six-face sequence is skipped. Gyro bias is not stored; it is sampled again.
2. Without a valid record, or after `CA`, the firmware requires six poses in this order: level/upright, nose up, nose down, right down, left down, inverted. With the default body mapping, `body.x=sensor.y`, `body.y=-sensor.x`, and `body.z=sensor.z`.
3. Every face has a 5-second settle delay, then 300 samples at 5 ms intervals (about 1.5 seconds of sampling). Keep the unit completely still. Range on any raw axis greater than 1000 counts aborts the face.
4. A face is accepted only when gravity magnitude is strictly between 0.75 g and 1.25 g, the intended axis is above 0.8 g with the correct sign, and each other axis is strictly inside ±2.5 m/s². After all faces, each axis's positive-to-negative span must be strictly between 15 and 24.5 m/s².
5. Success computes axis bias as the midpoint and scale as `2*9.80665/span`. It is saved as a 36-byte CRC-checked record. A save failure leaves it usable only until reboot.
6. Gyro bias calibration then needs 300 accepted 1 kHz samples while corrected acceleration magnitude is strictly between 77.9 and 116.4 m/s² squared (about 0.9-1.1 g), Z is greater than 8.8 m/s², X and Y are strictly inside ±0.5 m/s², and every raw body gyro axis is strictly inside ±0.0873 rad/s (±5°/s). The firmware resets the accumulation if a sample fails those tests, so `gyro_cal=1` is the useful completion indication.

If the IMU is not ready, `CA` first attempts to reopen it. An early reopen failure prints `CA failed: IMU cannot be initialized.` and returns immediately, before the normal disconnect, output-zeroing, session discard, and calibration-clear actions; an armed UART session/challenge can therefore remain. After a successful reopen, `drone_safety_disconnect()` clears control safety/session state before calibration; the cloud debug challenge and queued events are cleared by `discard_remote_session()` only after the six-face calibration path completes or fails. The normal path zeros the normal motor array and writes it when PWM is available, clears calibration, and performs the six-face sequence synchronously. It prints `CA started; outputs locked. Remove propellers.` and later `CA complete; gyro bias calibration follows.` A failure in that normal path prints `CA failed; send CA to retry.`

Startup accepts MPU WHO_AM_I values `0x70`, `0x71`, `0x73`, and `0x74`. Use `PS` rather than expecting one universal identity.

## Command Reference

Commands are case-insensitive and tokens are separated by spaces. The optional calibration UART is 115200 baud, 8N1, 3.3 V TTL on module TX pin 18 and RX pin 17 (cross TX/RX). It is disabled by default. The UART accepts at most 39 text bytes per command, up to 64 received bytes per diagnostic-task cycle, and returns its help line for an invalid complete line. `PV` names are limited to 11 characters; the numeric parser accepts an optional sign and decimal with at most 7 integer digits.

Page debug commands require a connected, disarmed drone, a status/challenge no older than the page's limits, and a fresh command sequence. `MALL` is intentionally UART-only; the page rejects it.

### CA

See [Calibration and Startup](#calibration-and-startup). After IMU reopen, control safety/session state is cleared before calibration, while the cloud debug challenge and queued events are discarded only after the six-face path completes or fails; an early reopen failure returns before that cleanup.

### PS

`PS` queues the five diagnostic lines documented under [`PS` format](#ps-format).

### Motor Test Commands

`MFL` / `MFR` / `MRL` / `MRR`: Disarm required; PWM must be available. Drives only the named output to normalized `1.0` for `BOARD_MOTOR_TEST_PULSE_MS=2000 ms`, then writes zero. The flight task blocks during the sleep and pulse.

`MALL` (UART only): Disarm, PWM readiness, and IMU readiness required. Writes all four outputs to `1.0` for 2 seconds using the nonblocking test state machine. Cloud disconnect, accepted disarm/emergency, or loss of IMU readiness stops it.

- Index/order is **RL, RR, FR, FL**, corresponding to PWM0, PWM1, PWM2, PWM3 and module pins 30, 31, 32, 33.
- Normalized `1.0` becomes `1.0 * period`. Period is `(26 MHz / prescaler) / 78 kHz`, i.e. 333 integer counts with the current prescaler 1; `1.0` is nominal full duty and `0.0` is zero duty. `qosa_pwm_enable` is called once per channel.
- `drone_motors_test_single()` builds a four-channel array with only the selected channel at full output, then writes RL, RR, FR, FL in that strict software order once for the 2-second pulse. After the sleep it changes the selected channel in that array to zero and again writes all four channels in RL, RR, FR, FL order. There is no separate zero-all phase before the pulse. These software writes are not atomic or hardware-synchronized.
- The test pulse blocks the flight task, so its link, IMU, and control-loop polling is paused. `MALL` is polled by the normal loop, but this still relies on software and is not an emergency guarantee.
- A failed stop/write closes PWM in the relevant paths and locks flight output. Disabling or closing PWM is still not a substitute for an independently verified physical shutdown.

### PG and PV

`PG` lists all 26 runtime parameters, defaults/current values, and exact ranges. Values are fixed-point text even though the internal values are `float`.

`PV <name> <value>` sets a known parameter only while disarmed and only inside its table range. It resets controller PID state and yaw-hold state. A value is RAM-only; reboot loses it. The exact parameter ranges and behavior are documented under [PID and Filter Tuning](#pid-and-filter-tuning).

### LOG

- `LOG 0`: Stops new log records.
- `LOG 1`: Full `L` records, no faster than 10 ms per record.
- `LOG 2`: One `G` gyro record per qualifying 5 ms flight cycle, using the last 1 kHz FIFO sample.
- `LOG 3`: `L`, `P`, and `M` records with matching `t_ms`, no faster than 50 ms (nominal 20 Hz).

The record layouts and semantics are documented under [`LOG` records](#log-records).

## PID and Filter Tuning

All `PV` changes are rejected while armed, limited by the exact table below, applied in RAM only, and reset the PID/controller state. The initial values are:

| Group | Parameter | Default | Allowed range | Meaning in the controller |
| --- | --- | ---: | ---: | --- |
| Angle | `ANG_P` | 7.0 | 0.0 to 30.0 | Roll/pitch angle-loop P, converting attitude error to a rate target |
| Angle | `ANG_YP` | 3.0 | 0.0 to 30.0 | Yaw angle-loop P |
| Roll rate | `R_P` | 0.06 | 0.0 to 1.0 | P gain |
| Roll rate | `R_I` | 0.2 | 0.0 to 1.0 | Integral gain |
| Roll rate | `R_D` | 0.002 | 0.0 to 0.05 | Derivative gain |
| Roll rate | `R_WU` | 0.15 | 0.0 to 1.0 | Maximum I term contribution |
| Roll rate | `R_DFC` | 15.0 | 0.0 to 200.0 | Derivative low-pass cutoff, Hz |
| Pitch rate | `P_P` | 0.05 | 0.0 to 1.0 | P gain |
| Pitch rate | `P_I` | 0.2 | 0.0 to 1.0 | Integral gain |
| Pitch rate | `P_D` | 0.001 | 0.0 to 0.05 | Derivative gain |
| Pitch rate | `P_WU` | 0.15 | 0.0 to 1.0 | Maximum I term contribution |
| Pitch rate | `P_DFC` | 15.0 | 0.0 to 200.0 | Derivative low-pass cutoff, Hz |
| Yaw rate | `Y_P` | 0.3 | 0.0 to 2.0 | P gain |
| Yaw rate | `Y_I` | 0.01 | 0.0 to 1.0 | Integral gain |
| Yaw rate | `Y_D` | 0.0 | 0.0 to 0.1 | Derivative gain |
| Yaw rate | `Y_WU` | 0.0 | 0.0 to 1.0 | Maximum I term contribution |
| Yaw rate | `Y_DFC` | 35.5 | 0.0 to 200.0 | Derivative low-pass cutoff, Hz |
| Estimator | `RATE_FC` | 35.5 | 0.0 to 200.0 | Gyro-rate low-pass cutoff, Hz |
| Estimator | `ACC_W` | 3.0 | 0.0 to 50.0 | Accelerometer correction weight, per second, while motors are inactive |
| Command | `TILT` | 0.523598... | 0.05 to 0.8 | Maximum commanded roll/pitch angle, radians (default `PI/6`) |
| Trim/mixer | `TRIM_R` | 0.036 | -0.1 to 0.1 | Roll target trim, radians |
| Trim/mixer | `TRIM_P` | -0.033 | -0.1 to 0.1 | Pitch target trim, radians |
| Trim/mixer | `P_TOF` | -0.015 | -0.1 to 0.1 | Pitch normalized torque offset |
| Controller | `I_THR` | 0.6 | 0.0 to 0.9 | Normalized throttle below which roll/pitch integral is removed and cleared |
| Estimator | `ACC_WF` | 0.0 | 0.0 to 10.0 | Accelerometer correction weight, per second, while motors are active |
| Trim/mixer | `R_TOF` | -0.02 | -0.1 to 0.1 | Roll normalized torque offset |

`PG` and `PV` display six decimal places and the same ranges. `PV` results are exactly `PV <name>=<value> OK`, `unknown name`, `out of range`, or `rejected: disarm first`; an unknown name instead prints `PV error: unknown name; send PG for the list`.

Change one parameter at a time, record the previous value, and keep outputs unpowered whenever possible. Do not extrapolate safe gains from software validity checks:

- The controller accepts stick axes in `[-1,1]`, throttle in `[0,1]`, quaternion norm in `(0.9,1.1)`, and rates in `[-40,40]` rad/s.
- At armed throttle below 5%, outputs use `BOARD_MOTOR_IDLE_THRUST=0.10`. At or above 5%, normalized base thrust is `0.10 + (throttle-0.05)*0.90/0.95`.
- Acceleration correction occurs only when acceleration magnitude is strictly within 0.9-1.1 g.
- With motors active, `ACC_WF` is used instead of `ACC_W`; its default is zero, disabling that correction in motion.
- Landed gyro drift tracking starts only after 2 seconds with motors inactive, acceleration magnitude in the 0.9-1.1 g envelope, and gyro magnitude below 0.2 rad/s. Its low-pass cutoff is 0.159 Hz.
- `YAW` deadband is ±0.1: inside it, the command is zero and the stored yaw target is held; outside it, yaw targets update as the command requests rate.
- Torque values must stay finite and within `[-10000,10000]`. The mixer clamps final motor commands to `[0,1]`, while LOG 3 snapshots retain raw pre-clamp mixer values and clip bits.

## Diagnostic Output

### `PS` format

`PS` is five separate CRLF-terminated lines:

```text
PS imu=<0|1> accel_cal=<0|1> gyro_cal=<0|1> roll=<deg> pitch=<deg> yaw=<deg> who=0x<hex>
PS accel_bias=<x>,<y>,<z> accel_scale=<x>,<y>,<z>
PS gyro_bias=<x>,<y>,<z>
PS timing intervals=<u> avg_us=<u> max_ms=<u> overrun=<u> invalid=<u> log_drops=<u> uart_drops=<u> samples=<u> fifo_ovf=<u>
PS link frames=<u> max_gap_ms=<u> gaps_over_2s=<u> disarms=<u> last_disarm=<reason> imu_fault=<reason> temp=<C> imu_spi_err=<u> imu_zero=<u> imu_cfg_lost=<u>
```

Units and formatting:

- Roll, pitch, and yaw are degrees to two decimals. Accelerometer bias is m/s² to three decimals; accel scale is unitless to four; gyro bias is rad/s to four. Temperature is °C to one decimal, converted as `raw/333.87 + 21`.
- `avg_us` is the integer average of outer-loop batch intervals. `max_ms` is the largest observed interval. `overrun` counts intervals `>=8 ms`. In the active production `drone_runtime_step_batch()` path, `invalid` increments only for intervals `>=100 ms`; zero-time intervals are skipped and do not increment it. The older non-batch `drone_runtime_step()` has separate zero-time invalidation logic, but production does not use that path for normal polling. The batch path also handles the first sample after missing IMU data using the elapsed interval from the preceding poll, while a first batch before any timing baseline merely establishes that baseline.
- `log_drops` counts ring writes rejected because the 128-entry ring was full. `uart_drops` counts complete UART write attempts that eventually failed after retries. `samples` is the total processed 1 kHz FIFO sample count; `fifo_ovf` is the sensor FIFO overflow count.
- `frames` counts accepted safety control frames. `max_gap_ms` is the largest accepted-frame gap; `gaps_over_2s` counts gaps greater than 2000 ms.

The platform's `qosa_snprintf` lacks `%f`. Diagnostics therefore convert floats to fixed decimal strings. `PG`/`PV` use six decimals; absolute values over 2000 are clamped by the formatter only for output.

### Status reasons and events

The exact disarm reason strings are:

`none`, `command`, `emergency`, `challenge_timeout`, `frame_timeout`, `imu`, `battery`, `outputs`, `link`, `local`.

The exact runtime IMU fault strings are:

`none`, `no_sample`, `gap`, `estimator`, `inverted`, `controller`.

Additional runtime text:

```text
EV t_ms=<u> armed
EV t_ms=<u> descend reason=<reason>
EV t_ms=<u> disarmed reason=<reason> imu_fault=<reason>
EV t_ms=<u> imu_fail spi_err=<u> zero=<u> cfg_lost=<u> reg=0x<2hex> err=<signed>
```

Startup/local logs report SPI initialization as:

```text
[imu] detail stage=<d> api=0x<8hex> pin=<d> reg=0x<2hex> who=0x<2hex>
[imu] sample/config failed spi=<u> zero=<u> cfg=<u> reg=0x<2hex> err=<d>
```

`spi_err` is cumulative failed SPI samples/FIFO transfers, `zero` is cumulative all-zero six-axis samples, and `cfg_lost` is cumulative configuration readback mismatch count. Inversion fault is latched only if an armed body-up-Z value remains below `-0.7` for 1500 ms, and disarmed operation resets that detector. These are software observations, not proof of electrical integrity.

### `LOG` records

Actual records have these layouts:

```text
L,<t_ms>,<gx>,<gy>,<gz>,<rx>,<ry>,<rz>,<roll_cdeg>,<pitch_cdeg>,<cmd_roll>,<cmd_pitch>,<cmd_throttle>,<m_rl>,<m_rr>,<m_fr>,<m_fl>,<dt_ms>,<flags>
G,<t_ms>,<gx>,<gy>,<gz>
P,<t_ms>,<active>,<pid_overflow>,<roll_P>,<roll_I>,<roll_D>,<pitch_P>,<pitch_I>,<pitch_D>,<yaw_P>,<yaw_I>,<yaw_D>
M,<t_ms>,<mixer_valid>,<motor_overflow>,<raw_rl>,<raw_rr>,<raw_fr>,<raw_fl>,<clip_low>,<clip_high>
```

- `L` gyro and filtered rates are mrad/s. Roll/pitch are centidegrees. Commands and motors are normalized permille. The code emits **roll and pitch but no yaw** in `L`.
- `G` gyro is mrad/s and is a single line per 5 ms outer cycle, representing only the last sample in that batch.
- `P` and `M` integer values are multiplied by 1000 and truncated, so they are permille. Values outside `[-1,000,000,1,000,000]` are saturated to ±1,000,000,000 and set the corresponding overflow field.
- The source uses multiplication by 1000 followed by a C cast to `short`/`int`, so conversion is truncation toward zero, not rounding. Gyro, rate, command, and motor values are clamped to the signed-short range. Quaternion values stored in the ring are scaled by 10000, but `L` prints the derived roll/pitch.
- `dt_ms` is clamped to 255. Flags: bit 0 armed, bit 1 `imu_ready`, bit 2 `LOG 2/G`, bit 3 `LOG 3/P/M`.
- The ring has 128 slots, with one slot deliberately unavailable to distinguish full from empty. Drops are counted; records are not replaced.
- The diagnostic task removes at most 16 log records per 5 ms cycle. UART transmission retries a zero-length write 20 times with 1 ms sleeps and then counts a drop. At 115200 baud, high-rate records can outpace the link. Local CAR logs and optional UART receive `L/G/P/M`; these records are not wrapped as page `console` messages.

## Timing and Throughput

The fixed-order flight loop is:

1. consume debug requests;
2. consume battery queue;
3. consume at most 16 cloud events;
4. read/process IMU;
5. stop/tick `MALL`;
6. write PWM if not in `MALL`;
7. report status every 200 ms and queue logs.

It targets an absolute 5 ms schedule and yields at least 1 ms. A late cycle realigns rather than bursting.

- The MPU FIFO is configured for 1 kHz sample processing. Each inner sample uses `DRONE_IMU_SAMPLE_DT_S=0.001 s`, independent of the 5 ms wall-clock poll.
- The FIFO read asks for up to 16 samples, so a nominal 5 ms poll obtains about 5 samples. The batch loop processes every returned sample in sensor order.
- Motor outputs are updated once per outer loop, after the batch: four calls in RL, RR, FR, FL order. The final sample's computed output is what is written; processing five samples does not yield five physical PWM updates.
- Timing counters describe elapsed outer-loop batches, not inter-sample timing, PWM-edge timing, or MQTT end-to-end latency. A gap of at least 100 ms clears `imu_ready` with `gap`; a no-sample path reports `no_sample`.
- Sample/config failure closes SPI and leaves PWM enabled at zero through the normal zero-motor path after `lose_sync`. PWM must remain accessible for recovery. This still does not prove shutdown on arbitrary task stalls.
- The IMU configuration is read back every 20 polling cycles (nominally 100 ms).
- The diagnostic task and UART task are a separate 5 ms task, processing at most 4 UART commands and 8 queued text/status messages before up to 16 ring records per pass.
- A cloud status sample is accepted as fresh for 1500 ms; a link task publishes challenge/status at 2000 ms intervals. Page status is polled every 200 ms and considers the drone online for 5 seconds after telemetry.

These counters cannot demonstrate actual PWM channel synchronization, output-edge latency, motor speed/thrust, cloud route latency, or stability on hardware.

## Cloud and Page Diagnostics

The firmware uses plaintext MQTT over TCP port 1883. Browser WSS protects only the browser leg, not the device-to-cloud portion or the complete route. On an untrusted network, traffic can be observed or tampered with; use a controlled network unless TLS/security is implemented and reviewed across the full path.

The drone emits an MQTT challenge initially on a fresh linked status and every 2000 ms. The page regards a challenge as fresh for 3800 ms; firmware control safety accepts the current or immediately previous challenge for at most 4500 ms from its issue time. `challenge` and `sequence` must be integers from 1 to 2147483647. Control also requires exactly:

```json
{"challenge":1,"sequence":1,"roll":0,"pitch":0,"yaw":0,"throttle":0,"action":0}
```

with roll/pitch/yaw in `[-1,1]`, throttle in `[0,1]`, and action in `0..3`. No duplicate JSON names or unknown fields are accepted; payload length must be below 1024 bytes and NUL-terminated by the transport.

Safety actions are `0=NONE`, `1=ARM`, `2=DISARM`, `3=EMERGENCY_STOP`. A valid disarm/emergency bypasses the challenge sequence checks and is acted on immediately, although page `makeStopFrame` uses challenge 1 if none is known. Normal arming requires a prior accepted `NONE` frame below 5% throttle and current IMU, battery-health, and PWM readiness.

Page rate behavior:

- The page timer runs every 200 ms.
- Normal stick updates are sent no more often than every 600 ms, with a 1500 ms heartbeat.
- While disarmed and within 120 seconds of a debug command, changed controls use a 1500 ms minimum.
- Debug sends require the last status to be younger than 5 seconds and are UI-rate-limited to 2 seconds.
- Firmware debug acceptance itself rejects an already-armed session, a debug queue age greater than 1500 ms, stale challenge, non-increasing sequence, or a command less than 1500 ms after the previous accepted debug command. Its rejection text says “wait 2 seconds” even though the firmware floor is 1500 ms.
- A web control/stop publish returning normally means only that MQTT.js attempted QoS 0 publication; it is not an acknowledgment from the drone.

The firmware MQTT publish path is QoS 0. Its cloud queue depth is 32; memory/queue failure or a down link drops a publish rather than retrying that item. The link console queue is 32 entries of 512 bytes. Console output is enabled by a web debug event, only generated for message generations matching the active session, and expires 120 seconds after the most recent web debug event. It is sent only while cloud-connected and disarmed, no faster than 1500 ms and at least 400 ms after a challenge/status publish when that publish is recent.

The page's normal challenge message contains:

```json
{"event":"challenge","challenge":..., "battery_mv":-1, "battery_required":false,
 "bench_mode":true,"mode":"STAB","armed":false,"imu_ready":...,"outputs_ready":...}
```

Actual values replace the ellipses. Console echoes are `{"event":"console","text":"...","dropped":N}`. `PS`, `PG`, `PV`, calibration/motor responses, and `EV` text may appear as echoed console messages; `L/G/P/M` records are local/optional-UART diagnostics and do not go through this echo queue. The page retains only the last 16,000 console characters and warns when its received `dropped` counter advances.

If cloud status stops arriving or the linked session is lost, the safety code starts a 10-second throttle descend only when the system is armed with positive throttle; roll/pitch/yaw are zeroed. A challenge timeout is 4500 ms and an accepted-frame timeout is 4000 ms. For a stopped or already unarmed system, timeout/link paths disarm immediately. Software descend is not an independent hardware failsafe.

## Safe Troubleshooting Workflow

1. Remove all propellers, restrain the frame, verify 3.3 V GPIO, and place an independent physical motor-power disconnect within reach. Never put motor voltage directly on GPIO or ADC.
2. Start with motor power disconnected if diagnostics do not require it. Confirm cloud/routing, IMU identity, `imu=1`, `accel_cal=1`, `gyro_cal=1`, and plausible attitude.
3. Inspect `PS` before arming or testing. Stop if `who` is unsupported, `imu_spi_err`, `imu_zero`, or `imu_cfg_lost` is increasing, `fifo_ovf` rises, timing gaps are at least 100 ms, or the attitude/axis mapping is wrong.
4. Use `CA` only with the bench restrained and unmoving. Follow the six-face prompts; accept a stored accel record only after checking the current assembly and axis signs.
5. Use `PG` and save the exact baseline. Change one RAM-only `PV` value while disarmed, then `PG` or `PV` echo to confirm it.
6. Use `MFL`, `MFR`, `MRL`, `MRR` one at a time, with the power disconnect ready. Verify mapping, direction, supply behavior, and that output ends. Do not use `MALL` unless the all-output 2-second condition is specifically intended.
7. If a test sticks, disconnect motor power physically; do not diagnose by repeatedly sending commands. Record the last `EV`, `PS`, PWM failure text, cloud state, and local/serial logs.
8. For timing issues, compare `PS timing`, `samples`, and `fifo_ovf` with `LOG 1/2/3`. Treat page echo as transport evidence only, not a latency or execution acknowledgment.
9. Deliberately test disarm, emergency, challenge/frame loss, cloud disconnect, and IMU failure only on the restrained, propeller-removed bench. Confirm physical outputs with appropriate instruments; software state and console output alone are insufficient.
10. Reboot after tuning when a documented baseline is required: `PV` and `LOG` selections are not persisted. Stop immediately on unexpected movement, heating, supply collapse, wrong direction, stale safety state, or disagreement between commanded and measured output. Do not proceed to flight.
