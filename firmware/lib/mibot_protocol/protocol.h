// protocol.h: pure frame builders and parsers for the Mibot controller brick. No BLE, no Arduino.
// See docs/PROTOCOL.md and docs/SAFETY.md. Only whitelisted frames can be built (no firmware update,
// PID, calibration or on-robot programs). Checked on a PC by test/cpp/test_protocol.cpp.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stddef.h>
namespace mibot {
constexpr uint8_t HDR = 0x55, TRL = 0xAA, STOP = 0x80;
constexpr size_t  LEN = 20;

inline uint8_t checksum(const uint8_t* f) { uint8_t x = 0; for (int i = 0; i < 18; i++) x ^= f[i]; return x; }

inline void makeFrame(uint8_t out[LEN], uint8_t group, uint8_t type, uint8_t flag,
                      const uint8_t* payload = nullptr, uint8_t n = 0) {
  memset(out, 0, LEN);
  out[0] = HDR; out[1] = group; out[2] = type; out[3] = flag;
  if (payload && n <= 14) memcpy(out + 4, payload, n);
  out[18] = checksum(out); out[19] = TRL;
}
inline bool verify(const uint8_t* f, size_t len) {
  return len == LEN && f[0] == HDR && f[19] == TRL && checksum(f) == f[18];
}
inline void handshake(uint8_t out[LEN]) { makeFrame(out, 0x01, 0x01, 0x00); }
// Only modes 1, 7 and 0x0B are allowed here. Mode 2 (firmware) must never be buildable.
inline bool setMode(uint8_t out[LEN], uint8_t m) {
  if (m != 0x01 && m != 0x07 && m != 0x0B) return false;
  makeFrame(out, 0x01, 0x05, 0x00, &m, 1); return true;
}
inline bool setVolume(uint8_t out[LEN], uint8_t v) {       // 1..15, never 0
  if (v < 1 || v > 15) return false;
  makeFrame(out, 0x02, 0x03, 0x00, &v, 1); return true;
}
// percent -100..100 (positive = forward) -> track byte. 0x80 stop, 0x00 full forward, 0xFF full reverse.
inline uint8_t pctToByte(int pct) {
  int v = 128 - (pct * 128 + (pct >= 0 ? 50 : -50)) / 100;
  return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}
// byte 4 = RIGHT track, byte 6 = LEFT track. Clamps to capPct (default 40).
inline void drive(uint8_t out[LEN], int leftPct, int rightPct, int capPct = 40) {
  auto clampPct = [capPct](int p) { return p > capPct ? capPct : (p < -capPct ? -capPct : p); };
  uint8_t p[3] = { pctToByte(clampPct(rightPct)), 0x00, pctToByte(clampPct(leftPct)) };
  makeFrame(out, 0x02, 0x02, 0x00, p, 3);
}
// Arcade mix: stick (x right+, y forward+, each -1..1, already dead-zoned) to track percents.
// left = y + x, right = y - x; if either exceeds 1 both are divided by the larger so the turn
// ratio is kept. The result is scaled by capPct (itself clamped to 0..40) and rounded.
// Straight right gives left +cap, right -cap, which is the verified pivot-right frame.
inline void mixArcade(float x, float y, int capPct, int& leftPct, int& rightPct) {
  auto clampUnit = [](float v) { return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v); };
  auto absf = [](float v) { return v < 0 ? -v : v; };
  int cap = capPct < 0 ? 0 : (capPct > 40 ? 40 : capPct);
  x = clampUnit(x); y = clampUnit(y);
  float l = y + x, r = y - x;
  float m = absf(l) > absf(r) ? absf(l) : absf(r);
  if (m > 1.0f) { l /= m; r /= m; }
  auto toPct = [cap](float v) { float s = v * cap; return (int)(s + (s >= 0 ? 0.5f : -0.5f)); };
  leftPct = toPct(l); rightPct = toPct(r);
}
// Speed-cap steps the controller UI may select. 40 is the protocol hard cap and the top step.
// Kept deliberately coarse: below about 20 % the robot does not move on carpet.
constexpr int CAP_STEPS[] = { 5, 10, 20, 30, 40 };
constexpr int CAP_STEP_COUNT = 5;
constexpr int CAP_DEFAULT = 20;                       // boot value; the last-used cap is not remembered
inline bool isCapStep(int cap) { for (int i = 0; i < CAP_STEP_COUNT; i++) if (CAP_STEPS[i] == cap) return true; return false; }
// Smallest step above cap (stays at the top). Any cap value is accepted.
inline int capStepUp(int cap) { for (int i = 0; i < CAP_STEP_COUNT; i++) if (CAP_STEPS[i] > cap) return CAP_STEPS[i]; return CAP_STEPS[CAP_STEP_COUNT - 1]; }
// Largest step below cap (stays at the bottom).
inline int capStepDown(int cap) { for (int i = CAP_STEP_COUNT - 1; i >= 0; i--) if (CAP_STEPS[i] < cap) return CAP_STEPS[i]; return CAP_STEPS[0]; }
inline void neutral(uint8_t out[LEN]) { const uint8_t p[3] = { STOP, 0x00, STOP }; makeFrame(out, 0x02, 0x02, 0x00, p, 3); }

// Received frames
inline bool isHeartbeat(const uint8_t* f) { return f[1] == 0x01 && f[2] == 0x02 && f[3] == 0x00; }
inline bool isBattery(const uint8_t* f)   { return f[1] == 0x02 && f[2] == 0x06 && f[3] == 0x00 && f[4] == 0xC8; }
inline bool isPorts(const uint8_t* f)     { return f[1] == 0x02 && f[2] == 0x06 && f[3] == 0x00 && f[4] == 0xCA; }
inline bool isHelloVolume(const uint8_t* f){ return f[1] == 0x01 && f[2] == 0x04 && f[3] == 0x01; }
inline bool isModeAck(const uint8_t* f)   { return f[1] == 0x01 && f[2] == 0x05 && f[3] == 0x01; }
inline uint16_t batteryMv(const uint8_t* f) { return (uint16_t)((f[8] << 8) | f[9]); }
inline uint8_t  helloVolume(const uint8_t* f) { return f[5]; }
inline bool portPresent(uint8_t b) { return b != 0xFF; }     // bytes 13 and 14 of the ports frame
}  // namespace mibot
