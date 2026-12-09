# Weather beacon for the B.B. Link (experimental)

This fork adds a weather feature to the B.B. Link. The adapter reads a WeatherFlow WEATHERmeter (model WFANO-02) over Bluetooth LE and, every 10 minutes, sends an APRS weather packet through the radio's built-in TNC. The aprs.fi iPhone app keeps working as usual for position beacons.

Status: experimental. Tested only with one TH-D74, one TinyPICO, one WFANO-02 meter and the aprs.fi iPhone app. The TH-D75 and other meter models are untested. Branch: `wx-aprs-beacon`.

## What it does

- Scans for a BLE device named `WFANO...`, connects, and reads its live data about four times per second. The meter client runs in its own task, so the normal B.B. Link bridge is not blocked.
- Builds an APRS position-with-weather packet and injects it into the radio's KISS TNC. The radio transmits it on the radio's APRS frequency (144.390 in North America). The packet never goes to the phone.
- Callsign: read from the radio (`CS` command) each time the phone connects. If the radio has no callsign (NOCALL), nothing is sent.
- Position and altitude: learned from the phone app's own position beacons as they pass through the adapter, so nothing is typed in. The phone app must beacon at least once. The altitude is smoothed, and for 2 minutes after each phone connect the phone's altitude is ignored, because the app's first beacon after a start can carry a bad altitude.
- The station is saved in flash and loaded at boot.
- Packet source is `CALL-13`, destination `APZBBL`, path `WIDE1-1,WIDE2-1`. This keeps it separate from the phone's own station.

## What it reports

Wind direction and sustained wind (both a 2-minute mean ending at report time, following the NWS CWOP guide; direction is speed-weighted, and falls back to the last direction seen if the wind has been calm), gust (peak since the last report), temperature in degrees F, humidity, and pressure converted to sea level using the altitude learned from the phone (raw station pressure is sent if no altitude is known).

Timing: first report about 60 seconds after the first meter data, then every 10 minutes. A report waits until the meter data is fresh, the callsign and position are known, and the phone has been quiet for 45 seconds, so it never lands on top of the phone app's own beacon. Reports are sent only while the phone is connected over BLE. With no phone connected, nothing is sent and the radio beacons on its own as before.

## Settings you will probably need to change

All are one-line constants. Edit them and reflash.

- `WX_DECLINATION_DEG` in `src/bb-link/WxAprs.h`: magnetic declination in degrees, east positive. It is set to -13 for New York. Set it for your location, or 0 to send the meter's magnetic heading.
- `WX_APRS_SSID` in `WxAprs.h`: SSID for the weather station (13 by default). Set it to the phone app's SSID to report as the same station.
- `WX_SEND_INTERVAL_MS` in `WxAprs.h`: report interval (10 minutes by default).
- `WX_COMPASS_CENTER_MAG1` and `WX_COMPASS_CENTER_MAG3` in `src/bb-link/WxPacket.h`: compass centre for the upright grip, measured on one meter. Your meter may need different values. They are the centre of the circle traced by the two horizontal magnetometer words when the meter is turned through a full circle in the upright grip.
- `WX_METER_ENABLED` in `WxMeter.h`: set to 0 for stock B.B. Link behaviour.

## Setup

1. Build and flash as for the stock B.B. Link. Use the ESP32 Arduino core 2.0.15 and the TinyPICO board. Do not update the core.
2. Pair the radio with the adapter as usual (radio Bluetooth pairing mode, then the B.B. Link Configurator app).
3. Set the radio's KISS interface to Bluetooth.
4. Close the WeatherFlow app and do not pair the meter in iOS settings. The meter accepts one connection at a time.
5. Switch the meter on (center button). Keep it within a few feet of the adapter.
6. Connect the phone app (for example aprs.fi) and make it beacon once, so the position and altitude are learned.
7. Open the serial monitor at 115200. You should see `WX: radio callsign`, then `WX: station call=... pos=...`, then about a minute later `WX: sent ...` and the radio transmitting.

Serial output: a `WX:` line every 5 seconds with meter, radio and phone state and the raw readings, and a `WXB:` line with the call, position, altitude, send count and seconds to the next report. `WX:` log lines are printed when a report is sent or skipped.

LED: two short flashes on top of the normal adapter pattern, so you can see the weather side without a laptop. A cyan tick every 4 seconds means the meter is connected (no ticks while it is disconnected or scanning). Two quick white flashes mean a weather report was just sent to the radio. The normal radio and phone colors resume after each flash, and no flashes are shown during shutdown or an OTA update. The interval and colors are `WX_METER_TICK_INTERVAL`, `WX_COLOR_METER` and `WX_COLOR_BEACON` in `src/bb-link/bb-link.ino`.

## Meter notes

- Wind speed is derived with `mph = word0 / 430`, and 0 below 300. This factor came from GPS-referenced car runs on one meter and is accurate to about plus or minus 15 to 20 percent in the 5 to 30 mph range. Light winds read a little low, and above about 35 mph it reads high. A public template for another WeatherFlow model uses a different scale, so other units may differ.
- Wind direction is the meter's own compass heading. It is only the wind direction if the meter turns into the wind, for example on a freely turning vane, and it must be held or mounted upright. Near steel the compass can be unreliable.
- Temperature reads high for the first minutes after the meter has been handled or is in sun. In one test it read 5 F warm in the first report, then settled to within 1 F of nearby airports. Let the meter sit outdoors for about 10 to 15 minutes before relying on the first reports.
- The meter's live data is a 16-byte notification on characteristic `961F0005` in service `961F0001-D2D6-43E3-A417-3BB8217E0E01`: eight little-endian 16-bit words (wind counter, three magnetometer axes, temperature in tenths of a degree C, humidity in percent, pressure in tenths of hPa, and one unused word). See `WxPacket.h`.

## Known limits

- It only sends while a phone is connected. Sending with no phone would mean switching the radio in and out of KISS mode, which is not done yet.
- Temperature, humidity and pressure have not been checked against a calibrated reference.
- On power-up the meter and phone links could drop for up to a minute while the radio link came up, and the phone app could sit on "searching" until the adapter was reset. The meter scan now waits until the radio and the phone are both connected (it scans anyway after 2 minutes), so the start order is radio, phone, meter. If the phone app still sits on "searching", reset the adapter. The radio setup (read the TNC mode and callsign, switch to KISS) now also runs when the radio connects after the phone, waits 3 seconds after the radio connects before the first command, and retries the mode read up to 3 times, so the order the radio and phone connect in should not matter. The phone app's first beacon after connecting can still be lost during this time.
- The aprs.fi weather page only shows a packet if an iGate hears your transmission. A handheld indoors may not be heard.
- The sketch uses about 94 percent of program space on the TinyPICO.

## Credit and license

This is a fork of the B.B. Link by islandmagic (https://github.com/islandmagic/bb-link) and is released under the same GPL v3 license.
