// Stages 1 to 3: splash, status strip, STOP on the capacitive home pad, BLE connect (user-started,
// bounded), handshake, mode 7 ack, heartbeat and battery readout, and the joystick UI.
//
// BENCH ONLY: controller brick OFF the robot. There is deliberately no drive path in this file:
// the only frames sent are handshake, mode 7 and NEUTRAL. The stick tracks the finger and shows
// numbers, but sends nothing. See docs/UI.md and docs/SAFETY.md.
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <TFT_eSPI.h>
#include <Wire.h>
#include <TouchDrvCSTXXX.hpp>
#include <esp_task_wdt.h>
#include <math.h>
#include "protocol.h"
#include "version.h"

// ---- hardware -------------------------------------------------------------
static const int PIN_POWER_ON = 15;
static const int TOUCH_SCL = 17, TOUCH_SDA = 18, TOUCH_IRQ = 16, TOUCH_RST = 21;
static const int HOME_PAD_MIN_TY = 340;  // verified: pad reports ty=360

// ---- timing ---------------------------------------------------------------
static const uint32_t WDT_S = 20;              // task watchdog, seconds
static const uint32_t SCAN_MS = 5000;
static const uint32_t CONNECT_TIMEOUT_MS = 6000;
static const uint32_t HELLO_WAIT_MS = 2000;
static const uint32_t PRE_MODE_WAIT_MS = 3000;  // docs: wait about 3 s after handshake
static const uint32_t ACK_WAIT_MS = 2000;
static const uint32_t HEARTBEAT_LIMIT_MS = 3000;  // SAFETY rule 7; robot pauses heartbeats ~1.7 s around battery frames
static const uint32_t BACKOFF_MIN_MS = 1000, BACKOFF_MAX_MS = 15000;
static const uint32_t STOP_DEBOUNCE_MS = 300;

static NimBLEUUID NUS_SVC("6e400001-b5a3-f393-e0a9-e50e24dcca9e");
static NimBLEUUID NUS_RX("6e400002-b5a3-f393-e0a9-e50e24dcca9e");  // we write
static NimBLEUUID NUS_TX("6e400003-b5a3-f393-e0a9-e50e24dcca9e");  // robot notifies

// ---- state shared between the BLE task and the UI loop --------------------
// No automatic endless reconnect: every connect is started by a touch, makes at most
// MAX_ATTEMPTS tries, then stops in L_FAILED (never reached READY) or L_LOST (was READY).
enum LinkState_t : uint8_t { L_IDLE, L_SCAN, L_CONNECT, L_HANDSHAKE, L_WAIT_MODE, L_MODE7, L_READY, L_BACKOFF, L_FAILED, L_LOST };
static const uint8_t MAX_ATTEMPTS = 3;
static volatile LinkState_t     linkState = L_IDLE;
static volatile bool     connectRequested = false;
static volatile uint32_t lastBatMs = 0;
static volatile uint32_t lastHbMs = 0;       // millis() of last heartbeat, 0 = none yet
static volatile uint32_t batteryMv = 0;      // 0 = not received
static volatile int16_t  helloVol = -1;
static volatile int16_t  ackedMode = -1;
static volatile bool     helloSeen = false;
static volatile bool     stopRequested = false;
static volatile bool     stopped = false;    // UI state: stopped, needs re-arm
#ifdef DRIVE_ENABLED
// Drive build only (env "drive"). The UI publishes the stick as track percents; the gate in the BLE
// task is the ONLY code that turns them into drive frames. Packed so L and R update together.
#ifndef DRIVE_CAP_PCT
#error "DRIVE_ENABLED needs DRIVE_CAP_PCT (the boot cap for this build, in percent; it must be one of the cap steps)"
#endif
static const uint32_t DRIVE_PERIOD_MS = 200;      // 5 Hz while held (docs: 4 to 7 Hz)
static const uint32_t DRIVE_STALE_MS = 400;       // UI stick data older than this means NEUTRAL
static const uint32_t DRIVE_HOLD_LIMIT_MS = 10000;  // continuous hold limit; lift and re-touch to continue
static volatile uint32_t driveCmd = 0;            // bit 0 held, bits 8..15 L+128, bits 16..23 R+128
static volatile uint32_t driveCmdMs = 0;          // millis() when the UI last published
static volatile bool     holdLimitHit = false;    // UI shows LIFT until the finger is lifted
static volatile bool     driveSending = false;    // UI shows LIVE only while armed; this shows frames flowing
// Stage 5: the cap is a runtime value, always one of mibot::CAP_STEPS. Boots at DRIVE_CAP_PCT (or
// the default if that is not a step) and is NOT remembered across resets. Only the UI changes it, never while the stick is held.
static volatile int      driveCapPct = DRIVE_CAP_PCT;
#endif
static volatile uint32_t retryCount = 0;
static volatile uint32_t backoffMs = BACKOFF_MIN_MS;

