// Host-side checks of firmware/lib/mibot_protocol/protocol.h. No robot, no ESP32 needed.
//
// 1. Every test vector in docs/PROTOCOL.md must match what the header builds or parses, and every
//    vector in the docs must be covered here (so the docs and the code cannot drift apart).
// 2. Safety guards: refused modes and volumes, speed cap, and the "fake neutral" frame.
//
// Build and run from the repo root (MSVC developer prompt):
//   cl /nologo /EHsc /std:c++17 /W4 /I firmware\lib\mibot_protocol test\cpp\test_protocol.cpp /Fe:test_protocol.exe
//   test_protocol.exe [path\to\PROTOCOL.md]          (default: docs\PROTOCOL.md)
// With g++:  g++ -std=c++17 -Wall -Wextra -I firmware/lib/mibot_protocol test/cpp/test_protocol.cpp -o test_protocol
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include "protocol.h"
using namespace mibot;

using Frame = std::array<uint8_t, LEN>;

static int fails = 0;
static void check(const std::string& name, bool cond) {
  if (!cond) { printf("FAIL  %s\n", name.c_str()); fails++; }
}
static std::string hex(const Frame& f) {
  std::string s; char t[4];
  for (size_t i = 0; i < LEN; i++) { snprintf(t, sizeof t, i ? " %02x" : "%02x", f[i]); s += t; }
  return s;
}

// Read "label   55 02 ... aa" lines from the code block under "## Test vectors".
static std::map<std::string, Frame> docVectors(const std::string& path, bool& ok) {
  std::map<std::string, Frame> out;
  std::ifstream in(path);
  ok = in.good();
  std::string line;
  bool inSection = false;
  int fences = 0;
  while (std::getline(in, line)) {
    if (!inSection) { if (line.rfind("## Test vectors", 0) == 0) inSection = true; continue; }
    if (line.rfind("```", 0) == 0) { if (++fences == 2) break; continue; }
    if (fences != 1) continue;
    size_t gap = line.find("  ");                       // label is padded with 2+ spaces
    if (gap == std::string::npos) continue;
    std::string label = line.substr(0, gap);
    Frame f{};
    const char* p = line.c_str() + gap;
    char* end = nullptr;
    size_t n = 0;
    while (n < LEN) {
      unsigned long v = strtoul(p, &end, 16);
      if (end == p) break;
      f[n++] = (uint8_t)v;
      p = end;
    }
    if (n == LEN) out[label] = f;
  }
  return out;
}

template <typename Fn> static Frame build(Fn fn) { Frame f{}; fn(f.data()); return f; }

