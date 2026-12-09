#pragma once
#ifndef BRIDGE_H
#define BRIDGE_H

#include "BluetoothSerial.h"
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include <Preferences.h>
#include <ArduinoQueue.h>

#include "THD7x.h"

// After the phone app connects, ignore the altitude in its beacons for this long (its GPS altitude is wrong at first)
#define WX_IGNORE_ALT_MS 120000UL
// The radio does not answer commands for a moment after it connects: wait this long before the first one,
// and try the TNC mode read this many times, WX_MODE_RETRY_MS apart
#define WX_RADIO_SETTLE_MS 3000UL
#define WX_MODE_READ_TRIES 3
#define WX_MODE_RETRY_MS 2000UL
#include "FiniteStateMachine.h"
#include "KISSInterceptor.h"
#include "WxAprs.h"

#if !defined(CONFIG_BT_ENABLED) || !defined(CONFIG_BLUEDROID_ENABLED)
#error Bluetooth is not enabled! Please run `make menuconfig` to and enable it
#endif

const uint16_t API_VERSION = 0x0100; // Used to check compatibility between adapter and config app
const char PREFERENCES_NAMESPACE[] = "bb-link";

const uint16_t CAP_RIG_CTRL = 0x0010;
const uint16_t CAP_FIRMWARE_VERSION = 0x0800;

DECLARE_STATE(BLEState);
DECLARE_STATE(BTCState);

#define PAIR_MAX_DEVICES 10
#define MAX_BTC_DEVICE_NAME_LEN 248

class Bridge : public BLECharacteristicCallbacks, public BLEServerCallbacks
{
public:
  Bridge(String adapterName);
  bool init();
  void perform();
  bool isReady();
  bool btcConnected();
  bool btcDiscovery();
  bool isTx();
  bool isRx();
  void clearPairedDevices();
  void disconnect();
  void factoryReset();
  BLEServer * getBLEServer();
  String getAdapterName();
  
  // Weather beacon support: sends a ready-made KISS frame to the radio, and shares what was learned
  // about the station (callsign from the radio, position and altitude from the phone's beacons).
  bool injectKissFrame(const uint8_t *data, size_t len);
  bool getWxStation(WxStation *out, bool *changedSinceLastCall);
  void loadWxStation(const WxStation &saved);
  // Milliseconds since the phone last sent a complete frame to the radio (UINT32_MAX if never)
  uint32_t msSincePhoneFrame();

  BluetoothSerial btSerial;

private:
  String adapterName;
  BTScanResults *btDeviceList;
  BLEServer *pBLEServer;

  BLECharacteristic *pTx;
  BLECharacteristic *pRx;
  uint16_t mtuSize = 512;

  THD7x thd7x = THD7x(btSerial);
  vfo_t vfo = vfoUnknown;
  uint32_t previousFrequency = 0;
  tnc_mode_t previousTNCMode = tncUnknown;
  baud_rate_t previousBaudRate = baudRateUnknown;
  baud_rate_t desiredBaudRate = baudRateUnknown;
  vfo_mode_t previousMode = modeUnknown;

  KISSInterceptor kissInterceptor = KISSInterceptor();

  portMUX_TYPE wxMux = portMUX_INITIALIZER_UNLOCKED;
  WxStation wxStation = {};
  WxKissDeframer wxDeframer;
  bool wxStationDirty = false;
  volatile uint32_t wxLastPhoneFrameMs = 0;
  volatile bool wxPhoneFrameSeen = false;
  volatile uint32_t wxIgnoreAltUntilMs = 0;
  uint32_t btcConnectedAtMs = 0;
  void prepareRadioForKISS();
  void wxLearnFromPhone(const uint8_t *data, size_t len);
  void wxSetStation(const WxStation &s);

  BLEState bleDisconnectedState;
  BLEState bleConnectedState;
  FSMT<BLEState> bleStateMachine;
  BTCState btcDisconnectedState;
  BTCState btcConnectedState;
  BTCState btcDiscoveryState;
  FSMT<BTCState> btcStateMachine;
  unsigned int txLingerUntil = 0;
  unsigned int rxLingerUntil = 0;
  unsigned int lastDeviceLookup = 0;

  uint8_t pairedDeviceBtAddr[PAIR_MAX_DEVICES][ESP_BD_ADDR_LEN];
  uint8_t remoteAddress[ESP_BD_ADDR_LEN];
  char remoteName[MAX_BTC_DEVICE_NAME_LEN];
  bool connectToPairedDevice = false;
  bool useRigControl = true;

  Preferences preferences;
  ArduinoQueue<extended_hw_cmd_t> cmdQueue;
  bool processingCmdQueue = false;

  bool initBTC();
  bool initBLE();
  void startAdvertisingBLE();
  void stopAdvertisingBLE();
  void clearAllPendingBTCData();
  void setTxLinger(int linger);
  void setRxLinger(int linger);
  void lookUpLastPairedDevice();
  void processExtendedHardwareCommand(extended_hw_cmd_t *cmd);
  void clearStoredPairedDeviceInfo();
  void clearRemoteDeviceInfo();

  void reply8(uint8_t cmd, uint8_t data);
  void reply16(uint8_t cmd, uint16_t data);
  void reply(uint8_t cmd, uint8_t *data, size_t size);
  void reply(uint8_t *response, size_t size);

  void onRead(BLECharacteristic *pCharacteristic);
  void onWrite(BLECharacteristic *pCharacteristic);

  void onBTConfirmRequestCallback(uint32_t numVal);
  void onBTAuthCompleteCallback(bool success);

  void onMtuChanged(BLEServer *pServer, esp_ble_gatts_cb_param_t *param);
  void onConnect(BLEServer *pServer, esp_ble_gatts_cb_param_t *param);
  void onDisconnect(BLEServer *pServer);  

  void bleDisconnectedEnter();
  void bleDisconnectedUpdate();
  void bleDisconnectedExit();
  void bleConnectedEnter();
  void bleConnectedUpdate();
  void bleConnectedExit();

  void btcDisconnectedEnter();
  void btcDisconnectedUpdate();
  void btcDisconnectedExit();
  void btcConnectedEnter();
  void btcConnectedUpdate();
  void btcConnectedExit();  
  void btcDiscoveryEnter();
  void btcDiscoveryUpdate();
  void btcDiscoveryExit();
};

#endif