static NimBLERemoteCharacteristic *rxChr = nullptr;

static void hexdump(const char *tag, const uint8_t *d, size_t n) {
  Serial.printf("[%lu] %s", (unsigned long)millis(), tag);
  for (size_t i = 0; i < n; i++) Serial.printf(" %02x", d[i]);
  Serial.println();
}

// ---- BLE ------------------------------------------------------------------
static void onNotify(NimBLERemoteCharacteristic *, uint8_t *d, size_t len, bool) {
  hexdump("rx ", d, len);
  if (!mibot::verify(d, len)) { Serial.println("rx bad frame (header/xor/len), ignored"); return; }
  if (mibot::isHeartbeat(d))        { lastHbMs = millis(); }
  else if (mibot::isBattery(d))     { batteryMv = mibot::batteryMv(d); lastBatMs = millis(); }
  else if (mibot::isHelloVolume(d)) { helloVol = mibot::helloVolume(d); helloSeen = true; }
  else if (mibot::isModeAck(d))     { ackedMode = d[4]; }
}

static bool sendFrame(const uint8_t *f, const char *tag) {
  if (!rxChr) return false;
  hexdump(tag, f, mibot::LEN);
  return rxChr->writeValue(f, mibot::LEN, false);
}

// NEUTRAL 4 times about 150 ms apart (SAFETY rules 1 and 7). Best effort.
static void sendNeutral(NimBLEClient *c) {
  uint8_t f[mibot::LEN];
  mibot::neutral(f);
  for (int i = 0; i < 4; i++) {
    if (c && c->isConnected()) sendFrame(f, "tx NEUTRAL");
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(150));
  }
}

// Waits for cond() up to ms. Returns false on timeout or link loss.
template <typename F> static bool waitFor(NimBLEClient *c, uint32_t ms, F cond) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    esp_task_wdt_reset();
    if (!c->isConnected()) return false;
    if (cond()) return true;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  return cond();
}

static const NimBLEAdvertisedDevice *findMibot() {
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  scan->setInterval(100);
  scan->setWindow(99);
  NimBLEScanResults res = scan->getResults(SCAN_MS, false);
  Serial.printf("scan: %d devices\n", res.getCount());
  for (int i = 0; i < res.getCount(); i++) {
    const NimBLEAdvertisedDevice *d = res.getDevice(i);
    if (d->getName() == "Mibot" || d->isAdvertisingService(NUS_SVC)) return d;
  }
  return nullptr;
}

