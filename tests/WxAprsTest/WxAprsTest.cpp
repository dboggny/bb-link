// Checks the APRS weather report builder, the wind conversion and the learning from phone beacons.
#include <stdio.h>
#include <string.h>
#include "WxAprs.h"

static int failures = 0;

#define CHECK(cond, ...)                \
  do                                    \
  {                                     \
    if (!(cond))                        \
    {                                   \
      printf("FAIL: ");                 \
      printf(__VA_ARGS__);              \
      printf("\n");                     \
      failures++;                       \
    }                                   \
  } while (0)

// Meter packet pointing east (heading 90) with the given wind, 20.0 C, 50 %, 1014.2 hPa
static WxPacket packet(uint16_t wind, int humidity = 50)
{
  WxPacket p = {};
  p.windRaw = wind;
  p.mag1 = WX_COMPASS_CENTER_MAG1 + 187;
  p.mag3 = WX_COMPASS_CENTER_MAG3;
  p.tempTenthsC = 200;
  p.humidityPct = humidity;
  p.pressureTenthsHpa = 10142;
  return p;
}

// Same, but pointing at the given magnetic heading (degrees)
static WxPacket packetHeading(uint16_t wind, float headingDeg)
{
  WxPacket p = packet(wind);
  float rad = headingDeg * 3.14159265f / 180.0f;
  p.mag1 = (int16_t)(WX_COMPASS_CENTER_MAG1 + 187.0f * sinf(rad));
  p.mag3 = (int16_t)(WX_COMPASS_CENTER_MAG3 + 187.0f * cosf(rad));
  return p;
}

static WxStation station()
{
  WxStation st;
  wxStationInit(&st);
  wxSetCallsign(&st, "N0CALL");
  strcpy(st.lat, "4043.84N");
  strcpy(st.lon, "07336.10W");
  st.havePos = true;
  return st;
}

static void windConversion()
{
  CHECK(wxWindMph(0) == 0.0f, "calm zero");
  CHECK(wxWindMph(299) == 0.0f, "noise below 300 is calm");
  CHECK(fabsf(wxWindMph(4300) - 10.0f) < 0.01f, "4300 is 10 mph, got %f", wxWindMph(4300));
  CHECK(fabsf(wxWindMph(12900) - 30.0f) < 0.01f, "12900 is 30 mph");
}

static void seaLevel()
{
  int v = wxSeaLevelTenths(10142, 100.0f);
  CHECK(v >= 10262 && v <= 10264, "sea level at 100 m, got %d", v);
  CHECK(wxSeaLevelTenths(10142, 0.0f) == 10142, "sea level at 0 m unchanged");
}

static void infoField()
{
  WxAggregator a;
  a.add(packet(4300), 1000);
  WxStation st = station();
  WxReport r = wxMakeReport(a, st);
  char info[128];
  size_t n = wxFormatInfo(info, sizeof(info), st, r);
  CHECK(n > 0, "info built");
  // meter pointing magnetic east (90) is 77 true with the -13 degree declination
  CHECK(strcmp(info, "!4043.84N/07336.10W_077/010g010t068r...p...P...h50b10142") == 0, "info was %s", info);

  // 100 percent humidity is sent as 00
  WxAggregator b;
  b.add(packet(0, 100), 1000);
  r = wxMakeReport(b, st);
  n = wxFormatInfo(info, sizeof(info), st, r);
  CHECK(strstr(info, "h00b") != NULL, "100 percent is h00: %s", info);
  CHECK(strstr(info, "_.../000g000") != NULL, "calm has no direction: %s", info);

  // altitude known: pressure is reduced to sea level
  st.altFeet = 328; // about 100 m
  st.haveAlt = true;
  r = wxMakeReport(a, st);
  CHECK(r.pressureTenthsMbar >= 10262 && r.pressureTenthsMbar <= 10265, "pressure with altitude %d", r.pressureTenthsMbar);

  // negative temperature keeps three characters
  WxAggregator c;
  WxPacket cold = packet(0);
  cold.tempTenthsC = -150; // -15 C = 5 F
  c.add(cold, 1000);
  WxStation st2 = station();
  r = wxMakeReport(c, st2);
  wxFormatInfo(info, sizeof(info), st2, r);
  CHECK(strstr(info, "t005") != NULL, "5 F: %s", info);
  cold.tempTenthsC = -300; // -30 C = -22 F
  WxAggregator d;
  d.add(cold, 1000);
  r = wxMakeReport(d, st2);
  wxFormatInfo(info, sizeof(info), st2, r);
  CHECK(strstr(info, "t-22") != NULL, "-22 F: %s", info);

  // no position yet: nothing is built
  WxStation none;
  wxStationInit(&none);
  CHECK(wxFormatInfo(info, sizeof(info), none, r) == 0, "no position, no packet");
}

