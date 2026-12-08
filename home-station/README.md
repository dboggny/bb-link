# Home station: WEATHERmeter to a Mobilinkd TNC

`wx_home.py` reads the WeatherFlow WEATHERmeter (WFANO-02) over Bluetooth LE on a Windows PC (or a Raspberry Pi) and sends an APRS weather report to a Mobilinkd TNC (Bluetooth COM port) or to the KISS TCP port of a software TNC such as UZ7HO Soundmodem. The TNC keys the radio. It builds the same report as the B.B. Link firmware in this repository: same wind conversion, same 2 minute mean and gust (NWS CWOP guide), same sea-level pressure, same packet. Dire Wolf is not used. Nothing goes to the internet; a report reaches aprs.fi only if an iGate hears the radio.

## Setup (Windows)

1. Install Python 3.11 or newer from python.org (tick "Add python.exe to PATH").
2. In this folder: `pip install -r requirements.txt`
3. Choose how the report leaves the PC:
   - Mobilinkd: pair it in Windows Settings > Bluetooth. Windows then creates a COM port for it. Find it in Device Manager under Ports (COM & LPT). If it creates two, use the one marked outgoing, and try the other if the first will not open. A Mobilinkd connected by USB shows up as a COM port as well. Set `output = "serial"` and `tnc_port`.
   - Sound card and Soundmodem: start Soundmodem and, in Settings > Devices, enable the KISS server port (8100 is the usual number). Set `output = "tcp"` and `kiss_port` to that number. Soundmodem does the modem and the push to talk. A program that is already using that KISS port (YAAC, for example) has to be moved to another port, or closed, while this runs; I have not confirmed whether Soundmodem accepts two clients on one port.
4. Copy `config.example.toml` to `config.toml` and fill in your callsign, position, altitude, declination and the output settings.
5. Switch the meter on, close the WeatherFlow phone app, and keep the PC within a room or two of the meter.
6. Try it without the radio: `python wx_home.py --dry-run`. It prints each report instead of sending it.
7. Send one real report: `python wx_home.py --once`
8. Run it: `python wx_home.py`. It reports every `interval_seconds` (600 by default) and keeps trying if the meter drops.

## Notes

- The COM port or the TCP connection is opened only while a report is being sent, then closed, so it is free for other programs between reports.
- Set the Mobilinkd's TX delay and output level in its own app for your radio, as for any packet use.
- The position and altitude come from `config.toml`, so use your real elevation. That removes the phone-GPS altitude error the B.B. Link version has.
- The meter's compass centre constants in `wx_home.py` were measured on one meter held upright. The direction is only the wind direction if the meter turns into the wind (on a vane, back of the meter facing the wind).
- A fixed home station can use a shorter path such as `["WIDE2-1"]` or `["WIDE2-2"]`. See `path` in the config.

## Tests

`python -m unittest test_wx_home -v`. Four of the tests compare the packets and KISS frames with output from the firmware's own C++ code for the same inputs. The KISS TCP output is tested against a local test server (exact bytes arrive, and a closed port gives up cleanly), and the whole run loop was run against a fake meter and that server. Not tested against Soundmodem itself, and the Bluetooth and COM port parts (`bleak`, `pyserial`) cannot be tested without the hardware and have not been run yet.
