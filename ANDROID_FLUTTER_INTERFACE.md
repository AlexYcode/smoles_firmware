# SMOLEs Android/Flutter interface

Status labels in this document are important:

- **Implemented** means present in the firmware in this repository.
- **Future** means an application or hardware decision remains.

## BLE transport

**Implemented**

| Item | Value |
| --- | --- |
| Device name | `SMOLEsDevice-0001` |
| Service | `ab0828b1-198e-4351-b779-901fa0e0371e` |
| RX characteristic, Flutter writes | `4ac8a682-9736-4e5d-932b-e9b31405049c` |
| TX characteristic, firmware notifies | `0972EF8C-7613-4075-AD52-756F33D4DA91` |
| BLE device addresses | MPU6050 `0x69`, DS3231 `0x68` |
| I2C pins | SDA GPIO21, SCL GPIO22 |

The firmware requests a 517-byte BLE MTU, but the negotiated MTU is controlled by the platform. Flutter must accept notifications of any valid negotiated size. The binary chunk value is intentionally at most 20 bytes (12-byte header plus 8-byte payload), which fits the minimum 23-byte ATT MTU notification value.

The firmware restarts advertising after disconnect. Connection and disconnection tones are implemented. The old pressure-only CSV/JSON notification behavior is no longer used by the sampling loop.

## Hardware map

| Function | GPIO or address | Implemented behavior |
| --- | --- | --- |
| Pressure mux S0/S1/S2/S3 | GPIO5, 18, 19, 23 | Existing mux selection |
| Pressure ADC | GPIO4 | Existing 16-channel scan |
| LED blue | GPIO32 | Status and override output |
| LED green | GPIO17 | Status and override output |
| LED red | GPIO16 | Status and override output |
| Buzzer low | GPIO25 | Square-wave tone output |
| Buzzer high | GPIO26 | Square-wave tone output |
| I2C SDA/SCL | GPIO21/GPIO22 | 400 kHz Wire bus |
| MPU6050 | `0x69` | Raw accelerometer, temperature, gyroscope registers |
| DS3231 | `0x68` | UTC calendar read/write |

Older project notes mention GPIO34/GPIO35 for LED outputs. Those pins are input-only on a classic ESP32 and are not the current LED mapping. GPIO17, GPIO16, and GPIO32 are the implemented output mapping.

LED status behavior is implemented as follows:

- Disconnected: green on and blue fast blink for pairing; red off.
- Connected and not recording: green/blue alternate.
- Connected and recording: blue/red alternate.
- A LED override remains in control until another override or `set_led` off clears it.

## Binary DATA frame

**Implemented.** All multi-byte fields are little-endian. The frame is packed and is exactly 74 bytes.

| Offset | Size | Field | Meaning |
| ---: | ---: | --- | --- |
| 0 | 2 | magic | `0x534D`, bytes `4D 53` (`SM`) |
| 2 | 1 | version | `1` |
| 3 | 1 | type | `1` for DATA |
| 4 | 1 | flags | Bit 0 IMU unavailable, bit 1 RTC unavailable |
| 5 | 1 | reserved | Zero; do not assign a meaning |
| 6 | 4 | sequence | Firmware frame sequence, starts at zero for each recording |
| 10 | 8 | monotonic_us | ESP32 `micros()` value, unsigned |
| 18 | 8 | rtc_unix_ms | DS3231 UTC Unix milliseconds, zero when unavailable |
| 26 | 32 | pressure[16] | Sixteen signed int16 raw ADC counts |
| 58 | 2 | accel_x | Raw MPU6050 register value |
| 60 | 2 | accel_y | Raw MPU6050 register value |
| 62 | 2 | accel_z | Raw MPU6050 register value |
| 64 | 2 | gyro_x | Raw MPU6050 register value |
| 66 | 2 | gyro_y | Raw MPU6050 register value |
| 68 | 2 | gyro_z | Raw MPU6050 register value |
| 70 | 2 | imu_temp | Raw MPU6050 temperature register value |
| 72 | 2 | crc16 | CRC-16-CCITT over offsets 0 through 71 |

CRC parameters are polynomial `0x1021`, initial value `0xFFFF`, no reflected input/output, and no final XOR. The CRC field itself is excluded. IMU unavailable fields use sentinel `0x7FFF` and set flag bit 0. RTC unavailable uses `rtc_unix_ms = 0` and sets flag bit 1.

The firmware reads pressure first, then MPU6050 and DS3231. Sampling is paced by the existing approximately 22 Hz main-loop delay. `monotonic_us` is the sample clock; RTC is only a wall-clock reference and can be resynchronized.

## Chunk protocol

**Implemented.** Each DATA frame is split into notifications. Every notification value has this header followed by up to 8 bytes of frame data, for a maximum value length of 20 bytes.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 2 | chunk magic `0x4348`, bytes `48 43` (`CH`) |
| 2 | 1 | version `1` |
| 3 | 1 | type `2` |
| 4 | 4 | frame sequence, same as DATA sequence |
| 8 | 2 | zero-based chunk index |
| 10 | 2 | total chunk count |
| 12 | 0..8 | DATA frame bytes |

A 74-byte frame currently produces 10 chunks. Flutter must reassemble chunks by frame sequence, not by notification arrival across different sequences. For each sequence, reject inconsistent chunk counts, duplicate indexes with different payloads, invalid magic/version/type, missing chunks, and CRC failures. A later frame may cause an incomplete older frame to be discarded according to the app's storage policy.

## JSON command plane

