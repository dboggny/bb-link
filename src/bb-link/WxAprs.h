#pragma once
#ifndef WXAPRS_H
#define WXAPRS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include "WxPacket.h"

/*
  Builds an APRS weather report (AX.25 UI frame inside a KISS frame) from the WEATHERmeter
  readings, and learns the station's callsign, position and altitude from the radio and the
  phone's own beacons, so nothing has to be typed in.

  No Arduino or ESP32 dependencies here on purpose, so it can be tested on a computer.
*/

// Wind conversion decided on 2026-12-05 from car and walking tests (see the protocol notes in
// the "Field Wx Station" project): mph = windRaw / 430, calm (0 mph) below 300 (idle noise).
static const float WX_WIND_COUNTS_PER_MPH = 430.0f;
static const uint16_t WX_WIND_CALM_BELOW = 300;
static const uint16_t WX_WIND_MAX_VALID = 32767; // larger means the meter sent a negative glitch value

// Wind averaging follows the NWS CWOP guide ("Weather Station Siting, Performance, and Data Quality
// Guide", section 3.c): mean wind speed and direction over the 2 minutes before the report, gust as
// the peak over the 10 minutes before it. We report every 10 minutes, so the gust window is the
// time since the last report (decision 2026-12-07).
static const int WX_MEAN_WIND_SECONDS = 120;

// Magnetic declination, degrees east positive (true = magnetic + declination). NYC is about -13.
// APRS and airport reports use true north, so the wind direction is corrected (decision 2026-12-05).
// Set to 0 to send the meter's magnetic heading instead.
static const float WX_DECLINATION_DEG = -13.0f;

// Weather stations commonly use SSID -13, which keeps this station separate from the phone's -9 etc.
static const int WX_APRS_SSID = 13;

// Experimental tocall (APZ prefix is reserved for experimental software).
#define WX_APRS_TOCALL "APZBBL"

// aprs.fi stored a station's weather only every 15 minutes or so when it was sent every 5, so 10 minutes
static const uint32_t WX_SEND_INTERVAL_MS = 10UL * 60UL * 1000UL;

inline float wxWindMph(uint16_t raw)
{
  return raw < WX_WIND_CALM_BELOW ? 0.0f : (float)raw / WX_WIND_COUNTS_PER_MPH;
}

inline uint16_t wxMedian3(uint16_t a, uint16_t b, uint16_t c)
{
  if (a > b)
  {
    uint16_t t = a;
    a = b;
    b = t;
  }
  if (b > c)
  {
    b = c;
  }
  return a > b ? a : b;
}

/*
  Station pressure to sea level using the standard atmosphere, tenths of hPa in and out.
  With no altitude known the caller sends the station pressure as is.
*/
inline int wxSeaLevelTenths(uint16_t stationTenthsHpa, float altitudeMeters)
{
  float p = (float)stationTenthsHpa * powf(1.0f - 2.25577e-5f * altitudeMeters, -5.25588f);
  return (int)(p + 0.5f);
}

/*
  Averages the meter readings for a report: sustained wind and wind direction over the last
  2 minutes (direction is a speed-weighted circular mean of the samples where the impeller was
  turning), the peak since the last report as the gust, and the latest temperature, humidity and
  pressure. If the impeller did not turn in the last 2 minutes but did earlier in the interval,
  the last direction seen while it was turning is used.
*/
class WxAggregator
{
public:
  void add(const WxPacket &p, uint32_t nowMs)
  {
    if (p.windRaw > WX_WIND_MAX_VALID)
    {
      return; // glitch
    }
    // Median of 3 removes single-sample spikes
    uint16_t raw = p.windRaw;
    uint16_t filtered = (histCount >= 2) ? wxMedian3(hist[0], hist[1], raw) : raw;
    hist[0] = hist[1];
    hist[1] = raw;
    if (histCount < 2)
    {
      histCount++;
    }

    // Rolling 2 minute average: one bin per second, so a report sees the last 2 minutes up to now
    advance(nowMs);
    binSum[binIdx] += filtered;
    binCount[binIdx]++;

    if (filtered > peakRaw)
    {
      peakRaw = filtered;
    }
    if (filtered >= WX_WIND_CALM_BELOW)
    {
      float d = wxHeadingDegrees(p, WX_COMPASS_CENTER_MAG1, WX_COMPASS_CENTER_MAG3) + WX_DECLINATION_DEG;
      while (d < 0.0f)
      {
        d += 360.0f;
      }
      while (d >= 360.0f)
      {
        d -= 360.0f;
      }
      dirDeg = d;
      haveDir = true;
      float rad = d * 3.14159265f / 180.0f;
      dirSin[binIdx] += (float)filtered * sinf(rad);
      dirCos[binIdx] += (float)filtered * cosf(rad);
    }
    last = p;
    havePacket = true;
  }

