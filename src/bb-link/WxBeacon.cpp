#include <ArduinoLog.h>
#include "WxBeacon.h"

#define WX_PREF_NAMESPACE "bb-wx"
#define WX_FIRST_SEND_DELAY_MS 60000UL // a full minute of wind readings first
#define WX_RETRY_MS 15000UL            // when not ready, look again after this long
#define WX_PHONE_QUIET_MS 45000UL      // keep clear of the phone's own beacons: send only this long after its last frame
#define WX_QUIET_RETRY_MS 3000UL       // while waiting for the phone to be quiet, look again after this long
#define WX_MAX_DATA_AGE_MS 30000UL     // do not report from a meter that went quiet
#define WX_SAVE_MIN_INTERVAL_MS 1800000UL // flash is not written more often than every 30 minutes

WxBeacon::WxBeacon(WxMeter *meter, Bridge *bridge) : meter(meter), bridge(bridge)
{
  wxStationInit(&station);
  wxStationInit(&lastSaved);
}

void WxBeacon::init()
{
  loadSaved();
}

void WxBeacon::loadSaved()
{
  WxStation s;
  wxStationInit(&s);
  if (!prefs.begin(WX_PREF_NAMESPACE, true))
  {
    return;
  }
  String call = prefs.getString("call", "");
  String lat = prefs.getString("lat", "");
  String lon = prefs.getString("lon", "");
  if (call.length() > 0 && wxSetCallsign(&s, call.c_str()))
  {
    s.haveCall = true;
  }
  if (lat.length() == 8 && lon.length() == 9)
  {
    strcpy(s.lat, lat.c_str());
    strcpy(s.lon, lon.c_str());
    s.havePos = true;
  }
  if (prefs.isKey("alt"))
  {
    s.altFeet = prefs.getInt("alt", 0);
    s.haveAlt = true;
  }
  prefs.end();

  if (s.haveCall || s.havePos)
  {
    Log.infoln("WX: loaded saved station call=%s pos=%s alt=%s", s.haveCall ? s.call : "-", s.havePos ? "yes" : "no", s.haveAlt ? "yes" : "no");
    bridge->loadWxStation(s);
    lastSaved = s;
  }
}

void WxBeacon::saveIfChanged(uint32_t nowMs)
{
  if (memcmp(&station, &lastSaved, sizeof(station)) == 0)
  {
    return;
  }
  // The first change after boot is saved at once (so a position learned right after power up
  // survives the next reset); after that at most every 30 minutes.
  if (savedThisBoot && nowMs - lastSaveMs < WX_SAVE_MIN_INTERVAL_MS)
  {
    return;
  }
  if (!prefs.begin(WX_PREF_NAMESPACE, false))
  {
    return;
  }
  if (station.haveCall)
  {
    prefs.putString("call", station.call);
  }
  if (station.havePos)
  {
    prefs.putString("lat", station.lat);
    prefs.putString("lon", station.lon);
  }
  if (station.haveAlt)
  {
    prefs.putInt("alt", station.altFeet);
  }
  prefs.end();
  lastSaved = station;
  savedThisBoot = true;
  lastSaveMs = nowMs;
  Log.infoln("WX: station saved to flash");
}

void WxBeacon::skip(uint32_t nowMs, const char *reason)
{
  lastResult = reason;
  if (nowMs - lastSkipLogMs >= 60000UL)
  {
    lastSkipLogMs = nowMs;
    Log.infoln("WX: report waiting: %s", reason);
  }
}

void WxBeacon::perform()
{
  uint32_t nowMs = millis();

  // Feed new meter readings into the averages
  uint32_t count = meter->packetCount();
  if (count != lastPacketCount)
  {
    lastPacketCount = count;
    WxPacket p;
    uint32_t ageMs;
    if (meter->getLatest(&p, &ageMs))
    {
      agg.add(p, nowMs);
      if (!havePacketTime)
      {
        havePacketTime = true;
        nextSendMs = nowMs + WX_FIRST_SEND_DELAY_MS;
      }
    }
  }

  // What we know about the station (callsign from the radio, position from the phone)
  bool changed = false;
  bridge->getWxStation(&station, &changed);
  if (changed)
  {
    Log.infoln("WX: station call=%s pos=%s %s alt=%s", station.haveCall ? station.call : "-",
               station.havePos ? station.lat : "-", station.havePos ? station.lon : "", station.haveAlt ? String(station.altFeet).c_str() : "no");
  }
  saveIfChanged(nowMs);

  if (havePacketTime && (int32_t)(nowMs - nextSendMs) >= 0)
  {
    trySend(nowMs);
  }
}

void WxBeacon::trySend(uint32_t nowMs)
{
  uint32_t ageMs = 0;
  WxPacket p;
  if (!meter->getLatest(&p, &ageMs) || ageMs > WX_MAX_DATA_AGE_MS)
  {
    skip(nowMs, "meter data is old");
    nextSendMs = nowMs + WX_RETRY_MS;
    return;
  }
  if (!station.haveCall)
  {
    skip(nowMs, "callsign not known yet (the radio reports it when the phone connects)");
    nextSendMs = nowMs + WX_RETRY_MS;
    return;
  }
  if (!station.havePos)
  {
    skip(nowMs, "position not known yet (waiting for a position beacon from the phone)");
    nextSendMs = nowMs + WX_RETRY_MS;
    return;
  }

  // The phone's own beacon and ours must not reach the radio together (an aprs.fi report went
  // missing when they arrived within a second of each other). Wait until the phone has been quiet.
  if (bridge->msSincePhoneFrame() < WX_PHONE_QUIET_MS)
  {
    skip(nowMs, "the phone just sent its own beacon");
    nextSendMs = nowMs + WX_QUIET_RETRY_MS;
    return;
  }

  char info[128];
  WxReport report = wxMakeReport(agg, station);
  size_t infoLen = wxFormatInfo(info, sizeof(info), station, report);
  char source[12];
  wxSourceWithSsid(station, source, sizeof(source));
  uint8_t frame[256];
  size_t frameLen = infoLen ? wxBuildKissFrame(frame, sizeof(frame), source, info, infoLen) : 0;
  if (frameLen == 0)
  {
    skip(nowMs, "could not build the packet");
    nextSendMs = nowMs + WX_RETRY_MS;
    return;
  }

  if (!bridge->injectKissFrame(frame, frameLen))
  {
    skip(nowMs, "radio not in KISS mode for the phone, or the link is busy");
    nextSendMs = nowMs + WX_RETRY_MS;
    return;
  }

  sentCount++;
  lastResult = "ok";
  Log.infoln("WX: sent %s>%s:%s", source, WX_APRS_TOCALL, info);
  agg.resetInterval();
  nextSendMs = nowMs + WX_SEND_INTERVAL_MS;
}

void WxBeacon::statusLine(char *out, size_t cap)
{
  uint32_t nowMs = millis();
  long nextS = havePacketTime ? (long)((int32_t)(nextSendMs - nowMs) / 1000) : -1;
  snprintf(out, cap, "call=%s pos=%s alt=%s sent=%u next=%lds last=%s", station.haveCall ? station.call : "-",
           station.havePos ? "yes" : "no", station.haveAlt ? "yes" : "no", (unsigned)sentCount, nextS < 0 ? 0L : nextS, lastResult);
}
