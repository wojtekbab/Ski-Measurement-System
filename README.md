# Ski Measurement System

A two-gate ski measurement setup: break the START beam to begin a run and the FINISH beam to stop it. Both displays show the completed time, and saved results are available from a local page on your phone.

## How to use it

- **Simple start and finish:** The START gate begins the run; the FINISH gate ends it.
- **Clear status on both gates:** The displays show when the system is ready, running, or waiting for a clear beam or radio link.
- **Saved results and live status:** START stores up to 100 completed runs. The local results page mirrors the START display status, link and beam indicators, latest time, and current or next run number. It also lets you sort saved runs fastest-first or newest-first.
- **Battery status:** The battery voltage indicators help you check the gates before a session.

1. Place the gates at the start and finish, align the beam sensors, and switch on both units.
2. Make sure both beam paths are clear. Wait until both displays indicate that the gates are ready.
3. Break the START beam to begin. During a run, the status line shows `RUNNING`; the completed time appears after the skier reaches the FINISH gate.
4. Before the next run, clear both beams and wait for the ready status again.

The START gate provides the `SkiTimer` Wi-Fi network for browsing results. Connect your phone to the network and open [http://192.168.4.1](http://192.168.4.1).

- Password: `SkiTimer123`
- **Clear history** removes saved results but does not stop a run in progress.

## If something goes wrong

- **CLEAR BEAM:** Check that nothing blocks the sensor path and that the sensors are aligned. Both gates need a clear beam for 1 second before they are ready.
- **NO LINK / LINK LOST:** Check that both gates are switched on and within radio range. Both gates send periodic status packets including whether their beam is clear. If START receives no packet for 8 seconds during a run, it cancels that run; cancelled runs are not saved. If START receives no `StartAck` within 4 seconds, it cancels that start attempt. After the link returns, wait until both beams are clear and start again.
- **Storage error on the results page:** New results may not be saved permanently and could be lost if START restarts.
- **Cannot open the results page:** Connect to the `SkiTimer` Wi-Fi network and use `http://192.168.4.1`.
- **Low battery:** Check the voltage indicator and recharge the 18650 battery using its charging module.

## Technical details

- **Hardware:** Two TTGO LoRa32 v2.1 boards with LoRa and OLED displays, two beam sensors, 18650 batteries, charging modules, DC-DC converters, power switches, and battery voltage indicators.
- **Radio:** START is the master and sends the run sequence to FINISH. FINISH acknowledges the start and retries the result until START acknowledges it. Heartbeats report beam-clear status; retries use a randomized delay to reduce repeated transmit collisions. Check local radio-frequency and duty-cycle rules before use.
- **Sensor connection:** Each sensor connects to GPIO4. Use a receiver output of 3.3 V or less; a broken beam should pull the input LOW.
- **Measurement:** START measures from its beam break until it receives the FINISH result. FINISH measures from receiving the START packet until its beam break. START averages these intervals to reduce the effect of radio delay, so the displayed time is an estimate rather than a synchronized-clock measurement.
- **Build:** Open the project in VS Code with PlatformIO, or run these commands from the repository folder:

  ```powershell
  pio run -e start
  pio run -e finish
  ```

### Project gallery

<table>
  <tr>
    <td align="center"><img src="assets/4gates.jpg" alt="Four-gate ski timing setup" width="300"></td>
    <td align="center"><img src="assets/2gates.jpg" alt="Two gate enclosures" width="300"></td>
    <td align="center"><img src="assets/webpage.jpg" alt="Ski Timer results page" width="300"></td>
  </tr>
</table>

## License

This project is released under the [MIT License](LICENSE).