// One connect + session attempt. Returns true if the session reached READY
// (so its end was a link loss, not a failed attempt).
static bool session() {
  bool reachedReady = false;
  linkState = L_SCAN;
  const NimBLEAdvertisedDevice *dev = findMibot();
  if (!dev) { Serial.println("scan: Mibot not found"); return false; }

  linkState = L_CONNECT;
  NimBLEClient *c = NimBLEDevice::createClient();
  c->setConnectTimeout(CONNECT_TIMEOUT_MS);
  c->setConnectionParams(16, 60, 0, 400);  // 20..75 ms, latency 0, 4 s timeout
  lastHbMs = 0; batteryMv = 0; helloVol = -1; ackedMode = -1; helloSeen = false;
  rxChr = nullptr;

  bool ok = c->connect(dev);
  esp_task_wdt_reset();
  if (!ok) { Serial.println("connect failed"); NimBLEDevice::deleteClient(c); return false; }
  {
    NimBLEConnInfo ci = c->getConnInfo();
    Serial.printf("[%lu] connected: mtu=%u interval=%.2f ms latency=%u timeout=%u ms\n",
                  (unsigned long)millis(), (unsigned)c->getMTU(), ci.getConnInterval() * 1.25f,
                  (unsigned)ci.getConnLatency(), (unsigned)ci.getConnTimeout() * 10u);
  }

  NimBLERemoteService *svc = c->getService(NUS_SVC);
  NimBLERemoteCharacteristic *tx = svc ? svc->getCharacteristic(NUS_TX) : nullptr;
  rxChr = svc ? svc->getCharacteristic(NUS_RX) : nullptr;
  if (!tx || !rxChr || !tx->subscribe(true, onNotify)) {
    Serial.println("NUS characteristics/subscribe failed");
    c->disconnect(); NimBLEDevice::deleteClient(c); rxChr = nullptr; return false;
  }

  // Handshake, then wait for the hello burst.
  linkState = L_HANDSHAKE;
  uint8_t f[mibot::LEN];
  mibot::handshake(f);
  sendFrame(f, "tx handshake");
  if (!waitFor(c, HELLO_WAIT_MS, [] { return helloSeen; })) Serial.println("no hello volume frame (continuing)");

  // About 3 s pause, then mode 7.
  linkState = L_WAIT_MODE;
  waitFor(c, PRE_MODE_WAIT_MS, [] { return false; });
  bool acked = false;
  for (int attempt = 0; attempt < 2 && c->isConnected() && !acked; attempt++) {
    linkState = L_MODE7;
    mibot::setMode(f, 0x07);
    sendFrame(f, "tx mode7");
    acked = waitFor(c, ACK_WAIT_MS, [] { return ackedMode == 0x07; });
  }
  if (!acked) {
    Serial.println("mode 7 not acknowledged");
  } else {
    // The robot keeps its last drive command across a dropped link, a reconnect, the handshake and
    // mode 7 (verified on the bench). So every connect ends with NEUTRAL before the stick can arm.
    Serial.printf("[%lu] mode 7 acked: sending NEUTRAL before arming\n", (unsigned long)millis());
    sendNeutral(c);
    linkState = L_READY;
    reachedReady = true;
    uint32_t readySince = millis();
#ifdef DRIVE_ENABLED
    uint32_t holdStart = 0, lastDriveMs = 0;
    bool wasDriving = false;
#endif
    while (c->isConnected()) {
      esp_task_wdt_reset();
      if (stopRequested) {
        stopRequested = false;
#ifdef DRIVE_ENABLED
        wasDriving = false; driveSending = false;
#endif
        sendNeutral(c);
      }
#ifdef DRIVE_ENABLED
      {
        // The drive gate. Every drive frame in this firmware is built here, capped at the current cap step by
        // mibot::drive (and at 40 % by default). Anything other than a fresh, held, armed stick is NEUTRAL.
        uint32_t cmd = driveCmd, now = millis();
        bool held = cmd & 1;
        bool fresh = (now - driveCmdMs) < DRIVE_STALE_MS;
        bool want = held && fresh && !stopped && !holdLimitHit;
        if (!held) holdLimitHit = false;  // a lifted finger clears the hold limit
        if (want) {
          if (!wasDriving) { wasDriving = true; holdStart = now; lastDriveMs = 0; }
          if (now - holdStart > DRIVE_HOLD_LIMIT_MS) {
            Serial.printf("[%lu] hold limit reached: NEUTRAL, lift and re-touch to continue\n", (unsigned long)now);
            holdLimitHit = true; wasDriving = false; driveSending = false;
            sendNeutral(c);
          } else if (lastDriveMs == 0 || now - lastDriveMs >= DRIVE_PERIOD_MS) {
            int l = (int)((cmd >> 8) & 0xFF) - 128, r = (int)((cmd >> 16) & 0xFF) - 128;
            uint8_t df[mibot::LEN];
            int cap = driveCapPct;
            if (!mibot::isCapStep(cap)) cap = mibot::CAP_STEPS[0];  // never trust the UI value: fall to the lowest step
            mibot::drive(df, l, r, cap);
            sendFrame(df, "tx drive");
            lastDriveMs = now; driveSending = true;
          }
        } else if (wasDriving) {
          wasDriving = false; driveSending = false;
          Serial.printf("[%lu] drive ended (%s): NEUTRAL\n", (unsigned long)now,
                        !held ? "released" : (!fresh ? "stale UI data" : (stopped ? "stopped" : "hold limit")));
          sendNeutral(c);
        }
      }
#endif
      uint32_t hb = lastHbMs;
      uint32_t age = hb ? millis() - hb : millis() - readySince;
      if (age > HEARTBEAT_LIMIT_MS) {
        uint32_t now = millis();
        Serial.printf("[%lu] heartbeat lost: %lu ms since last heartbeat, %lu ms since last battery frame\n",
                      (unsigned long)now, (unsigned long)age, (unsigned long)(lastBatMs ? now - lastBatMs : 0));
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!c->isConnected()) Serial.printf("[%lu] link dropped by peer\n", (unsigned long)millis());
  }
  sendNeutral(c);  // safe even if the link is already gone (it checks)
  if (c->isConnected()) c->disconnect();
  vTaskDelay(pdMS_TO_TICKS(200));
  NimBLEDevice::deleteClient(c);
  rxChr = nullptr;
  Serial.println("session ended");
  return reachedReady;
}

// Idle until a touch asks for a connect. Then up to MAX_ATTEMPTS bounded tries.
// A session that reached READY and then ended is NOT retried automatically.
static void bleTask(void *) {
  esp_task_wdt_add(nullptr);
  bool bleInited = false;  // BLE radio stays off until the first connect request
  for (;;) {
    linkState = L_IDLE;
    while (!connectRequested) { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(50)); }
    connectRequested = false;
    if (!bleInited) {
      Serial.printf("[%lu] BLE init start\n", (unsigned long)millis());
      NimBLEDevice::init("");
      bleInited = true;
      Serial.printf("[%lu] BLE init done\n", (unsigned long)millis());
    }
    retryCount = 0;
    backoffMs = BACKOFF_MIN_MS;
    LinkState_t endState = L_FAILED;
    for (uint8_t attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
      Serial.printf("[%lu] connect attempt %u/%u\n", (unsigned long)millis(), attempt, MAX_ATTEMPTS);
      if (session()) { endState = L_LOST; break; }
      if (attempt == MAX_ATTEMPTS) break;
      retryCount++;
      linkState = L_BACKOFF;
      uint32_t t0 = millis();
      while (millis() - t0 < backoffMs) { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(50)); }
      backoffMs = min(backoffMs * 2, BACKOFF_MAX_MS);
    }
    Serial.printf("[%lu] giving up: %s. Touch the screen to try again.\n", (unsigned long)millis(),
                  endState == L_LOST ? "link lost after READY" : "could not connect");
    linkState = endState;
    // Wait for the UI to see the end state before accepting a new request.
    uint32_t t0 = millis();
    while (millis() - t0 < 500) { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(50)); }
    connectRequested = false;
    while (linkState == endState && !connectRequested) { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(50)); }
  }
}

