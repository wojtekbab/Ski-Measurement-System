# Ski timing system

The project builds two firmware variants for TTGO LoRa32 v2.1 boards:

- [src/start.cpp](src/start.cpp) runs on the start gate and shows the averaged result on its OLED.
- [src/finish.cpp](src/finish.cpp) runs on the finish gate and measures from receipt of the start packet to the finish beam break.
- [src/results_manager.cpp](src/results_manager.cpp) keeps up to 100 completed results in START's non-volatile storage.
- [src/web_server.cpp](src/web_server.cpp) hosts the local results page and JSON API on START's Wi-Fi access point.
- [src/timing_common.cpp](src/timing_common.cpp) and [include/timing_common.h](include/timing_common.h) contain shared sensor, OLED, and LoRa code.

## Wiring and radio

- Connect each photogate receiver output to GPIO4 and GND. The input uses `INPUT_PULLUP`; a beam break must pull the pin LOW.
- After startup, the START gate waits until the beam is detected continuously for 2 seconds before it accepts a beam break.
- Keep the signal at 3.3 V or lower. ESP32 GPIO pins are not 5 V tolerant.
- The following GPIOs are reserved for the LoRa radio; do not connect other devices to them:
  - SPI: SCK GPIO5, MISO GPIO19, MOSI GPIO27, CS/SS GPIO18
  - Control: reset GPIO14, DIO0 GPIO26
- Both boards use LoRa at 868 MHz. Keep the two radios within the frequency and duty-cycle rules that apply in your country.
- The onboard OLED uses I2C address `0x3C`, SDA GPIO21, and SCL GPIO22; these pins are also reserved for the display.

## Build and upload

### VS Code

Open this project folder (`ski measurement system 2`) in VS Code. Use the PlatformIO toolbar or the Command Palette (`Ctrl+Shift+P`) and choose **PlatformIO: Build** or **PlatformIO: Upload**. Select the `start` or `finish` environment in the PlatformIO project tasks before building or uploading.

### Terminal

The `pio` commands below require PlatformIO Core CLI to be installed and available on `PATH`. Run them from this project's root folder, not from a different PlatformIO project:

```powershell
Set-Location 'D:\Projekty\Ski Measurement System\ski measurement system 2'
pio run -e start
pio run -e finish
pio run -e start -t upload
pio run -e finish -t upload
```

Select the correct upload port in PlatformIO if it is not detected automatically.

## Timing method

The start board measures from its beam break until it receives the finish result. The finish board measures from receipt of the start packet until its beam break. The start board displays the average of those two measurements. Equal forward and return radio delays cancel in the average; unequal or changing delays leave a residual error, so the result is an estimate rather than a synchronized-clock measurement.

Packets are retried until acknowledged and carry a sequence number so repeated transmissions do not restart or complete the same run more than once.

The START firmware moves through these states: `WaitingForClearBeam` (beam clear continuously for 2 seconds), `Ready` (waiting for a skier), `SendingStart` (retrying until FINISH acknowledges), and `WaitingForFinish` (waiting for the result). After displaying a result, START returns to `Ready` and can time the next run without a restart. FINISH returns to waiting for the next start packet after acknowledging each result.

START records the active measurement separately from completed results. Both OLEDs use the same dashboard layout: gate name, latest time, active-run count, and gate status. The `L` and `B` indicators show LoRa link and beam status; a blinking outline marks a problem. Both gates display the same averaged result; the individual START and FINISH intervals remain available in the phone history and serial logs. Times under one minute are shown in seconds with the `s` marker at the lower right; longer times use `m:ss.cc`. After a restart, START's OLED shows `--.--` with the `s` marker until a new result is completed, while the history remains available on the phone. Up to 100 results are saved in ESP32 non-volatile storage; when full, the oldest result is discarded.

If either gate loses its peer heartbeat for 5 seconds, both gates cancel any active run and restart the initial sequence: wait for a clear beam continuously for 2 seconds, then wait for the LoRa peer. Canceled runs are not added to START's result history.

## Local results page

The START board creates a Wi-Fi access point:

- Network: `SkiTimer`
- Password: `SkiTimer123`
- Page: `http://192.168.4.1`

Connect a phone to this network and open the page in a browser. The page refreshes every 2 seconds, shows completed results and the active run, and has buttons to sort fastest-first or newest-first. **Clear history** immediately deletes all saved results and resets their displayed indices; an active run, if any, is not interrupted. The page and reset endpoint are available only to devices connected to this access point.