static void spikesAndGlitches()
{
  WxAggregator a;
  a.add(packet(4300), 1000);
  a.add(packet(4300), 1250);
  a.add(packet(20000), 1500); // single spike
  a.add(packet(4300), 1750);
  CHECK(fabsf(a.gustMph() - 10.0f) < 0.1f, "spike removed, gust %f", a.gustMph());
  a.add(packet(40000), 2000); // negative glitch from the meter (as unsigned)
  CHECK(fabsf(a.gustMph() - 10.0f) < 0.1f, "glitch ignored, gust %f", a.gustMph());

  // sustained is the average of the last 2 minutes, gust is the peak
  WxAggregator b;
  uint32_t t = 0;
  for (int i = 0; i < 480; i++, t += 250)
  {
    b.add(packet(4300), t);
  }
  for (int i = 0; i < 40; i++, t += 250)
  {
    b.add(packet(8600), t);
  }
  // last 120 s = 110 s at 10 mph and 10 s at 20 mph
  CHECK(fabsf(b.sustainedMph() - 10.83f) < 0.4f, "sustained %f", b.sustainedMph());
  CHECK(fabsf(b.gustMph() - 20.0f) < 0.1f, "gust %f", b.gustMph());

  // calm for 15 minutes, then 30 s of blowing at about 12 mph right before a report:
  // the report sees it (the old one-minute buckets missed it when the report fell on the boundary)
  WxAggregator c;
  uint32_t u = 33900;
  for (int i = 0; i < 15 * 60 * 20; i++, u += 50)
  {
    c.add(packet(0), u);
  }
  for (int i = 0; i < 30 * 20; i++, u += 50)
  {
    c.add(packet(5160), u);
  }
  // 30 s of 12 mph in the last 120 s is a mean of about 3 mph
  CHECK(fabsf(c.sustainedMph() - 3.0f) < 0.4f, "blow then report: sustained %f", c.sustainedMph());

  // after a long silence nothing stale is left
  for (int i = 0; i < 40; i++) // the 3-sample median carries one old reading into the first samples
  {
    c.add(packet(0), u + 130000 + 50 * i);
  }
  CHECK(c.sustainedMph() < 0.1f, "stale data cleared: %f", c.sustainedMph());
}

static float angleDiff(float a, float b)
{
  float d = fabsf(a - b);
  return d > 180.0f ? 360.0f - d : d;
}

