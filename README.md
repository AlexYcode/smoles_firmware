# Firmware For SMOLES

Initial Prototype Firmware 

## Features

- Bluetooth
- Power Management
- JSON DB
- Real Time Pressure Sensing/Normalization
- MUX


## Hardware pinning

    ESP32 Pins      <->     peripherals

Sensor MUX

    pin04                   MUX in/out
    pin05                   MUX S0
    pin18                   MUX S1
    pin19                   MUX S2
    pin23                   MUX S3
    // pin02                MUX enable      // not wired on board 01 

    pin33                   switch [GND/3v3, via pull-up/down]
                            (for labeling or other functions)

on board1 direct wired, without resistor (take care!)

    pin32                   RGB-blue
    pin17                   RGB-green
    pin16                   RGB-red

on-board & off-board via pin header

    pin25                   buzzer1-THT-top
    pin26                   buzzer2-SMD-bottom

for IMU, RTC, (1x free slot)

    pin21                   I2C-SDA
    pin22                   I2C-SCL
    pin15                   I2C-enable/reset    // mb. not required

for microSD card

    pin12                   SPI-MISO
    pin13                   SPI-MOSI
    pin14                   SPI-CLK
    pin27                   SPI-CS/SS

    rest                    unsused

## Uploading firmware to the ESP32

The PlatformIO environment is `esp32dev`. The configured serial monitor port
is `COM18`, but the COM number can change when the USB cable or USB port
changes.

### Normal upload

1. Connect the ESP32 to the computer with a USB data cable.
2. Close Serial Monitor and any other program using the ESP32 serial port.
3. In VS Code, select the `esp32dev` PlatformIO environment.
4. Start **PlatformIO: Upload**, or run this command from the project folder:

    ```text
    pio run --target upload --upload-port COM18
    ```

Replace `COM18` with the port shown by Windows Device Manager or PlatformIO.

### Fix: `Wrong boot mode detected`

An error such as:

```text
Failed to connect to ESP32: Wrong boot mode detected (0x13)!
The chip needs to be in download mode.
```

means that the ESP32 started normally instead of entering its serial download
mode. Put it into download mode manually while PlatformIO is connecting:

1. Start the PlatformIO upload command.
2. When the terminal displays `Connecting...`, press and hold the **BOOT**
    button. On most ESP32 boards, BOOT is connected to GPIO0.
3. While holding **BOOT**, press and release the **EN**, **RST**, or **RESET**
    button.
4. Keep holding **BOOT** for another second, then release it.
5. The upload should continue. If it does not, repeat the sequence beginning
    just before `Connecting...` appears.

Some boards require the buttons to be used in this order instead:

1. Hold **BOOT**.
2. Press and release **EN/RESET**.
3. Release **BOOT**.
4. Start the upload again.

### Boards without BOOT and RESET buttons

Use a temporary jumper to connect GPIO0 to GND, then reset the board:

1. Connect GPIO0 to GND.
2. Press and release EN/RESET, or briefly remove and restore power.
3. Start the upload.
4. Remove the GPIO0-to-GND connection after the upload finishes.

Do not connect GPIO0 permanently to GND. The ESP32 will remain in download
mode and will not run the uploaded firmware.

### Check the wiring and connected peripherals

Disconnect external sensors, the MUX, SD card, and other peripherals while
troubleshooting. ESP32 boot-strapping pins must have the correct levels during
reset:

- GPIO0 must be LOW to enter download mode.
- GPIO2 must not be forced to an invalid level during reset.
- GPIO12 (MTDI) can change the flash voltage selection on some ESP32 boards.
- GPIO15 is also a boot-strapping pin on classic ESP32 boards.

This project uses GPIO12 for SD-card MISO, GPIO15 for the I2C enable/reset
signal, and GPIO2 may be used by the DHT/MUX wiring. Disconnect anything that
could pull these pins HIGH or LOW during upload, then reconnect it after the
firmware is running.

### If upload still fails

1. Try a different USB data cable and USB port.
2. Confirm that `COM18` is the ESP32 port, not another serial device.
3. Unplug and reconnect the board, then repeat the BOOT/EN sequence.
4. Lower the upload speed in `platformio.ini` if the connection is unstable:

    ```ini
    upload_port = COM18
    upload_speed = 115200
    ```

    Use the actual COM port assigned by Windows.
5. Check that the USB-serial driver for the board (often CP210x or CH340) is
    installed and that the board has a stable power supply.
6. If using an external USB-to-serial adapter, connect TX to RX, RX to TX,
    and GND to GND. Use a 3.3 V logic-level adapter, hold GPIO0 LOW, and reset
    the ESP32 before uploading.

After a successful upload, remove any GPIO0 jumper and press EN/RESET once so
the ESP32 boots the new firmware.

## MPU-6050 and DS3231 wiring

The MPU-6050 and DS3231 both use the same I2C bus:

| Signal | ESP32 | MPU-6050 | DS3231 |
| --- | ---: | --- | --- |
| SDA | GPIO21 | SDA | SDA |
| SCL | GPIO22 | SCL | SCL |
| 3.3 V | 3V3 | VCC | VCC |
| Ground | GND | GND | GND |

Both modules may share SDA and SCL. Their I2C addresses must be different:

- MPU-6050: `0x69` in this firmware. Connect its AD0 pin to 3.3 V.
- DS3231: `0x68`.

The firmware initializes both devices and provides `readMpu6050()` and
`readDs3231()` in `src/DeviceHardware.h`.

## Status LEDs and buzzers

The requested status mapping is:

- Green: device active.
- Blue: fast blinking while waiting for a BLE connection; slower blinking
    when connected.
- Red: data recording.
- Connected but not recording: green and blue alternate.
- Connected and recording: blue and red alternate.

The buzzers on GPIO25 and GPIO26 are driven with square-wave AC signals. A
connect event plays approximately 50 Hz and 1000 Hz together; a disconnect
event reverses the two frequencies.

Important: on a classic ESP32, GPIO34 and GPIO35 are input-only. They cannot
drive the requested red and green LEDs, even though the firmware pin map lists
them as LED pins. GPIO32 (blue) and both buzzer pins are output-capable. To
make all three LED indicators work, move the red and green LED wires to
output-capable GPIOs and update the constants in `src/DeviceHardware.cpp`.
