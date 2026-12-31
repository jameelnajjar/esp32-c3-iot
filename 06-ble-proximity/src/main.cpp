// Project 10: BLE pair. PART selects the lab phase (1..5).
// Both boards run this same file. GROUP comes from platformio.ini.
// LED is GPIO 8, active LOW. BOOT is GPIO 9, pressed = LOW.

#include <Arduino.h>
#include <NimBLEDevice.h>

#ifndef PART
#define PART 5
#endif

#ifndef GROUP
#define GROUP 25
#endif

static const int PIN_LED = 8;
static const int PIN_BOOT = 9;

static char serviceUuid[37];
static char findUuid[37];
static char deviceName[8];

static void ledWrite(bool on)
{
  digitalWrite(PIN_LED, on ? LOW : HIGH);
}

static void makeIds()
{
  snprintf(serviceUuid, sizeof serviceUuid,
           "b1e10000-0000-4000-8000-0000000000%02d", GROUP);
  snprintf(findUuid, sizeof findUuid,
           "b1e10001-0000-4000-8000-0000000000%02d", GROUP);
  snprintf(deviceName, sizeof deviceName, "tag%02d", GROUP);
}

// ---------------------------------------------------------------------------
// Part 1: NimBLE_Server example, renamed to this pair's tag.
// ---------------------------------------------------------------------------
#if PART == 1

static NimBLEServer *pServer;

class ServerCallbacks : public NimBLEServerCallbacks
{
  void onConnect(NimBLEServer *pServer, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("Client connected:\n%s", connInfo.toString().c_str());
    pServer->updateConnParams(connInfo.getConnHandle(), 24, 48, 0, 180);
  }

  void onDisconnect(NimBLEServer *pServer, NimBLEConnInfo &connInfo, int reason) override
  {
    Serial.printf("Client disconnected, reason %d - start advertising\n", reason);
    NimBLEDevice::startAdvertising();
  }

  void onMTUChange(uint16_t MTU, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("MTU updated: %u for connection ID: %u\n", MTU, connInfo.getConnHandle());
  }

  uint32_t onPassKeyDisplay() override
  {
    Serial.printf("Server Passkey Display\n");
    return 123456;
  }

  void onConfirmPassKey(NimBLEConnInfo &connInfo, uint32_t passkey) override
  {
    Serial.printf("The passkey YES/NO number: %" PRIu32 "\n", passkey);
    NimBLEDevice::injectConfirmPasskey(connInfo, true);
  }

  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override
  {
    if (!connInfo.isEncrypted())
    {
      NimBLEDevice::getServer()->disconnect(connInfo.getConnHandle());
      Serial.printf("Encrypt connection failed - disconnecting client\n");
      return;
    }
    Serial.printf("Secured connection to: %s\n", connInfo.getAddress().toString().c_str());
  }
} serverCallbacks;

class CharacteristicCallbacks : public NimBLECharacteristicCallbacks
{
  void onRead(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("%s : onRead(), value: %s\n",
                  pCharacteristic->getUUID().toString().c_str(),
                  pCharacteristic->getValue().c_str());
  }

  void onWrite(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("%s : onWrite(), value: %s\n",
                  pCharacteristic->getUUID().toString().c_str(),
                  pCharacteristic->getValue().c_str());
  }

  void onStatus(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &, int code) override
  {
    Serial.printf("Notification/Indication return code: %d, %s\n",
                  code, NimBLEUtils::returnCodeToString(code));
  }

  void onSubscribe(NimBLECharacteristic *pCharacteristic, NimBLEConnInfo &connInfo, uint16_t subValue) override
  {
    std::string str = "Client ID: ";
    str += connInfo.getConnHandle();
    str += " Address: ";
    str += connInfo.getAddress().toString();
    if (subValue == 0)
      str += " Unsubscribed to ";
    else if (subValue == 1)
      str += " Subscribed to notifications for ";
    else if (subValue == 2)
      str += " Subscribed to indications for ";
    else if (subValue == 3)
      str += " Subscribed to notifications and indications for ";
    str += std::string(pCharacteristic->getUUID());
    Serial.printf("%s\n", str.c_str());
  }
} chrCallbacks;

class DescriptorCallbacks : public NimBLEDescriptorCallbacks
{
  void onWrite(NimBLEDescriptor *pDescriptor, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("Descriptor written value: %s\n", pDescriptor->getValue().c_str());
  }

  void onRead(NimBLEDescriptor *pDescriptor, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("%s Descriptor read\n", pDescriptor->getUUID().toString().c_str());
  }
} dscCallbacks;