// ---- UI -------------------------------------------------------------------
static TFT_eSPI tft;
static TFT_eSprite stickSpr = TFT_eSprite(&tft);
static TouchDrvCSTXXX touch;
static bool touchOk = false;
static int16_t tx[5], ty[5];
static uint32_t lastStopMs = 0;

// Stick geometry (landscape 320 x 170) and policy.
static const int STICK_CX = 160, STICK_CY = 100, STICK_R = 48;
static const int SPR = 104;  // sprite side, centred on the stick
static const int SPR_X = STICK_CX - SPR / 2, SPR_Y = STICK_CY - SPR / 2;
static const float DEADZONE = 0.12f;
#ifdef DRIVE_ENABLED
static int uiCap() { return driveCapPct; }  // the current cap step, also the stick's full scale
#define SENT_NOTE "DRIVE build: see tx drive lines"
#define STATE_HELD_IDLE (stickHeld ? "DRIVE" : "LIVE")
static bool uiHoldLimit() { return holdLimitHit; }
#else
static int uiCap() { return 30; }  // fixed in the stage1 build (it sends nothing)
#define SENT_NOTE "nothing sent"
#define STATE_HELD_IDLE (stickHeld ? "HELD" : "READY")
static bool uiHoldLimit() { return false; }
#endif
static const uint16_t GREY = 0x7BEF;

