// Checks the WEATHERmeter packet decoder against packets captured with nRF Connect on 2026-11-27.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "WxPacket.h"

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

static bool parse(const char *hex, WxPacket *p)
{
  uint8_t data[WX_PACKET_LEN];
  size_t n = 0;
  for (const char *c = hex; *c && n < WX_PACKET_LEN; c += 2)
  {
    if (*c == ' ')
    {
      c--;
      continue;
    }
    char byte[3] = {c[0], c[1], 0};
    data[n++] = (uint8_t)strtol(byte, NULL, 16);
  }
  return wxParsePacket(data, n, p);
}

static float heading(const char *hex)
{
  WxPacket p;
  parse(hex, &p);
  return wxHeadingDegrees(p, WX_COMPASS_CENTER_MAG1, WX_COMPASS_CENTER_MAG3);
}

// Smallest angle between two compass headings
static float diff(float a, float b)
{
  float d = fabsf(a - b);
  return d > 180.0f ? 360.0f - d : d;
}

int main()
{
  WxPacket p;

  // Meter still, 14:27:41
  CHECK(parse("0000 CEFD F403 1F01 F700 2F00 EF26 0000", &p), "still packet should parse");
  CHECK(p.windRaw == 0, "still wind %u", p.windRaw);
  CHECK(p.tempTenthsC == 247, "still temp %d", p.tempTenthsC);
  CHECK(p.humidityPct == 47, "still humidity %u", p.humidityPct);
  CHECK(p.pressureTenthsHpa == 9967, "still pressure %u", p.pressureTenthsHpa);
  CHECK(p.reserved == 0, "reserved %u", p.reserved);

  // Peak of the blow at 14:20:29
  CHECK(parse("7422 D7FD 3505 84FF FC00 3200 F026 0000", &p), "blow packet should parse");
  CHECK(p.windRaw == 8820, "blow wind %u", p.windRaw);
  CHECK(p.windRaw % 60 == 0, "wind should be a multiple of 60");
  CHECK(p.tempTenthsC == 252, "blow temp %d", p.tempTenthsC);
  CHECK(p.humidityPct == 50, "blow humidity %u", p.humidityPct);
  CHECK(p.pressureTenthsHpa == 9968, "blow pressure %u", p.pressureTenthsHpa);

  // Negative magnetometer values keep their sign
  CHECK(parse("0000 E9FD 6405 2B00 F500 3500 EF26 0000", &p), "grip packet should parse");
  CHECK(p.mag1 == -535, "mag1 %d", p.mag1);
  CHECK(p.mag2 == 1380, "mag2 %d", p.mag2);
  CHECK(p.mag3 == 43, "mag3 %d", p.mag3);

  // Wrong lengths are rejected
  uint8_t shortData[15] = {0};
  uint8_t longData[17] = {0};
  CHECK(!wxParsePacket(shortData, sizeof(shortData), &p), "15 bytes should be rejected");
  CHECK(!wxParsePacket(longData, sizeof(longData), &p), "17 bytes should be rejected");
  CHECK(!wxParsePacket(NULL, WX_PACKET_LEN, &p), "null data should be rejected");

  // Heading, meter held upright, steady readings from the 14:30 test.
  // mag1 and mag3 only: N (-545, 35), E (-355, -150), S (-575, -333), W (-735, -162)
  float n1 = heading("0000 DFFD 6D05 2300 F500 3500 EF26 0000"); // mag1 -545 (FDDF), mag3 35 (0023)
  float e1 = heading("0000 9DFE 4D05 7DFF F500 3700 EF26 0000"); // mag1 -355 (FE9D), mag3 -131 (FF7D)
  float s1 = heading("0000 C1FD DE05 B3FE F600 3800 F026 0000"); // mag1 -575 (FDC1), mag3 -333 (FEB3)
  float w1 = heading("0000 21FD F805 5FFF F600 3900 EF26 0000"); // mag1 -735 (FD21), mag3 -161 (FF5F)
  float n2 = heading("0000 D5FD 6805 3100 F600 3B00 F026 0000"); // second north: mag1 -555 (FDD5), mag3 49 (0031)
  printf("headings: N %.1f E %.1f S %.1f W %.1f N %.1f\n", n1, e1, s1, w1, n2);
  CHECK(diff(n1, 0.0f) < 10.0f, "north heading %.1f", n1);
  CHECK(diff(e1, 90.0f) < 10.0f, "east heading %.1f", e1);
  CHECK(diff(s1, 180.0f) < 10.0f, "south heading %.1f", s1);
  CHECK(diff(w1, 270.0f) < 10.0f, "west heading %.1f", w1);
  CHECK(diff(n2, 0.0f) < 10.0f, "second north heading %.1f", n2);

  // Always inside 0 to 360
  CHECK(n1 >= 0.0f && n1 < 360.0f, "range check");

  if (failures == 0)
  {
    printf("All WxPacket checks passed\n");
    return 0;
  }
  printf("%d check(s) failed\n", failures);
  return 1;
}