void setup()
{
  Serial.begin(115200);
  delay(1500);
  makeIds();
  Serial.printf("Starting NimBLE Server as %s\n", deviceName);

  NimBLEDevice::init(deviceName);

  pServer = NimBLEDevice::createServer();
  pServer->setCallbacks(&serverCallbacks, false);

  NimBLEService *pDeadService = pServer->createService("DEAD");
  NimBLECharacteristic *pBeefCharacteristic =
      pDeadService->createCharacteristic("BEEF",
                                         NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE |
                                             NIMBLE_PROPERTY::READ_ENC |
                                             NIMBLE_PROPERTY::WRITE_ENC);

  pBeefCharacteristic->setValue("Burger");
  pBeefCharacteristic->setCallbacks(&chrCallbacks);

  NimBLE2904 *pBeef2904 = pBeefCharacteristic->create2904();
  pBeef2904->setFormat(NimBLE2904::FORMAT_UTF8);
  pBeef2904->setCallbacks(&dscCallbacks);

  NimBLEService *pBaadService = pServer->createService("BAAD");
  NimBLECharacteristic *pFoodCharacteristic =
      pBaadService->createCharacteristic("F00D",
                                         NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::NOTIFY);

  pFoodCharacteristic->setValue("Fries");
  pFoodCharacteristic->setCallbacks(&chrCallbacks);

  NimBLEDescriptor *pC01Ddsc =
      pFoodCharacteristic->createDescriptor("C01D",
                                            NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC,
                                            20);
  pC01Ddsc->setValue("Send it back!");
  pC01Ddsc->setCallbacks(&dscCallbacks);

  NimBLEAdvertising *pAdvertising = NimBLEDevice::getAdvertising();
  pAdvertising->setName(deviceName);
  pAdvertising->addServiceUUID(pDeadService->getUUID());
  pAdvertising->addServiceUUID(pBaadService->getUUID());
  pAdvertising->enableScanResponse(true);
  pAdvertising->start();

  Serial.printf("Advertising started as %s  %s\n",
                deviceName, NimBLEDevice::getAddress().toString().c_str());
}

void loop()
{
  delay(2000);
  if (pServer->getConnectedCount())
  {
    NimBLEService *pSvc = pServer->getServiceByUUID("BAAD");
    if (pSvc)
    {
      NimBLECharacteristic *pChr = pSvc->getCharacteristic("F00D");
      if (pChr)
        pChr->notify();
    }
  }
}

#else

// ---------------------------------------------------------------------------
// Parts 2-5: advertise this pair, find the partner, then connect.
// ---------------------------------------------------------------------------

extern "C" int ble_gap_conn_rssi(uint16_t conn_handle, int8_t *out_rssi);

static const uint32_t SCAN_INTERVAL_MS = 100;
static const uint32_t SCAN_WINDOW_MS = 50;
static const uint32_t CONNECT_TIMEOUT_MS = 5000;
static const uint16_t CONN_MIN_INTERVAL = 24; // 30 ms
static const uint16_t CONN_MAX_INTERVAL = 48; // 60 ms
static const uint16_t CONN_LATENCY = 0;
static const uint16_t CONN_TIMEOUT = 200; // 2000 ms supervision timeout

static const uint32_t RSSI_PERIOD_MS = 200;
static const int RSSI_WINDOW = 8;
static const int RSSI_NEAR_DBM = -40;
static const int RSSI_FAR_DBM = -90;
static const uint32_t BLINK_NEAR_MS = 100;
static const uint32_t BLINK_FAR_MS = 2000;
static const uint32_t ALERT_MS = 10000;
static const uint32_t ALERT_BLINK_MS = 80;
static const uint32_t FIND_MS = 5000;
static const uint32_t FIND_ON_MS = 80;
static const uint32_t FIND_OFF_MS = 80;
static const int FIND_PULSES = 3;
static const uint32_t FIND_GAP_MS = 350;

enum Role
{
  ROLE_NONE,
  ROLE_CLIENT,
  ROLE_SERVER
};

enum LedMode
{
  LED_IDLE,
  LED_SOLID,
  LED_RSSI,
  LED_ALERT,
  LED_FIND
};

static NimBLEServer *server = nullptr;
static NimBLEClient *client = nullptr;
static NimBLECharacteristic *findChr = nullptr;
static NimBLERemoteCharacteristic *remoteFindChr = nullptr;

static NimBLEAddress peerAddress;
static volatile bool wantConnect = false;
static volatile bool connected = false;
static volatile bool needSubscribe = false;
static volatile bool findRequested = false;
static Role role = ROLE_NONE;
static uint16_t serverConnHandle = 0;

