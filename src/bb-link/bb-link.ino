/*
  (c) 2024 Island Magic Co. All Rights Reserved.

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.
*/

#include <ArduinoLog.h>
const char *logLevels[] = {"OFF", "FATAL", "ERROR", "WARNING", "INFO", "TRACE", "VERBOSE"};

#include "Adapter.h"
Adapter *adapter = nullptr;

#include "WxMeter.h"
#include "WxBeacon.h"
#if WX_METER_ENABLED
WxMeter *wxMeter = nullptr;
WxBeacon *wxBeacon = nullptr;
unsigned long lastWxReport = 0;
#define WX_REPORT_INTERVAL 5000 // ms between status lines on the serial monitor
void reportWx();

// LED indicators for the weather meter, flashed on top of the normal adapter pattern
#define WX_METER_TICK_INTERVAL 4000 // ms between cyan ticks while the meter is connected
#define WX_COLOR_METER 0x00FFFF     // cyan, one short tick: meter connected
#define WX_COLOR_BEACON 0xFFFFFF    // white, two quick flashes: weather report sent to the radio
unsigned long lastMeterTick = 0;
uint32_t lastBeaconSent = 0;
void indicateWx();
#endif

void setup()
{
  // Slow down to save power
  setCpuFrequencyMhz(80); // 240, 160, 80

  Serial.begin(115200);
  delay(1000);

  // LOG_LEVEL_FATAL, LOG_LEVEL_ERROR, LOG_LEVEL_WARNING, LOG_LEVEL_INFO, LOG_LEVEL_TRACE, LOG_LEVEL_VERBOSE
  Log.begin(LOG_LEVEL_INFO, &Serial);
  Log.setPrefix(logPrintPrefix);

  adapter = new Adapter();

  Serial.println("\n ___   ___     _    _      _");
  Serial.println("| _ ) | _ )   | |  (_)_ _ | |__");
  Serial.println("| _ \\_| _ \\_  | |__| | ' \\| / /");
  Serial.println("|___(_)___(_) |____|_|_||_|_\\_\\\n");

  Serial.printf("Booting up %s v%d.%d.%d on %s v%d.%d\n\n", adapter->getAdapterName().c_str(), FIRMWARE_VERSION_MAJOR, FIRMWARE_VERSION_MINOR, FIRMWARE_VERSION_PATCH, HARDWARE_BOARD == hardware_board_tinypico ? "TinyPICO" : "Pico32", HARDWARE_VERSION_MAJOR, HARDWARE_VERSION_MINOR);

  Serial.printf("Heap free: %d, usage: %d %%\n", ESP.getFreeHeap(), 100 - (ESP.getFreeHeap() * 100) / ESP.getHeapSize());
  // ESP.getFreeSketchSpace() returns the total sketch space
  Serial.printf("Flash size: %d, total: %d, usage: %d %%\n", ESP.getSketchSize(), ESP.getFreeSketchSpace(), (ESP.getSketchSize() * 100) / ESP.getFreeSketchSpace());
  Serial.printf("CPU clock: %d Mhz\n", getCpuFrequencyMhz());
  Serial.printf("Log level: %s\n", logLevels[Log.getLevel()]);

  adapter->init();

#if WX_METER_ENABLED
  // Bridge::init() has started BLE by now, so the meter client can share it
  wxMeter = new WxMeter();
  wxMeter->init();
  wxBeacon = new WxBeacon(wxMeter, &adapter->bridge);
  wxBeacon->init();
#endif
}

void loop()
{
  adapter->perform();

#if WX_METER_ENABLED
  if (adapter->bridge.isReady())
  {
    wxMeter->linksAreUp();
  }
  wxMeter->perform();
  wxBeacon->perform();
  indicateWx();
  reportWx();
#endif
}