  bool ready() const { return havePacket; }
  float sustainedMph() const
  {
    uint32_t sum = 0, n = 0;
    for (int i = 0; i < WX_BINS; i++)
    {
      sum += binSum[i];
      n += binCount[i];
    }
    return n ? wxWindMph((uint16_t)(sum / n)) : 0.0f;
  }
  float gustMph() const { return wxWindMph(peakRaw); }
  bool hasDirection() const { return haveDir || windowDirection(NULL); }
  float directionDeg() const
  {
    float d;
    return windowDirection(&d) ? d : dirDeg;
  }
  const WxPacket &latest() const { return last; }

  // Start a new reporting interval (keeps the latest direction and readings)
  void resetInterval()
  {
    peakRaw = 0;
    haveDir = false;
  }

private:
  uint16_t hist[2] = {0, 0};
  uint8_t histCount = 0;
  static const int WX_BINS = WX_MEAN_WIND_SECONDS;
  uint32_t binSum[WX_BINS] = {};
  uint16_t binCount[WX_BINS] = {};
  float dirSin[WX_BINS] = {}; // wind-weighted direction vector, per second
  float dirCos[WX_BINS] = {};

  // Mean direction over the window; false if the impeller did not turn in it (or the vectors cancel)
  bool windowDirection(float *deg) const
  {
    float y = 0.0f, x = 0.0f;
    for (int i = 0; i < WX_BINS; i++)
    {
      y += dirSin[i];
      x += dirCos[i];
    }
    if (x * x + y * y < 1.0f)
    {
      return false;
    }
    if (deg)
    {
      float d = atan2f(y, x) * 180.0f / 3.14159265f;
      if (d < 0.0f)
      {
        d += 360.0f;
      }
      *deg = d;
    }
    return true;
  }
  bool started = false;
  uint32_t lastSec = 0;
  int binIdx = 0;

  // Moves to the bin for this second and clears the bins passed over (gaps with no data count as nothing)
  void advance(uint32_t nowMs)
  {
    uint32_t sec = nowMs / 1000UL;
    if (!started)
    {
      started = true;
      lastSec = sec;
      binIdx = (int)(sec % WX_BINS);
      return;
    }
    uint32_t steps = sec - lastSec; // wraps cleanly
    if (steps == 0)
    {
      return;
    }
    if (steps > WX_BINS)
    {
      steps = WX_BINS;
    }
    for (uint32_t i = 0; i < steps; i++)
    {
      binIdx = (binIdx + 1) % WX_BINS;
      binSum[binIdx] = 0;
      binCount[binIdx] = 0;
      dirSin[binIdx] = 0.0f;
      dirCos[binIdx] = 0.0f;
    }
    lastSec = sec;
  }
  uint16_t peakRaw = 0;
  bool haveDir = false;
  float dirDeg = 0.0f;
  WxPacket last = {};
  bool havePacket = false;
};

/*
  What we know about the station, learned from the radio (callsign) and from the phone's own
  beacons (callsign, position, altitude). The position strings are kept in APRS text form so
  they can be reused as is.
*/
struct WxStation
{
  char call[7];  // base callsign, no SSID, upper case
  char lat[9];   // DDMM.mmN
  char lon[10];  // DDDMM.mmW
  int altFeet;   // from "/A=" in a beacon comment
  bool haveCall;
  bool havePos;
  bool haveAlt;
};

inline void wxStationInit(WxStation *s)
{
  memset(s, 0, sizeof(*s));
}

// Takes "N0CALL" or "N0CALL-9"; ignores NOCALL and anything that is not a callsign.
inline bool wxSetCallsign(WxStation *s, const char *text)
{
  char base[7];
  size_t n = 0;
  for (; text[n] && text[n] != '-' && n < 6; n++)
  {
    char c = text[n];
    if (!isalnum((unsigned char)c))
    {
      return false;
    }
    base[n] = (char)toupper((unsigned char)c);
  }
  if (n < 3 || (text[n] && text[n] != '-'))
  {
    return false;
  }
  base[n] = 0;
  if (strcmp(base, "NOCALL") == 0)
  {
    return false;
  }
  strcpy(s->call, base);
  s->haveCall = true;
  return true;
}