static void directionMean()
{
  const float decl = WX_DECLINATION_DEG;

  // headings either side of north average to north, not to south (circular mean)
  WxAggregator a;
  uint32_t t = 0;
  for (int i = 0; i < 200; i++, t += 250)
  {
    a.add(packetHeading(4300, (i % 2) ? 350.0f : 10.0f), t);
  }
  CHECK(a.hasDirection(), "direction known");
  CHECK(angleDiff(a.directionDeg(), 360.0f + decl) < 3.0f, "mean of 350 and 10 is north: %f", a.directionDeg());

  // only the last 2 minutes count: 5 minutes at heading 90, then 2 minutes at heading 180
  WxAggregator b;
  t = 0;
  for (int i = 0; i < 5 * 60 * 4; i++, t += 250)
  {
    b.add(packetHeading(4300, 90.0f), t);
  }
  for (int i = 0; i < 2 * 60 * 4; i++, t += 250)
  {
    b.add(packetHeading(4300, 180.0f), t);
  }
  CHECK(angleDiff(b.directionDeg(), 180.0f + decl) < 3.0f, "direction from the last 2 minutes: %f", b.directionDeg());

  // stronger wind weighs more: 20 mph from 90 and 10 mph from 180 in the window
  WxAggregator w;
  t = 0;
  for (int i = 0; i < 80 * 4; i++, t += 250)
  {
    w.add(packetHeading(8600, 90.0f), t);
  }
  for (int i = 0; i < 40 * 4; i++, t += 250)
  {
    w.add(packetHeading(4300, 180.0f), t);
  }
  float expect = atan2f(2.0f * 80.0f, 0.0f - 1.0f * 40.0f) * 180.0f / 3.14159265f; // east 160, south 40
  CHECK(angleDiff(w.directionDeg(), expect + decl) < 4.0f, "speed weighted mean: %f, expected %f", w.directionDeg(), expect + decl);

  // blowing earlier in the interval, calm for the last 3 minutes: the last direction is kept
  WxAggregator f;
  t = 0;
  for (int i = 0; i < 60 * 4; i++, t += 250)
  {
    f.add(packetHeading(4300, 270.0f), t);
  }
  for (int i = 0; i < 3 * 60 * 4; i++, t += 250)
  {
    // the vane stays put for the first 5 s of calm (the median filter still passes the last readings),
    // then the meter swings around while no wind turns the impeller
    f.add(packetHeading(0, i < 20 ? 270.0f : 45.0f), t);
  }
  CHECK(f.hasDirection(), "kept the last direction while calm");
  CHECK(angleDiff(f.directionDeg(), 270.0f + decl) < 3.0f, "last direction while it turned: %f", f.directionDeg());
  CHECK(f.sustainedMph() < 0.1f, "calm window, sustained %f", f.sustainedMph());
  CHECK(fabsf(f.gustMph() - 10.0f) < 0.1f, "gust from earlier in the interval %f", f.gustMph());

  // after a report with no wind at all in the next interval there is no direction
  f.resetInterval();
  for (int i = 0; i < 60 * 4; i++, t += 250)
  {
    f.add(packetHeading(0, 45.0f), t);
  }
  CHECK(!f.hasDirection(), "no wind in the interval, no direction");
}

static void callsigns()
{
  WxStation st;
  wxStationInit(&st);
  CHECK(!wxSetCallsign(&st, "NOCALL"), "NOCALL rejected");
  CHECK(!wxSetCallsign(&st, "??"), "junk rejected");
  CHECK(wxSetCallsign(&st, "k2abc-9") && strcmp(st.call, "K2ABC") == 0, "ssid removed, upper case");
  char src[16];
  wxSourceWithSsid(st, src, sizeof(src));
  CHECK(strcmp(src, "K2ABC-13") == 0, "source %s", src);
}

static void framing()
{
  uint8_t out[400];
  const char *info = "!4043.84N/07336.10W_090/010g010t068r...p...P...h50b10142";
  size_t n = wxBuildKissFrame(out, sizeof(out), "N0CALL-13", info, strlen(info));
  CHECK(n > 0, "frame built");
  CHECK(out[0] == 0xC0 && out[1] == 0x00 && out[n - 1] == 0xC0, "kiss start and end");
  CHECK(out[2] == ('A' << 1) && out[4] == ('Z' << 1), "tocall first");
  CHECK(out[9] == ('N' << 1), "source after destination");
  CHECK(out[15] == (uint8_t)(0x60 | (13 << 1)), "source ssid byte 0x%02X", out[15]);
  CHECK(out[2 + 28] == 0x03 && out[2 + 29] == 0xF0, "UI control and PID");
  CHECK(memcmp(out + 2 + 30, info, strlen(info)) == 0, "info follows");
  // last address has the extension bit
  CHECK(out[2 + 21 + 6] & 0x01, "last digipeater flagged");
  CHECK(!(out[2 + 6] & 0x01) && !(out[2 + 13] & 0x01), "destination and source not last");
}

static void learnFromPhone(const char *info, const char *call, WxStation *st, bool *changed)
{
  uint8_t out[400];
  size_t n = wxBuildKissFrame(out, sizeof(out), call, info, strlen(info));
  WxKissDeframer d;
  bool got = false;
  // feed in odd sized chunks to mimic BLE writes
  for (size_t i = 0; i < n; i++)
  {
    if (d.feed(out[i]))
    {
      got = true;
      *changed = wxLearnFromFrame(d.frame(), d.frameLen(), st);
    }
  }
  CHECK(got, "frame recovered from the byte stream");
}

