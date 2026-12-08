#!/usr/bin/env python3
"""
wx_home.py - WeatherFlow WEATHERmeter (WFANO-02) to APRS weather beacon, for a home station.

Reads the meter over Bluetooth LE, builds the same APRS weather report as the B.B. Link
firmware (wx-aprs-beacon branch), and sends it as a KISS frame either to a Mobilinkd TNC over
its Bluetooth serial port (output = "serial", a COM port on Windows) or to a software TNC's
KISS TCP port (output = "tcp", Soundmodem is 127.0.0.1 port 8100). The TNC and radio transmit.

Nothing is sent to the internet. Reports only reach aprs.fi if an iGate hears the radio.

    python wx_home.py --config config.toml              run, report every interval_seconds
    python wx_home.py --config config.toml --dry-run    print the reports, do not touch the TNC
    python wx_home.py --config config.toml --once       send one report and exit

The conversion and averaging code is a port of src/bb-link/WxAprs.h and WxPacket.h.
test_wx_home.py checks it against that C++ code.
"""

import argparse
import asyncio
import math
import socket
import struct
import sys
import time

# ---------- meter protocol (see wfano-02-ble-protocol in the Field Wx Station project) ----------

DATA_UUID = "961f0005-d2d6-43e3-a417-3bb8217e0e01"
NAME_PREFIX = "WFANO"
PACKET_LEN = 16

# Compass centre for the upright grip (mag1, mag3), measured 2026-11-27 on the user's meter.
COMPASS_CENTER_MAG1 = -552
COMPASS_CENTER_MAG3 = -152

# mph = raw / 430, calm below raw 300. Glitch values above 32767 are rejected.
WIND_COUNTS_PER_MPH = 430.0
WIND_CALM_BELOW = 300
WIND_MAX_VALID = 32767

# NWS CWOP guide, section 3.c: 2 minute mean of speed and direction, gust since the last report.
MEAN_WIND_SECONDS = 120

DEFAULT_TOCALL = "APZWXH"  # APZ prefix is for experimental software


def parse_packet(data):
    """16 bytes from the meter -> dict, or None if it is not a 16 byte packet."""
    if data is None or len(data) != PACKET_LEN:
        return None
    wind, mag1, mag2, mag3, temp, hum, pres, _ = struct.unpack("<HhhhhHHH", bytes(data))
    return {
        "wind_raw": wind,
        "mag1": mag1,
        "mag2": mag2,
        "mag3": mag3,
        "temp_tenths_c": temp,
        "humidity_pct": hum,
        "pressure_tenths_hpa": pres,
    }


def heading_degrees(p):
    """Magnetic heading 0..360 from the upright grip."""
    east = float(p["mag1"] - COMPASS_CENTER_MAG1)
    north = float(p["mag3"] - COMPASS_CENTER_MAG3)
    d = math.degrees(math.atan2(east, north))
    return d + 360.0 if d < 0.0 else d


def wind_mph(raw):
    return 0.0 if raw < WIND_CALM_BELOW else raw / WIND_COUNTS_PER_MPH


def median3(a, b, c):
    return sorted((a, b, c))[1]


def sea_level_tenths(station_tenths_hpa, altitude_m):
    """Standard-atmosphere reduction to sea level, tenths of hPa in and out."""
    p = station_tenths_hpa * math.pow(1.0 - 2.25577e-5 * altitude_m, -5.25588)
    return int(p + 0.5)


