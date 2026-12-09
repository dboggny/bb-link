#include <ArduinoLog.h>
#include <string.h>
#include "WxMeter.h"

#define WX_SERVICE_UUID "961f0001-d2d6-43e3-a417-3bb8217e0e01"
#define WX_DATA_UUID "961f0005-d2d6-43e3-a417-3bb8217e0e01"
#define WX_NAME_PREFIX "WFANO"       // Meter advertises as "WFANO-02 305"
#define WX_FIRST_ATTEMPT_DELAY 5000  // After the radio and phone links are up, wait this long before the first scan
#define WX_LINKS_WAIT_MS 120000      // Scan anyway if the radio and phone are still not both up after this long
#define WX_RETRY_INTERVAL 15000      // Wait between connection attempts
#define WX_SCAN_SECONDS 6            // Length of one scan
#define WX_TASK_STACK 8192

static WxMeter *activeMeter = nullptr;

/*
  Looks for the meter in the scan results and remembers its address.
  Kept in static storage so it is still valid if the BLE library calls back late.
*/
class WxScanCallbacks : public BLEAdvertisedDeviceCallbacks
{
public:
  bool found = false;
  esp_bd_addr_t addr;
  esp_ble_addr_type_t addrType = BLE_ADDR_TYPE_PUBLIC;

  void onResult(BLEAdvertisedDevice advertisedDevice) override
  {
    if (found || !advertisedDevice.haveName())
    {
      return;
    }

    std::string name = advertisedDevice.getName();
    if (name.compare(0, strlen(WX_NAME_PREFIX), WX_NAME_PREFIX) != 0)
    {
      return;
    }

    memcpy(addr, advertisedDevice.getAddress().getNative(), ESP_BD_ADDR_LEN);
    addrType = advertisedDevice.getAddressType();
    found = true;
    Log.infoln("WX: found meter \"%s\"", name.c_str());
    BLEDevice::getScan()->stop();
  }
};

static WxScanCallbacks scanCallbacks;

static void notifyTrampoline(BLERemoteCharacteristic *characteristic, uint8_t *data, size_t length, bool isNotify)
{
  if (activeMeter != nullptr)
  {
    activeMeter->onNotify(data, length);
  }
}

static void connectTaskTrampoline(void *param)
{
  ((WxMeter *)param)->connectTask();
  vTaskDelete(NULL);
}

void WxMeter::init()
{
  Log.traceln("WX: init");
  activeMeter = this;
  state = wxIdle;
  released = false;
  initMs = millis();
  nextAttemptMs = initMs + WX_FIRST_ATTEMPT_DELAY;
}

void WxMeter::perform()
{
  if (state == wxConnected)
  {
    // The disconnect callback normally catches this, this is only a safety net
    if (client == nullptr || !client->isConnected())
    {
      Log.warningln("WX: lost connection to meter");
      scheduleRetry();
    }
    return;
  }

  // Start order: radio, then phone, then the meter. The first scan waits until the main loop
  // reports both links up (linksAreUp), or gives up waiting after WX_LINKS_WAIT_MS. Once
  // released, later retries do not depend on the radio or phone.
  if (!released)
  {
    if (linksUp)
    {
      released = true;
      nextAttemptMs = millis() + WX_FIRST_ATTEMPT_DELAY;
      Log.infoln("WX: radio and phone are up, looking for the meter");
    }
    else if (millis() - initMs >= WX_LINKS_WAIT_MS)
    {
      released = true;
      Log.warningln("WX: radio and phone not both up after %u s, looking for the meter anyway", (unsigned)(WX_LINKS_WAIT_MS / 1000));
    }
    else
    {
      return;
    }
  }

  if (state != wxIdle || (int32_t)(millis() - nextAttemptMs) < 0)
  {
    return;
  }

  state = wxConnecting;
  if (xTaskCreate(connectTaskTrampoline, "wxConnect", WX_TASK_STACK, this, 1, NULL) != pdPASS)
  {
    Log.errorln("WX: could not start connect task");
    scheduleRetry();
  }
}

bool WxMeter::isConnected()
{
  return state == wxConnected;
}

bool WxMeter::getLatest(WxPacket *out, uint32_t *ageMs)
{
  bool ok = false;
  portENTER_CRITICAL(&mux);
  if (havePacket)
  {
    *out = latest;
    *ageMs = millis() - lastPacketMs;
    ok = true;
  }
  portEXIT_CRITICAL(&mux);
  return ok;
}

uint32_t WxMeter::packetCount()
{
  return packets;
}

void WxMeter::scheduleRetry()
{
  nextAttemptMs = millis() + WX_RETRY_INTERVAL;
  state = wxIdle;
}

void WxMeter::connectTask()
{
  bool ok = false;

  if (!haveAddress)
  {
    haveAddress = scanForMeter();
  }

  if (haveAddress)
  {
    ok = connectAndSubscribe();
  }

  if (!ok)
  {
    scheduleRetry();
  }
}

bool WxMeter::scanForMeter()
{
  Log.infoln("WX: scanning for meter");

  scanCallbacks.found = false;

  BLEScan *scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&scanCallbacks);
  scan->setActiveScan(true); // The meter name may only be in the scan response
  scan->setInterval(100);    // ms
  scan->setWindow(30);       // ms, about 30% duty to go easy on the Bluetooth Classic link
  scan->start(WX_SCAN_SECONDS, false); // Blocks this task until time is up or the meter is found
  scan->clearResults();

  if (!scanCallbacks.found)
  {
    Log.infoln("WX: meter not found");
    return false;
  }

  memcpy(address, scanCallbacks.addr, ESP_BD_ADDR_LEN);
  addressType = scanCallbacks.addrType;
  return true;
}

bool WxMeter::connectAndSubscribe()
{
  if (client == nullptr)
  {
    client = BLEDevice::createClient();
    client->setClientCallbacks(this);
  }

  Log.infoln("WX: connecting to meter %s", BLEAddress(address).toString().c_str());
  if (!client->connect(BLEAddress(address), addressType))
  {
    Log.warningln("WX: connect failed");
    return false;
  }

  BLERemoteService *service = client->getService(WX_SERVICE_UUID);
  if (service == nullptr)
  {
    Log.warningln("WX: meter data service not found");
    client->disconnect();
    return false;
  }

  BLERemoteCharacteristic *data = service->getCharacteristic(WX_DATA_UUID);
  if (data == nullptr || !data->canNotify())
  {
    Log.warningln("WX: meter data characteristic not usable");
    client->disconnect();
    return false;
  }

  data->registerForNotify(notifyTrampoline);

  state = wxConnected;
  Log.infoln("WX: subscribed to meter data");
  return true;
}

void WxMeter::onNotify(uint8_t *data, size_t len)
{
  WxPacket packet;
  if (!wxParsePacket(data, len, &packet))
  {
    Log.warningln("WX: unexpected packet length %d", (int)len);
    return;
  }

  portENTER_CRITICAL(&mux);
  latest = packet;
  havePacket = true;
  lastPacketMs = millis();
  portEXIT_CRITICAL(&mux);
  packets++;
}

void WxMeter::onConnect(BLEClient *pClient)
{
  Log.traceln("WX: onConnect");
}

void WxMeter::onDisconnect(BLEClient *pClient)
{
  Log.infoln("WX: meter disconnected");
  if (state == wxConnected)
  {
    scheduleRetry();
  }
}