/*
  Fields of the weather report. temp is in whole degrees F, pressure in tenths of a millibar.
*/
struct WxReport
{
  bool haveDir;
  int dirDeg;
  int windMph;
  int gustMph;
  int tempF;
  int humidityPct;
  int pressureTenthsMbar;
};

inline WxReport wxMakeReport(const WxAggregator &a, const WxStation &st)
{
  WxReport r;
  const WxPacket &p = a.latest();
  r.haveDir = a.hasDirection();
  r.dirDeg = (int)(a.directionDeg() + 0.5f) % 360;
  r.windMph = (int)(a.sustainedMph() + 0.5f);
  r.gustMph = (int)(a.gustMph() + 0.5f);
  if (r.gustMph < r.windMph)
  {
    r.gustMph = r.windMph;
  }
  float f = p.tempTenthsC / 10.0f * 9.0f / 5.0f + 32.0f;
  r.tempF = (int)(f >= 0 ? f + 0.5f : f - 0.5f);
  r.humidityPct = p.humidityPct > 100 ? 100 : (int)p.humidityPct;
  if (st.haveAlt)
  {
    r.pressureTenthsMbar = wxSeaLevelTenths(p.pressureTenthsHpa, st.altFeet * 0.3048f);
  }
  else
  {
    r.pressureTenthsMbar = (int)p.pressureTenthsHpa;
  }
  return r;
}