static void learning()
{
  WxStation st;
  wxStationInit(&st);
  bool changed = false;
  learnFromPhone("!4043.84N/07336.10W>aprs.fi test /A=000090", "N0CALL-9", &st, &changed);
  CHECK(changed, "learned something");
  CHECK(st.haveCall && strcmp(st.call, "N0CALL") == 0, "callsign %s", st.call);
  CHECK(st.havePos && strcmp(st.lat, "4043.84N") == 0 && strcmp(st.lon, "07336.10W") == 0, "position %s %s", st.lat, st.lon);
  CHECK(st.haveAlt && st.altFeet == 90, "altitude %d", st.altFeet);

  // same beacon again changes nothing
  learnFromPhone("!4043.84N/07336.10W>aprs.fi test /A=000090", "N0CALL-9", &st, &changed);
  CHECK(!changed, "no change the second time");

  // the phone's altitude jumps around: each beacon moves the stored value a quarter of the way
  learnFromPhone("!4043.84N/07336.10W>x /A=000010", "N0CALL-9", &st, &changed);
  CHECK(st.altFeet == 70, "altitude smoothed down to %d", st.altFeet);
  learnFromPhone("!4043.84N/07336.10W>x /A=000170", "N0CALL-9", &st, &changed);
  CHECK(st.altFeet == 95, "altitude smoothed up to %d", st.altFeet);
  WxStation alt;
  wxStationInit(&alt);
  learnFromPhone("!4043.84N/07336.10W>x /A=-00030", "N0CALL-9", &alt, &changed);
  CHECK(alt.haveAlt && alt.altFeet == -30, "negative first altitude %d", alt.altFeet);
  for (int i = 0; i < 20; i++)
  {
    learnFromPhone("!4043.84N/07336.10W>x /A=000045", "N0CALL-9", &alt, &changed);
    learnFromPhone("!4043.84N/07336.10W>x /A=-00030", "N0CALL-9", &alt, &changed);
  }
  CHECK(alt.altFeet > -20 && alt.altFeet < 35, "alternating altitudes settle in the middle: %d", alt.altFeet);

  // with timestamp (@ type)
  WxStation st2;
  wxStationInit(&st2);
  learnFromPhone("@092345z4903.50N/07201.75W>comment", "W1AW", &st2, &changed);
  CHECK(st2.havePos && strcmp(st2.lat, "4903.50N") == 0 && strcmp(st2.lon, "07201.75W") == 0, "timestamped %s %s", st2.lat, st2.lon);

  // compressed position, example from the APRS spec: 49 30 N, 72 45 W
  WxStation st3;
  wxStationInit(&st3);
  learnFromPhone("=/5L!!<*e7> sTComment", "W1AW", &st3, &changed);
  CHECK(st3.havePos, "compressed position found");
  CHECK(strncmp(st3.lat, "4930.", 5) == 0 && strncmp(st3.lon, "07245.", 6) == 0, "compressed %s %s", st3.lat, st3.lon);

  // a message is not a position
  WxStation st4;
  wxStationInit(&st4);
  learnFromPhone(":N0CALL   :hello{1", "N0CALL-9", &st4, &changed);
  CHECK(!st4.havePos && !changed, "message ignored");

  // radio callsign wins over the phone's
  WxStation st5;
  wxStationInit(&st5);
  wxSetCallsign(&st5, "K2ABC");
  learnFromPhone("!4043.84N/07336.10W>x", "N0CALL-9", &st5, &changed);
  CHECK(strcmp(st5.call, "K2ABC") == 0, "radio callsign kept: %s", st5.call);
}

static void deframer()
{
  // escaped bytes inside a frame come out right
  WxKissDeframer d;
  const uint8_t bytes[] = {0xC0, 0x00, 0x41, 0xDB, 0xDC, 0x42, 0xDB, 0xDD, 0x43, 0xC0};
  bool got = false;
  for (size_t i = 0; i < sizeof(bytes); i++)
  {
    got = d.feed(bytes[i]);
  }
  CHECK(got && d.frameLen() == 6, "frame length %u", (unsigned)d.frameLen());
  const uint8_t want[] = {0x00, 0x41, 0xC0, 0x42, 0xDB, 0x43};
  CHECK(memcmp(d.frame(), want, 6) == 0, "unescaped bytes");
}

int main()
{
  windConversion();
  seaLevel();
  infoField();
  spikesAndGlitches();
  directionMean();
  callsigns();
  framing();
  learning();
  deframer();
  if (failures == 0)
  {
    printf("WxAprsTest: all checks passed\n");
    return 0;
  }
  printf("WxAprsTest: %d failure(s)\n", failures);
  return 1;
}
