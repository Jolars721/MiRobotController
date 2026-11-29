// Stage 0 hardware test: display, touch, capacitive home button.
// No BLE and no robot frames. Prints raw touch coordinates so the real
// mapping can be logged before any UI code depends on it.
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <Wire.h>
#include <TouchDrvCSTXXX.hpp>

static const int PIN_POWER_ON = 15;  // vendor: must be HIGH on battery power
static const int TOUCH_SCL = 17, TOUCH_SDA = 18, TOUCH_IRQ = 16, TOUCH_RST = 21;

TFT_eSPI tft;
TouchDrvCSTXXX touch;
static bool touchOk = false;
static int16_t tx[5], ty[5];

static void show(const char *l1, const char *l2, uint16_t colour) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(colour, TFT_BLACK);
  tft.drawString(l1, 8, 10, 4);
  tft.drawString(l2, 8, 50, 4);
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  pinMode(PIN_POWER_ON, OUTPUT);
  digitalWrite(PIN_POWER_ON, HIGH);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);

  tft.init();
  tft.setRotation(1);  // landscape 320 x 170
  show("HW test", "touch me", TFT_WHITE);
  Serial.println("hwtest: display init done");

  touch.setPins(TOUCH_RST, TOUCH_IRQ);
  if (touch.begin(Wire, CST816_SLAVE_ADDRESS, TOUCH_SDA, TOUCH_SCL)) {
    touchOk = true;
    touch.setCenterButtonCoordinate(85, 360);
    touch.disableAutoSleep();
    Serial.println("hwtest: touch CST816 ok");
  } else {
    Serial.println("hwtest: touch FAILED");
    show("touch FAILED", "", TFT_RED);
  }
}

void loop() {
  if (!touchOk) { delay(100); return; }
  uint8_t n = touch.getPoint(tx, ty, touch.getSupportTouchPoint());
  if (n) {
    // Same raw->landscape mapping the earlier project used (to be verified).
    int lx = ty[0];
    int ly = constrain(170 - tx[0], 0, 169);
    Serial.printf("raw tx=%d ty=%d -> lx=%d ly=%d %s\n", tx[0], ty[0], lx, ly,
                  lx >= 320 ? "HOME-BUTTON" : "screen");
    char a[32], b[32];
    snprintf(a, sizeof a, "raw %d,%d", tx[0], ty[0]);
    snprintf(b, sizeof b, "%s", lx >= 320 ? "HOME BUTTON" : "screen");
    show(a, b, lx >= 320 ? TFT_GREEN : TFT_WHITE);
    delay(150);
  }
  delay(10);
}