// Stage 3: the stick tracks the finger and shows numbers, but NOTHING is sent.
static bool stickHeld = false;
static float knobDx = 0, knobDy = 0;  // px from centre, clamped to the ring
static float stickX = 0, stickY = 0;  // -1..1 after dead zone, y up

static bool stickArmed() { return linkState == L_READY && !stopped; }
static bool needsTouchToConnect() {
  return linkState == L_IDLE || linkState == L_FAILED || linkState == L_LOST;
}

#ifdef DRIVE_ENABLED
// Stage 5: cap buttons under the cap value. Lowering is a tap and takes effect at once. Raising is a
// press-and-hold of CAP_RAISE_HOLD_MS that takes ONE step; the finger must lift and press again for
// the next step. Locked while the stick is held. Sliding a finger onto a button does nothing.
static const int BTN_Y = 76, BTN_H = 32, BTN_W = 44, BTN_MINUS_X = 4, BTN_PLUS_X = 52;
static const uint32_t CAP_RAISE_HOLD_MS = 500;
static uint32_t plusHoldStart = 0;  // millis() when a press on + began, 0 = not pressing
static bool plusConsumed = false;   // this press already took its step
static bool inRect(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static bool inMinus(int x, int y) { return inRect(x, y, BTN_MINUS_X, BTN_Y, BTN_W, BTN_H); }
static bool inPlus(int x, int y)  { return inRect(x, y, BTN_PLUS_X, BTN_Y, BTN_W, BTN_H); }
static bool capBtnTouch(int x, int y) { return inMinus(x, y) || inPlus(x, y); }

static void handleCapButtons(bool down, bool edge, int lx, int ly) {
  if (stickHeld) { plusHoldStart = 0; plusConsumed = false; return; }
  bool inM = down && inMinus(lx, ly), inP = down && inPlus(lx, ly);
  if (edge && inM) {
    int c = mibot::capStepDown(driveCapPct);
    if (c != driveCapPct) { driveCapPct = c; Serial.printf("[%lu] cap lowered to %d%%\n", (unsigned long)millis(), c); }
  }
  if (edge && inP) {
    plusHoldStart = millis(); plusConsumed = false;
  } else if (!inP) {
    plusHoldStart = 0; plusConsumed = false;  // lifted or slid off: the next press starts fresh
  } else if (plusHoldStart && !plusConsumed && millis() - plusHoldStart >= CAP_RAISE_HOLD_MS) {
    int c = mibot::capStepUp(driveCapPct);
    if (c != driveCapPct) { driveCapPct = c; Serial.printf("[%lu] cap raised to %d%%\n", (unsigned long)millis(), c); }
    plusConsumed = true;  // needs a release and a new press for the next step
  }
}

static int capBtnKey() {
  int prog = (plusHoldStart && !plusConsumed) ? (int)(min((uint32_t)(millis() - plusHoldStart), CAP_RAISE_HOLD_MS) / 50) + 1 : 0;
  return driveCapPct | (stickHeld ? 1 << 8 : 0) | (prog << 9);
}

static void drawCapButtons() {
  int cap = driveCapPct;
  bool canDown = !stickHeld && cap > mibot::CAP_STEPS[0];
  bool canUp = !stickHeld && cap < mibot::CAP_STEPS[mibot::CAP_STEP_COUNT - 1];
  tft.setTextDatum(MC_DATUM);
  tft.fillRect(BTN_MINUS_X, BTN_Y, BTN_W, BTN_H, TFT_BLACK);
  tft.drawRect(BTN_MINUS_X, BTN_Y, BTN_W, BTN_H, canDown ? TFT_WHITE : GREY);
  tft.setTextColor(canDown ? TFT_WHITE : GREY);  // single colour: transparent background
  tft.drawString("-", BTN_MINUS_X + BTN_W / 2, BTN_Y + BTN_H / 2, 4);
  tft.fillRect(BTN_PLUS_X, BTN_Y, BTN_W, BTN_H, TFT_BLACK);
  if (plusHoldStart && !plusConsumed) {  // hold progress fills the button left to right
    uint32_t held = min((uint32_t)(millis() - plusHoldStart), CAP_RAISE_HOLD_MS);
    tft.fillRect(BTN_PLUS_X + 1, BTN_Y + 1, (int)((BTN_W - 2) * held / CAP_RAISE_HOLD_MS), BTN_H - 2, 0x0410);
  }
  tft.drawRect(BTN_PLUS_X, BTN_Y, BTN_W, BTN_H, canUp ? TFT_WHITE : GREY);
  tft.setTextColor(canUp ? TFT_WHITE : GREY);
  tft.drawString("+", BTN_PLUS_X + BTN_W / 2, BTN_Y + BTN_H / 2, 4);
  tft.setTextDatum(TL_DATUM);
}
#else
static bool capBtnTouch(int, int) { return false; }
#endif

static const char *linkText(LinkState_t l) {
  switch (l) {
    case L_IDLE: return "NOT CONNECTED";
    case L_FAILED: return "LINK FAILED";
    case L_LOST: return "LINK LOST";
    case L_SCAN: return "SCANNING";
    case L_CONNECT: return "CONNECTING";
    case L_HANDSHAKE: return "HANDSHAKE";
    case L_WAIT_MODE: return "WAITING";
    case L_MODE7: return "MODE 7";
    case L_READY: return "LINK OK";
    default: return "RETRY WAIT";
  }
}

static void splash() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("MiRobot Controller", 160, 70, 4);
  tft.setTextColor(TFT_CYAN, TFT_BLACK);
  tft.drawString(FW_VERSION, 160, 108, 4);
#ifdef DRIVE_ENABLED
  char cap[40];
  snprintf(cap, sizeof cap, "DRIVE BUILD  cap %d%%", (int)driveCapPct);
  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  tft.drawString(cap, 160, 146, 2);
#endif
  tft.setTextDatum(TL_DATUM);
}