/*
  APRS position + weather information field, for example
  !4043.84N/07336.10W_220/004g005t060r...p...P...h50b10142
  Returns the length, or 0 if the buffer is too small or there is no position.
*/
inline size_t wxFormatInfo(char *out, size_t cap, const WxStation &st, const WxReport &r)
{
  if (!st.havePos)
  {
    return 0;
  }
  char dir[8];
  if (r.haveDir)
  {
    snprintf(dir, sizeof(dir), "%03d", r.dirDeg == 0 ? 360 : r.dirDeg);
  }
  else
  {
    strcpy(dir, "...");
  }
  int rh = r.humidityPct >= 100 ? 0 : r.humidityPct; // 00 means 100 percent
  int n = snprintf(out, cap, "!%s/%s_%s/%03dg%03dt%03dr...p...P...h%02db%05d",
                   st.lat, st.lon, dir, r.windMph > 999 ? 999 : r.windMph, r.gustMph > 999 ? 999 : r.gustMph,
                   r.tempF, rh, r.pressureTenthsMbar);
  return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

/* ---------- AX.25 and KISS framing ---------- */

// Encodes one AX.25 address (callsign with optional -SSID) into 7 bytes.
inline bool wxAx25Address(uint8_t *out, const char *text, bool isDest, bool last)
{
  size_t i = 0;
  const char *c = text;
  for (; *c && *c != '-' && i < 6; c++, i++)
  {
    out[i] = (uint8_t)(toupper((unsigned char)*c) << 1);
  }
  if (*c && *c != '-')
  {
    return false;
  }
  for (; i < 6; i++)
  {
    out[i] = (uint8_t)(' ' << 1);
  }
  int ssid = 0;
  if (*c == '-')
  {
    ssid = atoi(c + 1);
    if (ssid < 0 || ssid > 15)
    {
      return false;
    }
  }
  out[6] = (uint8_t)((isDest ? 0xE0 : 0x60) | (ssid << 1) | (last ? 1 : 0));
  return true;
}

/*
  Builds a complete KISS data frame (FEND, port/command 0, escaped AX.25 UI frame, FEND) for the
  radio's TNC. Path is WIDE1-1,WIDE2-1. Returns the length, or 0 on error.
*/
inline size_t wxBuildKissFrame(uint8_t *out, size_t cap, const char *sourceCall, const char *info, size_t infoLen)
{
  uint8_t ax[330];
  size_t n = 0;
  if (infoLen > 256)
  {
    return 0;
  }
  if (!wxAx25Address(ax + n, WX_APRS_TOCALL, true, false))
  {
    return 0;
  }
  n += 7;
  if (!wxAx25Address(ax + n, sourceCall, false, false))
  {
    return 0;
  }
  n += 7;
  if (!wxAx25Address(ax + n, "WIDE1-1", false, false))
  {
    return 0;
  }
  n += 7;
  if (!wxAx25Address(ax + n, "WIDE2-1", false, true))
  {
    return 0;
  }
  n += 7;
  ax[n++] = 0x03; // UI frame
  ax[n++] = 0xF0; // no layer 3
  memcpy(ax + n, info, infoLen);
  n += infoLen;

  size_t o = 0;
  if (cap < 4)
  {
    return 0;
  }
  out[o++] = 0xC0;
  out[o++] = 0x00;
  for (size_t i = 0; i < n; i++)
  {
    if (o + 3 > cap)
    {
      return 0;
    }
    if (ax[i] == 0xC0)
    {
      out[o++] = 0xDB;
      out[o++] = 0xDC;
    }
    else if (ax[i] == 0xDB)
    {
      out[o++] = 0xDB;
      out[o++] = 0xDD;
    }
    else
    {
      out[o++] = ax[i];
    }
  }
  out[o++] = 0xC0;
  return o;
}

// Source callsign with -13 as used for the weather report, for example "N0CALL-13".
inline void wxSourceWithSsid(const WxStation &st, char *out, size_t cap)
{
  snprintf(out, cap, "%s-%d", st.call, WX_APRS_SSID);
}

/* ---------- Learning from the phone's own beacons ---------- */

/*
  Splits the KISS byte stream the phone sends to the radio into frames. The phone may split a
  frame across several writes, so this keeps state between calls.
*/
class WxKissDeframer
{
public:
  // Returns true when a complete frame is ready. frame() starts with the KISS command byte.
  bool feed(uint8_t b)
  {
    if (b == 0xC0)
    {
      bool complete = inFrame && len > 1 && !overflow;
      if (complete)
      {
        memcpy(done, buf, len);
        doneLen = len;
      }
      inFrame = true;
      len = 0;
      escape = false;
      overflow = false;
      return complete;
    }
    if (!inFrame)
    {
      return false;
    }
    if (escape)
    {
      escape = false;
      b = (b == 0xDC) ? 0xC0 : (b == 0xDD) ? 0xDB : b;
    }
    else if (b == 0xDB)
    {
      escape = true;
      return false;
    }
    if (len < sizeof(buf))
    {
      buf[len++] = b;
    }
    else
    {
      overflow = true;
    }
    return false;
  }

  // The last complete frame, valid after feed() returned true
  const uint8_t *frame() const { return done; }
  size_t frameLen() const { return doneLen; }

private:
  uint8_t buf[400];
  uint8_t done[400];
  size_t len = 0;
  size_t doneLen = 0;
  bool inFrame = false;
  bool escape = false;
  bool overflow = false;
};

// Formats decimal degrees as APRS text, for example 40.7307 -> "4043.84N"
inline void wxFormatLat(char *out, double deg)
{
  char hemi = deg < 0 ? 'S' : 'N';
  deg = fabs(deg);
  int d = (int)deg;
  int hund = (int)((deg - d) * 6000.0 + 0.5);
  if (hund >= 6000)
  {
    d++;
    hund -= 6000;
  }
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%02d%02d.%02d%c", d, hund / 100, hund % 100, hemi);
  memcpy(out, tmp, 8);
  out[8] = 0;
}

inline void wxFormatLon(char *out, double deg)
{
  char hemi = deg < 0 ? 'W' : 'E';
  deg = fabs(deg);
  int d = (int)deg;
  int hund = (int)((deg - d) * 6000.0 + 0.5);
  if (hund >= 6000)
  {
    d++;
    hund -= 6000;
  }
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%03d%02d.%02d%c", d, hund / 100, hund % 100, hemi);
  memcpy(out, tmp, 9);
  out[9] = 0;
}

inline long wxBase91(const char *p, int n)
{
  long v = 0;
  for (int i = 0; i < n; i++)
  {
    v = v * 91 + (p[i] - 33);
  }
  return v;
}

/*
  Reads a position report (types ! = / @) out of an APRS information field, plain or compressed,
  and an altitude from "/A=nnnnnn" in the comment. Returns true if a position was found.
*/
inline bool wxParsePositionInfo(const char *info, size_t n, WxStation *st)
{
  if (n < 14)
  {
    return false;
  }
  const char *p = info + 1;
  size_t left = n - 1;
  if (info[0] == '/' || info[0] == '@')
  {
    if (left < 7)
    {
      return false;
    }
    p += 7; // timestamp
    left -= 7;
  }
  else if (info[0] != '!' && info[0] != '=')
  {
    return false;
  }

  if (left >= 19 && isdigit((unsigned char)p[0]))
  {
    // DDMM.mmN/DDDMM.mmW_
    bool ok = isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) &&
              p[4] == '.' && isdigit((unsigned char)p[5]) && isdigit((unsigned char)p[6]) && (p[7] == 'N' || p[7] == 'S') &&
              isdigit((unsigned char)p[9]) && isdigit((unsigned char)p[10]) && isdigit((unsigned char)p[11]) &&
              isdigit((unsigned char)p[12]) && isdigit((unsigned char)p[13]) && p[14] == '.' &&
              isdigit((unsigned char)p[15]) && isdigit((unsigned char)p[16]) && (p[17] == 'E' || p[17] == 'W');
    if (!ok)
    {
      return false;
    }
    memcpy(st->lat, p, 8);
    st->lat[8] = 0;
    memcpy(st->lon, p + 9, 9);
    st->lon[9] = 0;
    st->havePos = true;
  }
  else if (left >= 13 && !isdigit((unsigned char)p[0]))
  {
    // compressed: table, 4 lat, 4 lon, symbol, 2 cs, type
    double lat = 90.0 - (double)wxBase91(p + 1, 4) / 380926.0;
    double lon = -180.0 + (double)wxBase91(p + 5, 4) / 190463.0;
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0)
    {
      return false;
    }
    wxFormatLat(st->lat, lat);
    wxFormatLon(st->lon, lon);
    st->havePos = true;
  }
  else
  {
    return false;
  }

  // Altitude in feet, "/A=" and six characters (the information field is not null terminated)
  for (size_t i = 0; i + 9 <= n; i++)
  {
    if (memcmp(info + i, "/A=", 3) == 0)
    {
      size_t j = i + 3;
      bool neg = (info[j] == '-');
      if (neg)
      {
        j++;
      }
      int v = 0;
      int digits = 0;
      for (; j < n && digits < 6 && isdigit((unsigned char)info[j]); j++, digits++)
      {
        v = v * 10 + (info[j] - '0');
      }
      if (digits > 0)
      {
        // The phone's GPS altitude moves by tens of feet from one beacon to the next, which moves
        // the sea-level pressure by a few tenths of an hPa. Move a quarter of the way to each new
        // reading so the value settles.
        int reading = neg ? -v : v;
        if (st->haveAlt)
        {
          int diff = reading - st->altFeet;
          st->altFeet += (diff >= 0) ? (diff + 2) / 4 : -((-diff + 2) / 4);
        }
        else
        {
          st->altFeet = reading;
        }
        st->haveAlt = true;
        break;
      }
    }
  }
  return true;
}