class Aggregator:
    """Sustained wind and direction over the last 2 minutes, gust since the last report."""

    BINS = MEAN_WIND_SECONDS

    def __init__(self, declination_deg):
        self.declination = declination_deg
        self.hist = [0, 0]
        self.hist_count = 0
        self.bin_sum = [0] * self.BINS
        self.bin_count = [0] * self.BINS
        self.dir_sin = [0.0] * self.BINS
        self.dir_cos = [0.0] * self.BINS
        self.started = False
        self.last_sec = 0
        self.bin_idx = 0
        self.peak_raw = 0
        self.have_dir = False
        self.dir_deg = 0.0
        self.last = None

    def ready(self):
        return self.last is not None

    def add(self, p, now_ms):
        if p["wind_raw"] > WIND_MAX_VALID:
            return  # glitch
        raw = p["wind_raw"]
        filtered = median3(self.hist[0], self.hist[1], raw) if self.hist_count >= 2 else raw
        self.hist[0] = self.hist[1]
        self.hist[1] = raw
        if self.hist_count < 2:
            self.hist_count += 1

        self._advance(now_ms)
        self.bin_sum[self.bin_idx] += filtered
        self.bin_count[self.bin_idx] += 1
        if filtered > self.peak_raw:
            self.peak_raw = filtered
        if filtered >= WIND_CALM_BELOW:
            d = (heading_degrees(p) + self.declination) % 360.0
            self.dir_deg = d
            self.have_dir = True
            rad = math.radians(d)
            self.dir_sin[self.bin_idx] += filtered * math.sin(rad)
            self.dir_cos[self.bin_idx] += filtered * math.cos(rad)
        self.last = p

    def _advance(self, now_ms):
        sec = now_ms // 1000
        if not self.started:
            self.started = True
            self.last_sec = sec
            self.bin_idx = sec % self.BINS
            return
        steps = sec - self.last_sec
        if steps <= 0:
            return
        steps = min(steps, self.BINS)
        for _ in range(steps):
            self.bin_idx = (self.bin_idx + 1) % self.BINS
            self.bin_sum[self.bin_idx] = 0
            self.bin_count[self.bin_idx] = 0
            self.dir_sin[self.bin_idx] = 0.0
            self.dir_cos[self.bin_idx] = 0.0
        self.last_sec = sec

    def _window_direction(self):
        y = sum(self.dir_sin)
        x = sum(self.dir_cos)
        if x * x + y * y < 1.0:
            return None
        d = math.degrees(math.atan2(y, x))
        return d + 360.0 if d < 0.0 else d

    def sustained_mph(self):
        n = sum(self.bin_count)
        return wind_mph(sum(self.bin_sum) // n) if n else 0.0

    def gust_mph(self):
        return wind_mph(self.peak_raw)

    def has_direction(self):
        return self.have_dir or self._window_direction() is not None

    def direction_deg(self):
        d = self._window_direction()
        return d if d is not None else self.dir_deg

    def reset_interval(self):
        self.peak_raw = 0
        self.have_dir = False


def make_report(agg, altitude_ft=None):
    p = agg.last
    r = {}
    r["have_dir"] = agg.has_direction()
    r["dir_deg"] = int(agg.direction_deg() + 0.5) % 360
    r["wind_mph"] = int(agg.sustained_mph() + 0.5)
    r["gust_mph"] = max(int(agg.gust_mph() + 0.5), r["wind_mph"])
    f = p["temp_tenths_c"] / 10.0 * 9.0 / 5.0 + 32.0
    r["temp_f"] = int(f + 0.5) if f >= 0 else int(f - 0.5)
    r["humidity_pct"] = min(p["humidity_pct"], 100)
    if altitude_ft is not None:
        r["pressure_tenths_mbar"] = sea_level_tenths(p["pressure_tenths_hpa"], altitude_ft * 0.3048)
    else:
        r["pressure_tenths_mbar"] = p["pressure_tenths_hpa"]
    return r


# ---------- APRS packet and KISS framing ----------

def format_lat(lat):
    hemi = "N" if lat >= 0 else "S"
    v = abs(lat)
    d = int(v)
    hund = int(round((v - d) * 6000))
    if hund >= 6000:
        d += 1
        hund -= 6000
    return "%02d%02d.%02d%s" % (d, hund // 100, hund % 100, hemi)


def format_lon(lon):
    hemi = "E" if lon >= 0 else "W"
    v = abs(lon)
    d = int(v)
    hund = int(round((v - d) * 6000))
    if hund >= 6000:
        d += 1
        hund -= 6000
    return "%03d%02d.%02d%s" % (d, hund // 100, hund % 100, hemi)


def format_info(lat_text, lon_text, r):
    """!DDMM.mmN/DDDMM.mmW_DIR/SPDgGUSTtTEMPr...p...P...hHHbBBBBB"""
    direction = "%03d" % (360 if r["dir_deg"] == 0 else r["dir_deg"]) if r["have_dir"] else "..."
    rh = 0 if r["humidity_pct"] >= 100 else r["humidity_pct"]  # 00 means 100 percent
    return "!%s/%s_%s/%03dg%03dt%03dr...p...P...h%02db%05d" % (
        lat_text, lon_text, direction, min(r["wind_mph"], 999), min(r["gust_mph"], 999),
        r["temp_f"], rh, r["pressure_tenths_mbar"])


def ax25_address(text, is_dest, last):
    call, _, ssid_text = text.partition("-")
    if not (1 <= len(call) <= 6) or not call.isalnum():
        raise ValueError("bad callsign %r" % text)
    ssid = int(ssid_text) if ssid_text else 0
    if not 0 <= ssid <= 15:
        raise ValueError("bad SSID in %r" % text)
    out = bytearray((ord(c) << 1) & 0xFF for c in call.upper().ljust(6))
    out.append((0xE0 if is_dest else 0x60) | (ssid << 1) | (1 if last else 0))
    return bytes(out)


def build_kiss_frame(tocall, source, path, info):
    """KISS data frame (port 0): FEND 00 <escaped AX.25 UI frame> FEND."""
    ax = ax25_address(tocall, True, False) + ax25_address(source, False, not path)
    for i, digi in enumerate(path):
        ax += ax25_address(digi, False, i == len(path) - 1)
    ax += b"\x03\xf0" + info.encode("ascii")
    out = bytearray(b"\xc0\x00")
    for b in ax:
        if b == 0xC0:
            out += b"\xdb\xdc"
        elif b == 0xDB:
            out += b"\xdb\xdd"
        else:
            out.append(b)
    out.append(0xC0)
    return bytes(out)


# ---------- running it ----------

def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def load_config(path):
    try:
        import tomllib
    except ImportError:
        sys.exit("Python 3.11 or newer is needed (for the TOML config file).")
    with open(path, "rb") as f:
        c = tomllib.load(f)
    c.setdefault("output", "serial")
    if c["output"] not in ("serial", "tcp"):
        sys.exit("config.toml: output must be \"serial\" or \"tcp\"")
    required = ["callsign", "lat", "lon", "declination_deg"]
    required.append("tnc_port" if c["output"] == "serial" else "kiss_port")
    for key in required:
        if key not in c:
            sys.exit("config.toml is missing '%s'" % key)
    c.setdefault("kiss_host", "127.0.0.1")
    c.setdefault("tnc_port", "")
    c.setdefault("ssid", 13)
    c.setdefault("tnc_baud", 9600)
    c.setdefault("interval_seconds", 600)
    c.setdefault("first_report_delay_seconds", 60)
    c.setdefault("path", ["WIDE1-1", "WIDE2-1"])
    c.setdefault("tocall", DEFAULT_TOCALL)
    c.setdefault("altitude_ft", None)
    c.setdefault("meter_address", "")
    return c


def send_to_tnc(port, baud, frame, tries=3, retry_delay=5):
    import serial  # pyserial
    for attempt in range(1, tries + 1):
        try:
            # Open, write, close: the TNC's Bluetooth link is only held while sending.
            with serial.Serial(port, baud, timeout=2, write_timeout=10) as s:
                s.write(frame)
                s.flush()
                time.sleep(1.0)
            return True
        except (serial.SerialException, OSError) as e:
            log("TNC: send failed (try %d of %d): %s" % (attempt, tries, e))
            time.sleep(retry_delay)
    return False


def send_to_kiss_tcp(host, port, frame, tries=3, retry_delay=5):
    """Send one KISS frame to a software TNC's KISS TCP port (Soundmodem: 127.0.0.1 port 8100)."""
    for attempt in range(1, tries + 1):
        try:
            # Connect, write, close, like the serial path, so the port is free between reports.
            with socket.create_connection((host, port), timeout=5) as s:
                s.sendall(frame)
                time.sleep(0.5)
            return True
        except OSError as e:
            log("KISS TCP %s:%d: send failed (try %d of %d): %s. Is Soundmodem running with its "
                "KISS server enabled on that port?" % (host, port, attempt, tries, e))
            time.sleep(retry_delay)
    return False


def send_frame(cfg, frame):
    if cfg["output"] == "tcp":
        return send_to_kiss_tcp(cfg["kiss_host"], cfg["kiss_port"], frame)
    return send_to_tnc(cfg["tnc_port"], cfg["tnc_baud"], frame)


async def meter_task(agg, cfg, state):
    from bleak import BleakClient, BleakScanner

    def on_data(_sender, data):
        p = parse_packet(data)
        if p is not None:
            agg.add(p, int(time.monotonic() * 1000))
            state["last_data"] = time.monotonic()

    while True:
        try:
            if cfg["meter_address"]:
                target = cfg["meter_address"]
            else:
                dev = await BleakScanner.find_device_by_filter(
                    lambda d, ad: ((ad.local_name or d.name or "")).startswith(NAME_PREFIX), timeout=15)
                if dev is None:
                    log("Meter: not found, still looking (is it on, and is the WeatherFlow app closed?)")
                    continue
                log("Meter: found %s" % (dev.name or dev.address))
                target = dev
            async with BleakClient(target, timeout=20) as client:
                await client.start_notify(DATA_UUID, on_data)
                log("Meter: connected")
                while client.is_connected:
                    await asyncio.sleep(1)
            log("Meter: disconnected")
        except Exception as e:  # keep trying, Bluetooth drops are normal
            log("Meter: %s" % e)
        await asyncio.sleep(5)


async def run(cfg, dry_run, once):
    agg = Aggregator(cfg["declination_deg"])
    state = {"last_data": 0.0}
    source = "%s-%d" % (cfg["callsign"].upper(), cfg["ssid"])
    lat_text, lon_text = format_lat(cfg["lat"]), format_lon(cfg["lon"])
    log("Station %s at %s %s, altitude %s" % (
        source, lat_text, lon_text, "%d ft" % cfg["altitude_ft"] if cfg["altitude_ft"] is not None else "unknown (sending station pressure)"))

    meter = asyncio.create_task(meter_task(agg, cfg, state))
    try:
        while not agg.ready():
            await asyncio.sleep(1)
        log("Meter data is flowing. First report in %d s." % cfg["first_report_delay_seconds"])
        due = time.monotonic() + cfg["first_report_delay_seconds"]
        last_status = 0.0
        while True:
            now = time.monotonic()
            if now - last_status >= 60:
                last_status = now
                p = agg.last
                log("Meter: wind raw %d, %.1f F, %d%%, %.1f hPa, data %.0f s old" % (
                    p["wind_raw"], p["temp_tenths_c"] / 10.0 * 9.0 / 5.0 + 32.0, p["humidity_pct"],
                    p["pressure_tenths_hpa"] / 10.0, now - state["last_data"]))
            if now >= due:
                if now - state["last_data"] > 15:
                    log("Report waiting: no fresh meter data")
                    due = now + 15
                else:
                    r = make_report(agg, cfg["altitude_ft"])
                    info = format_info(lat_text, lon_text, r)
                    frame = build_kiss_frame(cfg["tocall"], source, cfg["path"], info)
                    log("Report: %s" % info)
                    ok = True
                    if dry_run:
                        log("Dry run: not sent (%d byte KISS frame)" % len(frame))
                    else:
                        ok = await asyncio.to_thread(send_frame, cfg, frame)
                        log("Sent to the TNC" if ok else "Gave up on this report")
                    if ok:
                        agg.reset_interval()
                    if once:
                        return 0 if ok else 1
                    due = time.monotonic() + cfg["interval_seconds"]
            await asyncio.sleep(1)
    finally:
        meter.cancel()


def main():
    ap = argparse.ArgumentParser(description="WEATHERmeter to APRS weather beacon through a Mobilinkd TNC or a KISS TCP port")
    ap.add_argument("--config", default="config.toml")
    ap.add_argument("--dry-run", action="store_true", help="print reports, do not use the TNC")
    ap.add_argument("--once", action="store_true", help="send one report, then exit")
    args = ap.parse_args()
    cfg = load_config(args.config)
    try:
        sys.exit(asyncio.run(run(cfg, args.dry_run, args.once)) or 0)
    except KeyboardInterrupt:
        log("Stopped.")


if __name__ == "__main__":
    main()