// Everything except the stick. Redraws the whole screen only when something it shows changes.
// Returns true if it redrew (the stick must then be redrawn too).
static bool drawStatic(bool force) {
  static char last[128] = "";
  uint32_t hb = lastHbMs;
  uint32_t hbAge = hb ? millis() - hb : 0;
  char cur[128];
  snprintf(cur, sizeof cur, "%d|%d|%lu|%d|%d|%d|%d", (int)linkState, (int)stopped, (unsigned long)batteryMv,
           helloVol, (linkState == L_READY) ? (hb ? (hbAge < HEARTBEAT_LIMIT_MS ? 1 : 2) : 0) : 3,
           (int)(retryCount % 1000), uiCap());
  if (!force && strcmp(cur, last) == 0) return false;
  strcpy(last, cur);

  tft.fillScreen(TFT_BLACK);
  // Status strip: text labels, never colour alone.
  tft.fillRect(0, 0, 320, 26, 0x2104);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString(stopped ? "STOPPED" : linkText(linkState), 6, 4, 2);
  char b[24];
  if (batteryMv) snprintf(b, sizeof b, "%lu mV", (unsigned long)batteryMv); else snprintf(b, sizeof b, "-- mV");
  tft.drawString(b, 130, 4, 2);
  const char *h = (linkState != L_READY) ? "HB --" : (hb ? (hbAge < HEARTBEAT_LIMIT_MS ? "HB ok" : "HB LATE") : "HB wait");
  tft.drawString(h, 250, 4, 2);

  // Left column: cap, volume, retries.
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("CAP", 6, 34, 2);
  snprintf(b, sizeof b, "%d%%", uiCap());
  tft.setTextColor(TFT_CYAN, TFT_BLACK);
#ifdef DRIVE_ENABLED
  const int capValY = 46, volY = 112, tryY = 130;  // room for the - and + buttons at y 76 to 108
#else
  const int capValY = 52, volY = 96, tryY = 116;
#endif
  tft.drawString(b, 6, capValY, 4);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  if (helloVol >= 0) { snprintf(b, sizeof b, "VOL %d", helloVol); tft.drawString(b, 6, volY, 2); }
  snprintf(b, sizeof b, "TRY %lu", (unsigned long)retryCount);
  tft.drawString(b, 6, tryY, 2);
#ifdef DRIVE_ENABLED
  drawCapButtons();
#endif

  // Bottom line.
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.drawString(stopped ? "touch to re-arm"
                         : (needsTouchToConnect() ? "touch to connect"
#ifdef DRIVE_ENABLED
                                                  : "stick DRIVES"),
#else
                                                  : "stick sends nothing"),
#endif
                 6, 152, 2);
  tft.drawString("STOP: home pad", 196, 152, 2);
  return true;
}