static LedMode ledMode = LED_IDLE;
static uint32_t ledTickMs = 0;
static bool ledLit = false;
static uint32_t alertUntilMs = 0;
static uint32_t findUntilMs = 0;
static int findPulseLeft = 0;
static bool findInGap = false;

static int rssiBuf[RSSI_WINDOW];
static int rssiCount = 0;
static int rssiIndex = 0;
static int rssiSum = 0;
static uint32_t lastRssiMs = 0;
static int lastAvgRssi = 0;

static uint32_t lastPeerPrintMs = 0;
static bool bootWasDown = false;
static uint32_t bootChangeMs = 0;

static bool isSelf(const NimBLEAddress &addr)
{
  return addr == NimBLEDevice::getAddress();
}

static bool iAmClientFor(const NimBLEAddress &peer)
{
  // Same rule on both boards: the lower public address opens the connection.
  return NimBLEDevice::getAddress().toString() < peer.toString();
}

static void startSearch()
{
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  if (!adv->isAdvertising())
    adv->start();

  NimBLEScan *scan = NimBLEDevice::getScan();
  if (!scan->isScanning())
    scan->start(0, false, true);
}

static void stopSearch()
{
  NimBLEDevice::getScan()->stop();
  NimBLEDevice::getAdvertising()->stop();
}

static void setLedMode(LedMode mode)
{
  ledMode = mode;
  ledTickMs = millis();
  if (mode == LED_IDLE)
  {
    ledLit = false;
    ledWrite(false);
  }
  else if (mode == LED_SOLID)
  {
    ledLit = true;
    ledWrite(true);
  }
}

static void beginAlert()
{
#if PART >= 4
  Serial.printf("ALERT: link lost, fast blink for %lu ms\n", (unsigned long)ALERT_MS);
  alertUntilMs = millis() + ALERT_MS;
  setLedMode(LED_ALERT);
  ledLit = true;
  ledWrite(true);
#else
  setLedMode(LED_IDLE);
#endif
}

static void beginFind()
{
#if PART >= 5
  Serial.println("FIND: partner asked, playing find pattern");
  findUntilMs = millis() + FIND_MS;
  findPulseLeft = FIND_PULSES;
  findInGap = false;
  setLedMode(LED_FIND);
  ledLit = true;
  ledWrite(true);
#endif
}

static uint32_t rssiBlinkPeriodMs(int avg)
{
  if (avg >= RSSI_NEAR_DBM)
    return BLINK_NEAR_MS;
  if (avg <= RSSI_FAR_DBM)
    return BLINK_FAR_MS;
  float t = float(RSSI_NEAR_DBM - avg) / float(RSSI_NEAR_DBM - RSSI_FAR_DBM);
  return BLINK_NEAR_MS + (uint32_t)(t * (BLINK_FAR_MS - BLINK_NEAR_MS));
}

static void updateLed()
{
  uint32_t now = millis();

  if (ledMode == LED_FIND)
  {
    if ((int32_t)(now - findUntilMs) >= 0)
    {
      if (connected)
      {
#if PART >= 4
        setLedMode(LED_RSSI);
#else
        setLedMode(LED_SOLID);
#endif
      }
      else
        setLedMode(LED_IDLE);
      return;
    }

    uint32_t step = ledLit ? FIND_ON_MS : (findInGap ? FIND_GAP_MS : FIND_OFF_MS);
    if (now - ledTickMs >= step)
    {
      ledTickMs = now;
      if (ledLit)
      {
        ledLit = false;
        ledWrite(false);
        findPulseLeft--;
        findInGap = (findPulseLeft <= 0);
        if (findPulseLeft <= 0)
          findPulseLeft = FIND_PULSES;
      }
      else
      {
        ledLit = true;
        ledWrite(true);
        findInGap = false;
      }
    }
    return;
  }

  if (ledMode == LED_ALERT)
  {
    if ((int32_t)(now - alertUntilMs) >= 0)
    {
      Serial.println("ALERT done, searching again");
      setLedMode(LED_IDLE);
      startSearch();
      return;
    }
    if (now - ledTickMs >= ALERT_BLINK_MS)
    {
      ledTickMs = now;
      ledLit = !ledLit;
      ledWrite(ledLit);
    }
    return;
  }

  if (ledMode == LED_RSSI)
  {
    uint32_t period = rssiBlinkPeriodMs(lastAvgRssi != 0 ? lastAvgRssi : RSSI_FAR_DBM);
    uint32_t half = period / 2;
    if (half < 20)
      half = 20;
    if (now - ledTickMs >= half)
    {
      ledTickMs = now;
      ledLit = !ledLit;
      ledWrite(ledLit);
    }
  }
}