/*
  Looks at one KISS frame sent by the phone (frame[0] is the KISS command byte). If it is an APRS
  beacon, updates the station callsign, position and altitude. Returns true if anything was learned.
*/
inline bool wxLearnFromFrame(const uint8_t *frame, size_t len, WxStation *st)
{
  if (len < 1 + 14 + 2 || (frame[0] & 0x0F) != 0x00)
  {
    return false;
  }
  const uint8_t *ax = frame + 1;
  size_t n = len - 1;
  // walk the address field to find the end (extension bit set on the last address)
  size_t addrEnd = 0;
  for (size_t i = 6; i < n; i += 7)
  {
    if (ax[i] & 0x01)
    {
      addrEnd = i + 1;
      break;
    }
    if (i > 7 * 10)
    {
      return false;
    }
  }
  if (addrEnd < 14 || addrEnd + 2 > n || ax[addrEnd] != 0x03 || ax[addrEnd + 1] != 0xF0)
  {
    return false;
  }
  char src[8];
  size_t k = 0;
  for (size_t i = 7; i < 13; i++)
  {
    char c = (char)(ax[i] >> 1);
    if (c != ' ')
    {
      src[k++] = c;
    }
  }
  src[k] = 0;

  const char *info = (const char *)(ax + addrEnd + 2);
  size_t infoLen = n - addrEnd - 2;
  WxStation tmp = *st;
  if (!wxParsePositionInfo(info, infoLen, &tmp))
  {
    return false;
  }
  // A position beacon from the phone: keep its callsign too if the radio has none
  if (!tmp.haveCall)
  {
    wxSetCallsign(&tmp, src);
  }
  bool changed = memcmp(&tmp, st, sizeof(tmp)) != 0;
  *st = tmp;
  return changed;
}

#endif
