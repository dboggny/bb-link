#pragma once
#ifndef WXBEACON_H
#define WXBEACON_H

#include "Arduino.h"
#include <Preferences.h>

#include "Bridge.h"
#include "WxAprs.h"
#include "WxMeter.h"

/*
  Sends the weather report to the radio's KISS TNC every few minutes, so the radio transmits it
  on the APRS frequency without any app involved.

  Nothing is typed in: the callsign comes from the radio (CS command), and the position and
  altitude from the phone's own APRS beacons as they pass through. What was learned is kept in
  flash, so it survives a power cycle. The radio is only in KISS mode while the phone is
  connected, so reports go out only then; nothing here changes the radio's mode.
*/
class WxBeacon
{
public:
  WxBeacon(WxMeter *meter, Bridge *bridge);
  void init();
  void perform();
  // One short line for the serial monitor, for example "call=K2ABC pos=yes alt=no sent=3 next=212s last=ok"
  void statusLine(char *out, size_t cap);
  // How many weather reports have gone to the radio since boot
  uint32_t sentTotal() const { return sentCount; }

private:
  WxMeter *meter;
  Bridge *bridge;
  Preferences prefs;

  WxAggregator agg;
  WxStation station;
  uint32_t lastPacketCount = 0;
  bool havePacketTime = false;
  uint32_t nextSendMs = 0;
  uint32_t lastSkipLogMs = 0;
  uint32_t sentCount = 0;
  const char *lastResult = "none yet";

  bool savedThisBoot = false;
  uint32_t lastSaveMs = 0;
  WxStation lastSaved;

  void loadSaved();
  void saveIfChanged(uint32_t nowMs);
  void trySend(uint32_t nowMs);
  void skip(uint32_t nowMs, const char *reason);
};

#endif