static int readConnRssi()
{
  if (role == ROLE_CLIENT && client && client->isConnected())
    return client->getRssi();

  if (role == ROLE_SERVER && connected)
  {
    int8_t rssi = 0;
    if (ble_gap_conn_rssi(serverConnHandle, &rssi) == 0)
      return rssi;
  }
  return 0;
}

static void resetRssiFilter()
{
  rssiCount = 0;
  rssiIndex = 0;
  rssiSum = 0;
  lastAvgRssi = 0;
}

static void sampleRssi()
{
#if PART >= 4
  if (!connected)
    return;
  uint32_t now = millis();
  if (now - lastRssiMs < RSSI_PERIOD_MS)
    return;
  lastRssiMs = now;

  int raw = readConnRssi();
  if (raw == 0)
    return;

  if (rssiCount == RSSI_WINDOW)
    rssiSum -= rssiBuf[rssiIndex];
  else
    rssiCount++;
  rssiBuf[rssiIndex] = raw;
  rssiSum += raw;
  rssiIndex = (rssiIndex + 1) % RSSI_WINDOW;

  lastAvgRssi = rssiSum / rssiCount;
  Serial.printf("RSSI raw %d dBm  avg %d dBm  blink %lu ms\n",
                raw, lastAvgRssi,
                (unsigned long)rssiBlinkPeriodMs(lastAvgRssi));
#endif
}

static void sendFind()
{
#if PART >= 5
  if (!connected)
  {
    Serial.println("FIND ignored: not connected");
    return;
  }

  if (role == ROLE_SERVER && findChr)
  {
    findChr->setValue("find");
    findChr->notify();
    Serial.println("FIND: notified partner");
  }
  else if (role == ROLE_CLIENT && remoteFindChr && remoteFindChr->canWrite())
  {
    if (remoteFindChr->writeValue("find", 0, true))
      Serial.println("FIND: wrote find to partner");
    else
      Serial.println("FIND: write failed");
  }
  else
    Serial.println("FIND: partner characteristic not ready");
#endif
}

static void pollBoot()
{
#if PART >= 5
  bool down = digitalRead(PIN_BOOT) == LOW;
  uint32_t now = millis();
  if (down != bootWasDown && now - bootChangeMs > 40)
  {
    bootChangeMs = now;
    bootWasDown = down;
    if (down)
    {
      Serial.println("BOOT pressed");
      sendFind();
    }
  }
#endif
}

static void notifyCB(NimBLERemoteCharacteristic *chr, uint8_t *data, size_t length, bool isNotify)
{
  Serial.printf("FIND notify from %s, %u bytes\n",
                chr->getClient()->getPeerAddress().toString().c_str(),
                (unsigned)length);
  findRequested = true;
}

static bool subscribeToPartner()
{
#if PART >= 5
  if (!client || !client->isConnected())
    return false;

  NimBLERemoteService *svc = client->getService(serviceUuid);
  if (!svc)
  {
    Serial.println("partner service not found");
    return false;
  }
  remoteFindChr = svc->getCharacteristic(findUuid);
  if (!remoteFindChr)
  {
    Serial.println("partner find characteristic not found");
    return false;
  }
  if (remoteFindChr->canNotify())
  {
    if (!remoteFindChr->subscribe(true, notifyCB))
    {
      Serial.println("subscribe failed");
      return false;
    }
    Serial.println("subscribed to partner find characteristic");
  }
  return true;
#else
  return true;
#endif
}

class ServerCallbacks : public NimBLEServerCallbacks
{
  void onConnect(NimBLEServer *srv, NimBLEConnInfo &connInfo) override
  {
    serverConnHandle = connInfo.getConnHandle();
    role = ROLE_SERVER;
    connected = true;
    wantConnect = false;
    Serial.printf("connected as server  peer %s\n",
                  connInfo.getAddress().toString().c_str());
    if (client && client->isConnected())
    {
      Serial.println("race: dropping extra client connection");
      client->disconnect();
    }
    stopSearch();
    resetRssiFilter();
#if PART >= 4
    setLedMode(LED_RSSI);
#else
    setLedMode(LED_SOLID);
#endif
  }

  void onDisconnect(NimBLEServer *srv, NimBLEConnInfo &connInfo, int reason) override
  {
    Serial.printf("disconnected as server  peer %s  reason %d\n",
                  connInfo.getAddress().toString().c_str(), reason);
    connected = false;
    role = ROLE_NONE;
    remoteFindChr = nullptr;
    beginAlert();
#if PART < 4
    startSearch();
#endif
  }
} serverCallbacks;