int main(int argc, char** argv) {
  // ---- 1. docs vectors ---------------------------------------------------------------------
  const std::string docPath = argc > 1 ? argv[1] : "docs/PROTOCOL.md";
  bool readable = false;
  auto vectors = docVectors(docPath, readable);
  check("docs file readable: " + docPath, readable);

  std::map<std::string, std::function<Frame()>> sent;
  sent["handshake"]          = [] { return build([](uint8_t* o) { handshake(o); }); };
  sent["mode 7"]             = [] { return build([](uint8_t* o) { setMode(o, 0x07); }); };
  sent["mode 0x0B"]          = [] { return build([](uint8_t* o) { setMode(o, 0x0B); }); };
  sent["volume 8"]           = [] { return build([](uint8_t* o) { setVolume(o, 8); }); };
  sent["volume 10"]          = [] { return build([](uint8_t* o) { setVolume(o, 10); }); };
  sent["NEUTRAL"]            = [] { return build([](uint8_t* o) { neutral(o); }); };
  sent["both fwd 15 %"]      = [] { return build([](uint8_t* o) { drive(o, 15, 15); }); };
  sent["pivot right 15 %"]   = [] { return build([](uint8_t* o) { drive(o, 15, -15); }); };
  sent["pivot left 15 %"]    = [] { return build([](uint8_t* o) { drive(o, -15, 15); }); };
  sent["both back 15 %"]     = [] { return build([](uint8_t* o) { drive(o, -15, -15); }); };
  sent["right tiny rev 6 %"] = [] { return build([](uint8_t* o) { drive(o, 0, -6); }); };
  sent["left tiny rev 6 %"]  = [] { return build([](uint8_t* o) { drive(o, -6, 0); }); };

  // Stick positions at a 6 % cap, through the arcade mix and then drive(). Stage 4 vectors.
  auto stick = [](float x, float y) {
    return [x, y] { return build([x, y](uint8_t* o) { int l, r; mixArcade(x, y, 6, l, r); drive(o, l, r, 6); }); };
  };
  auto stick20 = [](float x, float y) {
    return [x, y] { return build([x, y](uint8_t* o) { int l, r; mixArcade(x, y, 20, l, r); drive(o, l, r, 20); }); };
  };
  sent["stick up 20 %"]       = stick20(0, 1);
  sent["stick down 20 %"]     = stick20(0, -1);
  sent["stick right 20 %"]    = stick20(1, 0);
  sent["stick left 20 %"]     = stick20(-1, 0);
  sent["stick up-right 20 %"] = stick20(0.70710678f, 0.70710678f);
  sent["stick up-left 20 %"]  = stick20(-0.70710678f, 0.70710678f);
  // Forward at every selectable cap step (stage 5). 20 % is covered by "stick up 20 %" above.
  auto fwd = [](int cap) {
    return [cap] { return build([cap](uint8_t* o) { int l, r; mixArcade(0, 1, cap, l, r); drive(o, l, r, cap); }); };
  };
  sent["stick up 5 %"]        = fwd(5);
  sent["stick up 10 %"]       = fwd(10);
  sent["stick up 30 %"]       = fwd(30);
  sent["stick up 40 %"]       = fwd(40);
  sent["stick up 6 %"]       = stick(0, 1);
  sent["stick down 6 %"]     = stick(0, -1);
  sent["stick right 6 %"]    = stick(1, 0);
  sent["stick left 6 %"]     = stick(-1, 0);
  sent["stick up-right 6 %"] = stick(0.70710678f, 0.70710678f);
  sent["stick up-left 6 %"]  = stick(-0.70710678f, 0.70710678f);

  std::map<std::string, std::function<bool(const Frame&)>> received;
  received["battery (received)"] = [](const Frame& f) {
    return verify(f.data(), LEN) && isBattery(f.data()) && batteryMv(f.data()) == 10954; };
  received["ports, motors on"] = [](const Frame& f) {
    return verify(f.data(), LEN) && isPorts(f.data()) && portPresent(f[13]) && portPresent(f[14]); };

  std::set<std::string> covered;
  for (auto& kv : sent) covered.insert(kv.first);
  for (auto& kv : received) covered.insert(kv.first);
  std::set<std::string> inDocs;
  for (auto& kv : vectors) inDocs.insert(kv.first);
  check("docs vectors and this test list the same frames", covered == inDocs);

  for (auto& kv : sent) {
    auto it = vectors.find(kv.first);
    if (it == vectors.end()) continue;
    Frame got = kv.second();
    if (got != it->second) {
      check("vector " + kv.first, false);
      printf("      got  %s\n      want %s\n", hex(got).c_str(), hex(it->second).c_str());
    }
  }
  for (auto& kv : received) {
    auto it = vectors.find(kv.first);
    if (it != vectors.end()) check("vector " + kv.first, kv.second(it->second));
  }

  // ---- 2. safety guards --------------------------------------------------------------------
  uint8_t f[LEN];
  for (int bad : {0x00, 0x02, 0x03, 0x04, 0x0A, 0x0C, 0xFF})
    check("setMode refuses " + std::to_string(bad), !setMode(f, (uint8_t)bad));
  for (int bad : {0, 16, 255}) check("setVolume refuses " + std::to_string(bad), !setVolume(f, (uint8_t)bad));

  drive(f, 100, 100);
  check("drive clamps 100 % to the 40 % cap (0x4d)", f[4] == 0x4D && f[6] == 0x4D);
  drive(f, -100, -100);
  check("drive clamps -100 % to the 40 % cap (0xb3)", f[4] == 0xB3 && f[6] == 0xB3);

  Frame neu = build([](uint8_t* o) { neutral(o); });
  check("neutral layout is 80 00 80", neu[4] == 0x80 && neu[5] == 0x00 && neu[6] == 0x80);
  check("drive(0,0) equals neutral", build([](uint8_t* o) { drive(o, 0, 0); }) == neu);

  // The runaway frame: byte 5 = 0x80, left track byte = 0x00 (full forward). It must never equal neutral.
  const uint8_t runaway[3] = { 0x80, 0x80, 0x00 };
  Frame fake{}; makeFrame(fake.data(), 0x02, 0x02, 0x00, runaway, 3);
  check("runaway frame is not neutral", fake != neu);

  for (int pct = -40; pct <= 40; pct++) {
    Frame d = build([pct](uint8_t* o) { drive(o, pct, -pct); });
    check("drive byte 5 is zero at " + std::to_string(pct) + " %", d[5] == 0x00);
    check("drive bytes inside the cap at " + std::to_string(pct) + " %",
          d[4] >= 0x4D && d[4] <= 0xB3 && d[6] >= 0x4D && d[6] <= 0xB3);
  }

  // ---- 2b. stick mixing ----------------------------------------------------------------------
  auto mix = [](float x, float y, int cap, int& l, int& r) { mixArcade(x, y, cap, l, r); };
  int l = 0, r = 0;
  mix(0, 0, 30, l, r);       check("mix centre is 0,0", l == 0 && r == 0);
  mix(0, 1, 30, l, r);       check("mix up at cap 30 is 30,30", l == 30 && r == 30);
  mix(1, 0, 30, l, r);       check("mix right at cap 30 is L+30, R-30 (pivot right)", l == 30 && r == -30);
  mix(-1, 0, 30, l, r);      check("mix left at cap 30 is L-30, R+30 (pivot left)", l == -30 && r == 30);
  mix(0, -1, 30, l, r);      check("mix down at cap 30 is -30,-30", l == -30 && r == -30);
  mix(0.5f, 0, 30, l, r);    check("mix half right keeps the turn ratio", l == 15 && r == -15);
  mix(0, 1, 100, l, r);      check("mix cap is clamped to 40", l == 40 && r == 40);
  mix(0, 1, -5, l, r);       check("mix negative cap is 0", l == 0 && r == 0);
  mix(5, 5, 30, l, r);       check("mix input beyond 1 is clamped (up-right arc)", l == 30 && r == 0);
  // Sweep the whole unit disc: tracks never exceed the cap, and left/right stay mirror images.
  for (int cap : {6, 12, 30, 40}) {
    for (int ix = -20; ix <= 20; ix++) for (int iy = -20; iy <= 20; iy++) {
      float x = ix / 20.0f, y = iy / 20.0f;
      mix(x, y, cap, l, r);
      check("mix within cap " + std::to_string(cap), l >= -cap && l <= cap && r >= -cap && r <= cap);
      int l2, r2; mix(-x, y, cap, l2, r2);
      check("mix mirror symmetry", l2 == r && r2 == l);
    }
  }
  // A tiny stick must never produce a frame beyond the tracks' cap, and zero is exactly neutral.
  { Frame z = build([&](uint8_t* o) { int a, b; mixArcade(0, 0, 6, a, b); drive(o, a, b, 6); });
    check("stick centre builds NEUTRAL", z == neu); }

  // ---- 2c. cap steps (stage 5) -----------------------------------------------------------------
  check("cap default is a step", isCapStep(CAP_DEFAULT) && CAP_DEFAULT == 20);
  check("top step equals the hard cap", CAP_STEPS[CAP_STEP_COUNT - 1] == 40);
  check("steps ascend", CAP_STEPS[0] == 5 && CAP_STEPS[1] == 10 && CAP_STEPS[2] == 20 && CAP_STEPS[3] == 30);
  check("step up 5->10->20->30->40", capStepUp(5) == 10 && capStepUp(10) == 20 && capStepUp(20) == 30 && capStepUp(30) == 40);
  check("step up stops at 40", capStepUp(40) == 40 && capStepUp(1000) == 40);
  check("step down 40->30->20->10->5", capStepDown(40) == 30 && capStepDown(30) == 20 && capStepDown(20) == 10 && capStepDown(10) == 5);
  check("step down stops at 5", capStepDown(5) == 5 && capStepDown(-3) == 5 && capStepDown(0) == 5);
  check("step up from an off-step value goes to the next step", capStepUp(6) == 10 && capStepUp(25) == 30);
  check("step down from an off-step value goes to the lower step", capStepDown(25) == 20 && capStepDown(6) == 5);
  for (int c = -5; c <= 100; c++) {
    check("step up always lands on a step", isCapStep(capStepUp(c)));
    check("step down always lands on a step", isCapStep(capStepDown(c)));
    check("step up never lowers inside range", capStepUp(c) >= (c > 40 ? 40 : c) || c < 5);
  }

  // ---- 3. receive-side parsing -------------------------------------------------------------
  const uint8_t hello[LEN] = {0x55,0x01,0x04,0x01,0x00,0x08,0x01,0,0,0,0,0,0,0,0,0,0,0,0x58,0xaa};
  const uint8_t beat[LEN]  = {0x55,0x01,0x02,0x00,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x56,0xaa};
  const uint8_t ack7[LEN]  = {0x55,0x01,0x05,0x01,0x07,0,0,0,0,0,0,0,0,0,0,0,0,0,0x57,0xaa};
  const uint8_t noports[LEN] = {0x55,0x02,0x06,0x00,0xca,0,0,0,0,0,0,0,0,0xff,0xff,0,0,0,0x9b,0xaa};
  check("hello volume = 8", verify(hello, LEN) && isHelloVolume(hello) && helloVolume(hello) == 8);
  check("heartbeat", verify(beat, LEN) && isHeartbeat(beat));
  check("mode ack 7", verify(ack7, LEN) && isModeAck(ack7) && ack7[4] == 7);
  check("ports absent", isPorts(noports) && !portPresent(noports[13]) && !portPresent(noports[14]));
  uint8_t bad[LEN]; memcpy(bad, beat, LEN); bad[18] ^= 1;
  check("bad checksum rejected", !verify(bad, LEN));
  check("short frame rejected", !verify(beat, 19));

  printf("%s (%d failure%s, %d doc vectors checked)\n", fails ? "FAILED" : "ALL PASSED", fails,
         fails == 1 ? "" : "s", (int)vectors.size());
  return fails ? 1 : 0;
}