// The stick ring and knob (in an off-screen sprite, so no flicker) and the right-hand readout.
static void drawStick() {
  bool armed = stickArmed();
  uint16_t ring = armed ? TFT_WHITE : GREY;
  const int c = SPR / 2;
  stickSpr.fillSprite(TFT_BLACK);
  stickSpr.drawFastHLine(c - STICK_R, c, 2 * STICK_R, 0x2104);
  stickSpr.drawFastVLine(c, c - STICK_R, 2 * STICK_R, 0x2104);
  stickSpr.drawCircle(c, c, STICK_R, ring);
  stickSpr.drawCircle(c, c, STICK_R - 1, ring);
  stickSpr.drawCircle(c, c, (int)(DEADZONE * STICK_R), ring);
  int kx = c + (int)knobDx, ky = c + (int)knobDy;
  if (armed) stickSpr.fillCircle(kx, ky, 12, stickHeld ? TFT_CYAN : TFT_WHITE);
  else       stickSpr.drawCircle(kx, ky, 12, GREY);
  stickSpr.pushSprite(SPR_X, SPR_Y);

  tft.fillRect(222, 30, 98, 120, TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("STICK", 226, 34, 2);
  tft.setTextColor(armed ? TFT_CYAN : GREY, TFT_BLACK);
  tft.drawString(!armed ? "INERT" : (uiHoldLimit() ? "LIFT" : STATE_HELD_IDLE), 226, 54, 4);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  float mag = sqrtf(stickX * stickX + stickY * stickY);
  if (mag > 1.0f) mag = 1.0f;
  char b[24];
  snprintf(b, sizeof b, "x %+.2f", stickX); tft.drawString(b, 226, 96, 2);
  snprintf(b, sizeof b, "y %+.2f", stickY); tft.drawString(b, 226, 116, 2);
  snprintf(b, sizeof b, "out %d%%", (int)(mag * uiCap() + 0.5f)); tft.drawString(b, 226, 136, 2);
}

// Turns the current touch into stick state. Normalised output only: the UI never builds frames.
static void updateStick(bool down, bool edge, int lx, int ly) {
  bool wasHeld = stickHeld;
  if (!stickArmed() || !down) {
    stickHeld = false;
  } else {
    float dx = lx - STICK_CX, dy = ly - STICK_CY;
    float d = sqrtf(dx * dx + dy * dy);
    // A stick drag must BEGIN inside the ring (plus a small margin). Sliding in from outside does nothing.
    if (!stickHeld && edge && d <= STICK_R + 12) stickHeld = true;
    if (stickHeld) {
      if (d > STICK_R) { dx *= STICK_R / d; dy *= STICK_R / d; }
      knobDx = dx; knobDy = dy;
    }
  }
  if (stickHeld) {
    float nx = knobDx / STICK_R, ny = -knobDy / STICK_R;
    if (sqrtf(nx * nx + ny * ny) < DEADZONE) nx = ny = 0;
    stickX = nx; stickY = ny;
    static uint32_t lastLog = 0;
    if (millis() - lastLog > 200) {
      lastLog = millis();
      Serial.printf("[%lu] stick x=%+.2f y=%+.2f (%s)\n", (unsigned long)millis(), stickX, stickY, SENT_NOTE);
    }
  } else {
    knobDx = knobDy = 0; stickX = stickY = 0;  // spring back to centre
    if (wasHeld) Serial.printf("[%lu] stick released (%s)\n", (unsigned long)millis(), SENT_NOTE);
  }
}

void setup() {
#ifdef DRIVE_ENABLED
  // Boot cap: DRIVE_CAP_PCT if it is a valid step, else the protocol default. Never remembered.
  if (!mibot::isCapStep(DRIVE_CAP_PCT)) driveCapPct = mibot::CAP_DEFAULT;
#endif
  Serial.begin(115200);
  pinMode(PIN_POWER_ON, OUTPUT); digitalWrite(PIN_POWER_ON, HIGH);
  pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);
  tft.init(); tft.setRotation(1);
  splash();
  delay(1500);  // splash time, also gives USB serial time to come up

  touch.setPins(TOUCH_RST, TOUCH_IRQ);
  if (touch.begin(Wire, CST816_SLAVE_ADDRESS, TOUCH_SDA, TOUCH_SCL)) {
    touchOk = true;
    touch.setCenterButtonCoordinate(85, 360);
    touch.disableAutoSleep();
  } else {
    Serial.println("touch FAILED");
  }
  stickSpr.createSprite(SPR, SPR);

  esp_task_wdt_init(WDT_S, true);  // panic and reboot on a hang
  esp_task_wdt_add(nullptr);       // this (loop) task
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 1, nullptr, 0);
#ifdef DRIVE_ENABLED
  Serial.printf("[%lu] %s started (DRIVE build, boot cap %d%%)\n", (unsigned long)millis(), FW_VERSION, (int)driveCapPct);
