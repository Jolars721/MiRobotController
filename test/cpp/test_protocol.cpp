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
