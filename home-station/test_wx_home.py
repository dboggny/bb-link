"""
Tests for wx_home.py. Run with:  python -m unittest test_wx_home -v

The EXPECTED lines were produced by the firmware's own C++ code (src/bb-link/WxAprs.h) from the
same inputs, so a match means the Python port builds the same packets and KISS frames.
"""

import unittest

import wx_home as w

# name|info|kiss hex, from the C++ reference program (tocall APZBBL, source KD2RCQ-13, WIDE1-1,WIDE2-1)
EXPECTED = {
    "A": ("!4043.84N/07336.10W_286/006g012t071r...p...P...h55b10163",
          "c00082a0b4848498e0968864a486a27aae92888a624062ae92888a64406303f021343034332e38344e2f30373333362e3130575f3238362f3030366730313274303731722e2e2e702e2e2e502e2e2e683535623130313633c0"),
    "B": ("!4043.84N/07336.10W_.../000g000t022r...p...P...h00b10000",
          "c00082a0b4848498e0968864a486a27aae92888a624062ae92888a64406303f021343034332e38344e2f30373333362e3130575f2e2e2e2f3030306730303074303232722e2e2e702e2e2e502e2e2e683030623130303030c0"),
    "C": ("!4043.84N/07336.10W_058/000g005t086r...p...P...h40b10209",
          "c00082a0b4848498e0968864a486a27aae92888a624062ae92888a64406303f021343034332e38344e2f30373333362e3130575f3035382f3030306730303574303836722e2e2e702e2e2e502e2e2e683430623130323039c0"),
    "D": ("!4043.84N/07336.10W_250/003g003t068r...p...P...h60b10109",
          "c00082a0b4848498e0968864a486a27aae92888a624062ae92888a64406303f021343034332e38344e2f30373333362e3130575f3235302f3030336730303374303638722e2e2e702e2e2e502e2e2e683630623130313039c0"),
}


def mk(i, raw, temp, hum, pres):
    return {
        "wind_raw": raw,
        "mag1": -552 + ((i * 37) % 375 - 187),
        "mag2": 0,
        "mag3": -152 + ((i * 53) % 375 - 187),
        "temp_tenths_c": temp,
        "humidity_pct": hum,
        "pressure_tenths_hpa": pres,
    }


def report_for(agg, alt_ft):
    r = w.make_report(agg, alt_ft)
    info = w.format_info("4043.84N", "07336.10W", r)
    frame = w.build_kiss_frame("APZBBL", "KD2RCQ-13", ["WIDE1-1", "WIDE2-1"], info)
    return info, frame.hex()


def scenario(name):
    agg = w.Aggregator(-13.0)
    t0 = 1000000
    if name == "A":
        for i in range(600):
            agg.add(mk(i, 300 + (i * 97) % 5000, 215 + i % 7, 55, 10150 + i % 5), t0 + i * 250)
        return report_for(agg, 25)
    if name == "B":
        for i in range(600):
            agg.add(mk(i, 100, -55, 101, 10000), t0 + i * 250)
        return report_for(agg, None)
    if name == "C":
        for i in range(40):
            agg.add(mk(i, 2000, 300, 40, 10200), t0 + i * 250)
        for i in range(40, 640):
            agg.add(mk(i, 100, 300, 40, 10200), t0 + i * 250)
        return report_for(agg, 25)
    if name == "D":
        for i in range(400):
            agg.add(mk(i, 9000 if i == 100 else 1500, 200, 60, 10100), t0 + i * 250)
        return report_for(agg, 25)
    raise KeyError(name)


class MatchesFirmware(unittest.TestCase):
    def test_scenarios(self):
        for name, (info, kiss) in EXPECTED.items():
            got_info, got_kiss = scenario(name)
            self.assertEqual(got_info, info, "info for scenario " + name)
            self.assertEqual(got_kiss, kiss, "KISS frame for scenario " + name)


