#pragma once
#ifndef WXPACKET_H
#define WXPACKET_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>

/*
  Decoder for the live data packet of the WeatherFlow WEATHERmeter (model WFANO-02),
  characteristic 961F0005-D2D6-43E3-A417-3BB8217E0E01 (notify, about 4 per second).

  16 bytes: eight little-endian 16-bit words. The field meanings were worked out
  with nRF Connect, see the protocol notes in the "Field Wx Station" project.

  No Arduino or ESP32 dependencies here on purpose, so it can be tested on a computer.
*/

static const size_t WX_PACKET_LEN = 16;

struct WxPacket
{
  uint16_t windRaw;           // Impeller reading, always a multiple of 60 (likely rpm). NOT yet a speed.
  int16_t mag1;               // Magnetometer axes. Which two swing with heading depends on how the
  int16_t mag2;               // meter is held. Held upright, heading uses mag1 and mag3.
  int16_t mag3;
  int16_t tempTenthsC;        // 0.1 degC
  uint16_t humidityPct;       // %RH
  uint16_t pressureTenthsHpa; // 0.1 hPa, probably station pressure (not sea level)
  uint16_t reserved;          // always 0 so far
};

/*
  Compass centre for the upright grip, measured on 2026-11-27 after the app's compass
  calibration: holding the meter upright and turning N, E, S, W, the pair (mag1, mag3)
  traced a circle of radius about 187 around this point.
*/
static const int16_t WX_COMPASS_CENTER_MAG1 = -552;
static const int16_t WX_COMPASS_CENTER_MAG3 = -152;

inline uint16_t wxWord(const uint8_t *data, int index)
{
  return (uint16_t)(data[2 * index] | (data[2 * index + 1] << 8));
}

// Returns false if the data is not a 16 byte packet.
inline bool wxParsePacket(const uint8_t *data, size_t len, WxPacket *out)
{
  if (data == NULL || out == NULL || len != WX_PACKET_LEN)
  {
    return false;
  }

  out->windRaw = wxWord(data, 0);
  out->mag1 = (int16_t)wxWord(data, 1);
  out->mag2 = (int16_t)wxWord(data, 2);
  out->mag3 = (int16_t)wxWord(data, 3);
  out->tempTenthsC = (int16_t)wxWord(data, 4);
  out->humidityPct = wxWord(data, 5);
  out->pressureTenthsHpa = wxWord(data, 6);
  out->reserved = wxWord(data, 7);
  return true;
}

// Magnetic heading in degrees, 0 to 360 (0 = north, 90 = east). Upright grip only.
inline float wxHeadingDegrees(const WxPacket &p, int16_t centerMag1, int16_t centerMag3)
{
  float east = (float)(p.mag1 - centerMag1);
  float north = (float)(p.mag3 - centerMag3);
  float degrees = atan2f(east, north) * 180.0f / 3.14159265f;
  if (degrees < 0.0f)
  {
    degrees += 360.0f;
  }
  return degrees;
}

#endif