#else
  Serial.printf("[%lu] %s started (bench only, no drive path)\n", (unsigned long)millis(), FW_VERSION);
#endif
  drawStatic(true);
  drawStick();
  Serial.printf("[%lu] first draw done\n", (unsigned long)millis());
}

void loop() {
  esp_task_wdt_reset();
  static bool wasDown = false;
  bool down = false, edge = false;
  int lx = 0, ly = 0;
  if (touchOk) {
    uint8_t n = touch.getPoint(tx, ty, touch.getSupportTouchPoint());
    edge = n && !wasDown;  // act once per touch, not while a finger rests
    wasDown = n;
    if (n && ty[0] >= HOME_PAD_MIN_TY) {
      if (millis() - lastStopMs > STOP_DEBOUNCE_MS) {
        lastStopMs = millis();
        stopped = true;
        stopRequested = true;
        Serial.printf("[%lu] STOP (home pad)\n", (unsigned long)millis());
      }
    } else if (n) {
      down = true;
      lx = ty[0];
      ly = constrain(170 - tx[0], 0, 169);
      if (edge && !capBtnTouch(lx, ly)) {  // a press on a cap button is only a cap press
        if (stopped) {
          stopped = false;  // deliberate re-arm: this touch does not also start a drag
          down = false;
          Serial.printf("[%lu] re-armed\n", (unsigned long)millis());
        } else if (needsTouchToConnect()) {
          connectRequested = true;
          Serial.printf("[%lu] connect requested (touch)\n", (unsigned long)millis());
        }
      }
    }
  }
  updateStick(down, edge, lx, ly);
#ifdef DRIVE_ENABLED
  handleCapButtons(down, edge, lx, ly);
  {
    // Publish the stick as track percents. The UI never builds frames; the gate in the BLE task does.
    int l = 0, r = 0;
    if (stickHeld) mibot::mixArcade(stickX, stickY, driveCapPct, l, r);
    driveCmd = (stickHeld ? 1u : 0u) | ((uint32_t)(l + 128) << 8) | ((uint32_t)(r + 128) << 16);
    driveCmdMs = millis();
  }
#endif

  static uint32_t lastDraw = 0;
  static int32_t lastStickKey = -1;
  if (millis() - lastDraw > 30) {
    lastDraw = millis();
#ifdef DRIVE_ENABLED
    static int lastBtnKey = -1;
    if (drawStatic(false)) { lastStickKey = -1; lastBtnKey = capBtnKey(); }  // a full redraw wiped the stick area
    else if (capBtnKey() != lastBtnKey) { lastBtnKey = capBtnKey(); drawCapButtons(); }
#else
    if (drawStatic(false)) lastStickKey = -1;  // a full redraw wiped the stick area
#endif
    int32_t key = (stickArmed() ? 1 : 0) | (stickHeld ? 2 : 0) | (uiHoldLimit() ? 1 << 20 : 0) | ((int)knobDx + 64) << 2 | ((int)knobDy + 64) << 10;
    if (key != lastStickKey) { lastStickKey = key; drawStick(); }
  }
  delay(5);
}