class Pieces(unittest.TestCase):
    def test_parse(self):
        data = bytes([0x20, 0x4e, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
                      0xd7, 0x00, 0x37, 0x00, 0xc7, 0x27, 0x00, 0x00])
        p = w.parse_packet(data)
        self.assertEqual(p["wind_raw"], 20000)
        self.assertEqual(p["mag1"], 16)
        self.assertEqual(p["temp_tenths_c"], 215)
        self.assertEqual(p["humidity_pct"], 55)
        self.assertEqual(p["pressure_tenths_hpa"], 10183)
        self.assertIsNone(w.parse_packet(data[:15]))
        self.assertIsNone(w.parse_packet(None))

    def test_negative_magnetometer(self):
        data = bytes([0, 0, 0xd8, 0xfd, 0, 0, 0x68, 0xff, 0, 0, 0, 0, 0, 0, 0, 0])
        p = w.parse_packet(data)
        self.assertEqual(p["mag1"], -552)
        self.assertEqual(p["mag3"], -152)

    def test_heading_points(self):
        c1, c3 = w.COMPASS_CENTER_MAG1, w.COMPASS_CENTER_MAG3
        for mag1, mag3, want in ((c1, c3 + 100, 0), (c1 + 100, c3, 90), (c1, c3 - 100, 180), (c1 - 100, c3, 270)):
            h = w.heading_degrees({"mag1": mag1, "mag3": mag3})
            self.assertAlmostEqual(h % 360, want, places=3)

    def test_wind_conversion(self):
        self.assertEqual(w.wind_mph(299), 0.0)
        self.assertAlmostEqual(w.wind_mph(4300), 10.0)

    def test_sea_level(self):
        # 25 ft is about 7.6 m, about 0.9 hPa
        self.assertEqual(w.sea_level_tenths(10000, 7.62), 10009)

    def test_latlon(self):
        self.assertEqual(w.format_lat(40.73067), "4043.84N")
        self.assertEqual(w.format_lon(-73.60167), "07336.10W")
        self.assertEqual(w.format_lat(-33.5), "3330.00S")
        self.assertEqual(w.format_lon(0.0), "00000.00E")
        self.assertEqual(w.format_lat(40.99999999), "4100.00N")  # minutes carry into degrees

    def test_bad_callsign(self):
        with self.assertRaises(ValueError):
            w.ax25_address("TOOLONGCALL", False, False)
        with self.assertRaises(ValueError):
            w.ax25_address("N0CALL-16", False, False)

    def test_glitch_rejected(self):
        agg = w.Aggregator(0.0)
        agg.add(mk(0, 40000, 200, 50, 10000), 1000)
        self.assertFalse(agg.ready())

    def test_direction_across_north(self):
        # Declination 0; headings 350 and 10 average to north, not 180
        agg = w.Aggregator(0.0)
        c1, c3 = w.COMPASS_CENTER_MAG1, w.COMPASS_CENTER_MAG3
        import math
        for i, hdg in enumerate([350, 10] * 20):
            p = {"wind_raw": 2000, "mag1": c1 + round(187 * math.sin(math.radians(hdg))),
                 "mag2": 0, "mag3": c3 + round(187 * math.cos(math.radians(hdg))),
                 "temp_tenths_c": 200, "humidity_pct": 50, "pressure_tenths_hpa": 10000}
            agg.add(p, 1000000 + i * 250)
        d = agg.direction_deg()
        self.assertLess(min(d, 360 - d), 2.0)


class OutputTests(unittest.TestCase):
    def _config(self, text):
        import os
        import tempfile
        with tempfile.NamedTemporaryFile("w", suffix=".toml", delete=False) as f:
            f.write(text)
        try:
            return w.load_config(f.name)
        finally:
            os.unlink(f.name)

    BASE = 'callsign = "KD2RCQ"\nlat = 40.0\nlon = -73.0\ndeclination_deg = -13.0\n'

    def test_tcp_sends_exact_frame(self):
        import socket
        import threading
        frame = w.build_kiss_frame("APZBBL", "KD2RCQ-13", ["WIDE1-1", "WIDE2-1"],
                                   "!4043.84N/07336.10W_286/006g012t071r...p...P...h55b10163")
        server = socket.socket()
        server.bind(("127.0.0.1", 0))
        server.listen(1)
        got = []

        def accept():
            conn, _ = server.accept()
            with conn:
                data = b""
                while True:
                    chunk = conn.recv(4096)
                    if not chunk:
                        break
                    data += chunk
                got.append(data)

        t = threading.Thread(target=accept)
        t.start()
        ok = w.send_to_kiss_tcp("127.0.0.1", server.getsockname()[1], frame, tries=1, retry_delay=0)
        t.join(5)
        server.close()
        self.assertTrue(ok)
        self.assertEqual(got, [frame])

    def test_tcp_nothing_listening_returns_false(self):
        import socket
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
        s.close()  # port is now closed
        self.assertFalse(w.send_to_kiss_tcp("127.0.0.1", port, b"\xc0\x00\xc0", tries=2, retry_delay=0))

    def test_send_frame_picks_output(self):
        calls = []
        orig = (w.send_to_tnc, w.send_to_kiss_tcp)
        w.send_to_tnc = lambda *a, **k: calls.append(("serial",) + a) or True
        w.send_to_kiss_tcp = lambda *a, **k: calls.append(("tcp",) + a) or True
        try:
            w.send_frame({"output": "tcp", "kiss_host": "127.0.0.1", "kiss_port": 8100,
                          "tnc_port": "", "tnc_baud": 9600}, b"x")
            w.send_frame({"output": "serial", "kiss_host": "127.0.0.1", "kiss_port": 8100,
                          "tnc_port": "COM5", "tnc_baud": 9600}, b"y")
        finally:
            w.send_to_tnc, w.send_to_kiss_tcp = orig
        self.assertEqual(calls, [("tcp", "127.0.0.1", 8100, b"x"), ("serial", "COM5", 9600, b"y")])

    def test_config_tcp_needs_no_com_port(self):
        c = self._config(self.BASE + 'output = "tcp"\nkiss_port = 8100\n')
        self.assertEqual((c["output"], c["kiss_host"], c["kiss_port"]), ("tcp", "127.0.0.1", 8100))

    def test_config_default_is_serial_and_needs_port(self):
        with self.assertRaises(SystemExit):
            self._config(self.BASE)
        c = self._config(self.BASE + 'tnc_port = "COM5"\n')
        self.assertEqual((c["output"], c["tnc_port"]), ("serial", "COM5"))

    def test_config_rejects_unknown_output(self):
        with self.assertRaises(SystemExit):
            self._config(self.BASE + 'output = "usb"\n')


if __name__ == "__main__":
    unittest.main()