#if WX_METER_ENABLED
// Beacon sent takes priority over the meter tick; a flash that cannot start yet is retried next pass
void indicateWx()
{
  uint32_t sent = wxBeacon->sentTotal();
  if (sent != lastBeaconSent)
  {
    if (adapter->pulseStatus(WX_COLOR_BEACON, 2))
    {
      lastBeaconSent = sent;
    }
    return;
  }

  if (wxMeter->isConnected() && millis() - lastMeterTick >= WX_METER_TICK_INTERVAL)
  {
    if (adapter->pulseStatus(WX_COLOR_METER, 1))
    {
      lastMeterTick = millis();
    }
  }
}

// Bench test output: the latest meter reading next to the link and memory status
void reportWx()
{
  if (millis() - lastWxReport < WX_REPORT_INTERVAL)
  {
    return;
  }
  lastWxReport = millis();

  char beaconStatus[96];
  wxBeacon->statusLine(beaconStatus, sizeof(beaconStatus));
  Serial.printf("WXB: %s\n", beaconStatus);

  const char *radio = adapter->bridge.btcConnected() ? "up" : "down";
  const char *both = adapter->bridge.isReady() ? "yes" : "no";

  WxPacket p;
  uint32_t ageMs = 0;
  if (wxMeter->getLatest(&p, &ageMs))
  {
    Serial.printf("WX: meter=%s age=%ums wind=%u temp=%.1fC rh=%u%% p=%.1fhPa hdg=%.0f pkts=%u | radio=%s radio+phone=%s | heap=%u min=%u\n",
                  wxMeter->isConnected() ? "up" : "down", (unsigned)ageMs, p.windRaw, p.tempTenthsC / 10.0f, p.humidityPct,
                  p.pressureTenthsHpa / 10.0f, wxHeadingDegrees(p, WX_COMPASS_CENTER_MAG1, WX_COMPASS_CENTER_MAG3),
                  (unsigned)wxMeter->packetCount(), radio, both, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
  }
  else
  {
    Serial.printf("WX: meter=%s no data yet | radio=%s radio+phone=%s | heap=%u min=%u\n",
                  wxMeter->isConnected() ? "up" : "down", radio, both, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
  }
}
#endif

void logPrintPrefix(Print* _logOutput, int logLevel)
{
  logPrintSetColor(_logOutput, logLevel);
  logPrintTimestamp(_logOutput);
}

void logPrintSetColor(Print* _logOutput, int logLevel)
{
  switch (logLevel)
  {
    case LOG_LEVEL_FATAL:
      _logOutput->print("\033[31m"); // red
      break;
    case LOG_LEVEL_ERROR:
      _logOutput->print("\033[31m"); // red
      break;
    case LOG_LEVEL_WARNING:
      _logOutput->print("\033[33m"); // yellow
      break;
    case LOG_LEVEL_INFO:
      _logOutput->print("\033[0m"); // default
      break;
    case LOG_LEVEL_TRACE:
      _logOutput->print("\033[36m"); // cyan
  }
}

void logPrintTimestamp(Print* _logOutput) 
{
  const unsigned long MSECS_PER_SEC       = 1000;
  const unsigned long SECS_PER_MIN        = 60;
  const unsigned long SECS_PER_HOUR       = 3600;
  const unsigned long SECS_PER_DAY        = 86400;
  const unsigned long msecs               =  millis();
  const unsigned long secs                =  msecs / MSECS_PER_SEC;
  const unsigned long milliseconds        =  msecs % MSECS_PER_SEC;
  const unsigned long seconds             =  secs  % SECS_PER_MIN ;
  const unsigned long minutes             = (secs  / SECS_PER_MIN) % SECS_PER_MIN;
  const unsigned long hours               = (secs  % SECS_PER_DAY) / SECS_PER_HOUR;

  char timestamp[20];
  sprintf(timestamp, "%02d:%02d:%02d.%03d ", hours, minutes, seconds, milliseconds);

  _logOutput->print(timestamp);
}