**Implemented.** RX is newline-delimited UTF-8 JSON. Send one object per line to the RX characteristic. Responses are newline-delimited JSON notifications on TX. Commands are idempotent: repeating a command with the same effective state is safe. The `id` is echoed when present and should be unique per app request.

### Recording and status

```json
{"id":"r1","cmd":"start_recording"}
{"id":"r2","cmd":"stop_recording"}
{"id":"s1","cmd":"get_status"}
```

```json
{"id":"r1","ok":true}
{"id":"s1","ok":true,"status":{"recording":false,"connected":true,"imu_available":true,"rtc_available":true}}
```

Starting recording resets the binary sequence to zero and enables DATA frames. Stopping recording disables DATA frames. DATA is sent only while recording and a BLE client is connected.

### LED override

```json
{"id":"l1","cmd":"set_led","color":"blue","mode":"blink","period_ms":250}
{"id":"l2","cmd":"set_led","color":"all","mode":"off"}
```

`color` is `green`, `blue`, `red`, or `all`. `mode` is `off`, `on`, or `blink`. `period_ms` is optional and must be 50 through 10000; the firmware uses 500 ms when omitted. `off` clears the override and returns to status behavior.

### Buzzer

```json
{"id":"b1","cmd":"buzzer","low_hz":440,"high_hz":880,"duration_ms":150}
```

Frequencies are 0 through 10000 Hz, at least one must be nonzero, and duration is 1 through 5000 ms. The firmware uses square-wave output and schedules the stop without delaying DATA sampling.

### Time

```json
{"id":"t1","cmd":"get_time"}
{"id":"t2","cmd":"set_time","unix_ms":1762060800000}
{"id":"t3","cmd":"sync_time","phone_unix_ms":1762060800000}
```

`set_time` and `sync_time` write the DS3231 in UTC. Accepted values are from 2000 through 2100. `get_time` returns the DS3231 Unix milliseconds.

### Errors

```json
{"id":"l3","cmd":"set_led","color":"purple","mode":"on"}
```

```json
{"id":"l3","ok":false,"error":{"code":"invalid_led_color","message":"color must be green, blue, red, or all"}}
```

Malformed JSON, missing `id` or `cmd`, unknown commands, invalid ranges, and unavailable RTC writes produce `ok:false` errors. Commands are handled in the BLE callback; data notifications contain no blocking delay.

## Timestamp synchronization

The phone should first use `get_time`, record the local send and receive monotonic timestamps, and estimate round-trip delay. Send `sync_time` with the phone's UTC Unix milliseconds at the chosen request instant, then repeat several times and retain the lowest-delay sample. Resynchronize after reconnect and periodically during long recordings. Use the firmware `monotonic_us` and frame sequence for ordering and drift analysis; do not derive sample timing from RTC fields. The firmware does not currently return a phone request timestamp or implement a clock-drift model.

## Flutter parsing, reconnect, and storage checklist

- Request Android Bluetooth permissions appropriate to the target Android SDK.
- Scan for the exact device name and service UUID, then discover the exact RX and TX UUIDs.
- Request a larger MTU, but keep the parser valid at the minimum MTU.
- Subscribe to TX notifications before sending commands.
- Keep a byte-oriented chunk parser and a separate newline JSON parser; do not decode binary notifications as UTF-8.
- Reassemble by frame sequence and validate frame header, lengths, flags, and CRC before storing.
- Persist complete frames with raw bytes, receipt time, sequence, and connection/session identifier.
- Apply bounded buffers and discard incomplete frames on timeout or reconnect.
- Retry idempotent commands with a new request ID and show connection state clearly.
- Keep recording storage in a background-safe path and expose export of raw frames plus decoded CSV/JSON.
- Show sensor availability, recording state, current time-sync quality, and CRC/drop counters.

## Firmware acceptance tests

- Verify exact name, UUIDs, discovery, notification subscription, reconnect advertising, and both connection tones.
- Connect at the minimum supported MTU and verify every chunk value is no larger than 20 bytes.
- Start recording, capture chunks, reassemble 74 bytes, verify all offsets and CRC, and confirm sequence starts at zero.
- Stop recording and confirm no DATA chunks are sent while connected.
- Disconnect and confirm no DATA chunks are sent; reconnect and verify status.
- Exercise every valid command twice and verify idempotence; exercise malformed JSON and every invalid range.
- Verify green/blue/red/all LED overrides, blink periods, clearing, and status precedence.
- Verify buzzer command output and that sampling continues during the tone.
- Set and read RTC time, including leap-day dates, and verify unavailable-device flags/sentinels.
- Verify unavailable MPU6050 data produces six sentinel motion fields plus temperature sentinel.
- Confirm pressure scanning remains 16-channel and ADC values are raw counts.

## Current limitations and unresolved hardware questions

- **Future:** pressure calibration, units, sensor ordering, and per-channel calibration constants are not defined.
- **Future:** MPU6050 full-scale range, digital low-pass setting, and exact sample-rate configuration are not defined; fields remain raw registers.
- **Future:** LED electrical polarity and whether the physical board has active-low drivers need hardware confirmation.
- **Future:** the best final negotiated MTU and notification throughput need device testing.
- **Future:** Android background execution, storage format, export format, and user-facing error policy belong to the Flutter app.
- **Implemented but verify:** MPU6050 is expected at `0x69` (AD0 high); boards wired with AD0 low will report the sentinel.
- **Implemented but verify:** DS3231 UTC interpretation assumes the module clock is set and its oscillator is healthy.
- **Future:** a richer time-sync exchange with explicit phone timestamps could improve offset/drift estimation without changing the current frame fields.
