#pragma once
#ifndef WXMETER_H
#define WXMETER_H

#include "Arduino.h"
#include <BLEDevice.h>

#include "WxPacket.h"

// Set to 0 to build the stock B.B. Link firmware without the weather meter reader.
#define WX_METER_ENABLED 1

enum wx_meter_state_t : uint8_t
{
  wxIdle = 0,       // Not connected, waiting for the next attempt
  wxConnecting = 1, // Scan or connect task is running
  wxConnected = 2   // Subscribed to the meter's data
};

/*
  BLE client that connects to a WeatherFlow WEATHERmeter and keeps its latest reading.

  Never blocks the main loop: scanning and connecting run in their own task, and
  perform() only decides when to start one. It does not touch the radio or phone
  links in any way.
*/
class WxMeter : public BLEClientCallbacks
{
public:
  void init();
  void perform();
  bool isConnected();
  bool getLatest(WxPacket *out, uint32_t *ageMs);
  uint32_t packetCount();
  // Called by the main loop while the radio and the phone are both connected. The first meter
  // scan waits for this (see perform()).
  void linksAreUp() { linksUp = true; }

  // Used by the connect task and the BLE callbacks
  void connectTask();
  void onNotify(uint8_t *data, size_t len);
  void onConnect(BLEClient *pClient) override;
  void onDisconnect(BLEClient *pClient) override;

private:
  volatile wx_meter_state_t state = wxIdle;
  uint32_t nextAttemptMs = 0;
  volatile bool linksUp = false;
  bool released = false;
  uint32_t initMs = 0;

  BLEClient *client = nullptr;
  bool haveAddress = false;
  esp_bd_addr_t address;
  esp_ble_addr_type_t addressType = BLE_ADDR_TYPE_PUBLIC;

  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  WxPacket latest;
  bool havePacket = false;
  volatile uint32_t lastPacketMs = 0;
  volatile uint32_t packets = 0;

  bool scanForMeter();
  bool connectAndSubscribe();
  void scheduleRetry();
};

#endif