class ClientCallbacks : public NimBLEClientCallbacks
{
  void onConnect(NimBLEClient *cli) override
  {
    role = ROLE_CLIENT;
    connected = true;
    Serial.printf("connected as client  peer %s\n",
                  cli->getPeerAddress().toString().c_str());
    stopSearch();
    resetRssiFilter();
#if PART >= 5
    needSubscribe = true;
#endif
#if PART >= 4
    setLedMode(LED_RSSI);
#else
    setLedMode(LED_SOLID);
#endif
  }

  void onDisconnect(NimBLEClient *cli, int reason) override
  {
    Serial.printf("disconnected as client  peer %s  reason %d\n",
                  cli->getPeerAddress().toString().c_str(), reason);
    connected = false;
    role = ROLE_NONE;
    remoteFindChr = nullptr;
    beginAlert();
#if PART < 4
    startSearch();
#endif
  }
} clientCallbacks;

class FindCallbacks : public NimBLECharacteristicCallbacks
{
  void onWrite(NimBLECharacteristic *chr, NimBLEConnInfo &connInfo) override
  {
    Serial.printf("FIND write from %s: %s\n",
                  connInfo.getAddress().toString().c_str(),
                  chr->getValue().c_str());
    findRequested = true;
  }
} findCallbacks;

class ScanCallbacks : public NimBLEScanCallbacks
{
  void onResult(const NimBLEAdvertisedDevice *dev) override
  {
    if (!dev->isAdvertisingService(NimBLEUUID(serviceUuid)))
      return;
    if (isSelf(dev->getAddress()))
      return;

    uint32_t now = millis();
    if (now - lastPeerPrintMs >= 500)
    {
      lastPeerPrintMs = now;
      std::string peerName = dev->getName();
      Serial.printf("found %s  %s  RSSI %d dBm\n",
                    peerName.empty() ? deviceName : peerName.c_str(),
                    dev->getAddress().toString().c_str(),
                    dev->getRSSI());
    }

#if PART >= 3
    if (connected || wantConnect)
      return;
    peerAddress = dev->getAddress();
    if (iAmClientFor(peerAddress))
      wantConnect = true;
#endif
  }
} scanCallbacks;

static bool connectToPeer()
{
  Serial.printf("connecting to %s\n", peerAddress.toString().c_str());
  NimBLEDevice::getScan()->stop();

  if (!client)
  {
    client = NimBLEDevice::createClient();
    client->setClientCallbacks(&clientCallbacks, false);
    client->setConnectionParams(CONN_MIN_INTERVAL, CONN_MAX_INTERVAL, CONN_LATENCY, CONN_TIMEOUT);
    client->setConnectTimeout(CONNECT_TIMEOUT_MS);
  }

  if (!client->connect(peerAddress))
  {
    Serial.printf("connect failed, error %d\n", client->getLastError());
    return false;
  }
  return true;
}

void setup()
{
  Serial.begin(115200);
  delay(1500);
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  ledWrite(false);
  makeIds();

  NimBLEDevice::init(deviceName);
  Serial.printf("I am %s  %s  service %s  PART %d\n",
                deviceName,
                NimBLEDevice::getAddress().toString().c_str(),
                serviceUuid,
                PART);

  server = NimBLEDevice::createServer();
  server->setCallbacks(&serverCallbacks, false);
  server->advertiseOnDisconnect(false);
  NimBLEService *service = server->createService(serviceUuid);
#if PART >= 5
  findChr = service->createCharacteristic(
      findUuid,
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::NOTIFY);
  findChr->setValue("idle");
  findChr->setCallbacks(&findCallbacks);
#endif
  server->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->setName(deviceName);
  adv->addServiceUUID(serviceUuid);
  adv->enableScanResponse(true);

  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanCallbacks, true);
  scan->setActiveScan(true);
  scan->setInterval(SCAN_INTERVAL_MS);
  scan->setWindow(SCAN_WINDOW_MS);
  scan->setMaxResults(0);

  startSearch();
  Serial.println("advertising and scanning");
}

void loop()
{
  pollBoot();
  updateLed();
  sampleRssi();

  if (findRequested)
  {
    findRequested = false;
    beginFind();
  }

  if (needSubscribe)
  {
    needSubscribe = false;
    if (!subscribeToPartner())
    {
      Serial.println("GATT setup failed, disconnecting");
      if (client)
        client->disconnect();
    }
  }

#if PART >= 3
  if (wantConnect && !connected)
  {
    wantConnect = false;
    if (!connectToPeer())
      startSearch();
  }
#endif

  delay(10);
}

#endif
