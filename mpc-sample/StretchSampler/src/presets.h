// presets.h - the user's own sounds: every setting, and where the sample is on
// the card. One small text file each in the plugin's data folder. If the sample
// has gone, everything else still loads and Sample says MISSING.
//
// All of it runs on the browser's thread: the audio thread never waits for the
// card, and nothing else moves the sample knobs meanwhile.
#pragma once

#include "browser.h"

#include <cstdio>
#include <functional>
#include <string>
#include <unistd.h>

namespace presets {

constexpr int kSlots = 32;

// A knob used as a button. The MPC Sample's knobs have end stops and are shared
// by every page, so a touch can start anywhere: an action fires once, when the
// knob has rested on it for 0.6 s, and is armed again by going back to "-".
class RestButton {
 public:
  // zone: the choice it is on. at: the knob, 0..1. Returns the choice it fired, or -1.
  int poll(int zone, float at, int rest) {
    const auto now = std::chrono::steady_clock::now();
    if (zone != zone_) { const bool first = zone_ < 0; zone_ = zone; fired_ = first || zone == rest; since_ = now; at_ = at; }
    if (std::fabs(at - at_) > 0.02f) { at_ = at; since_ = now; }
    if (fired_ || now - since_ < std::chrono::milliseconds(600)) return -1;
    fired_ = true;
    return zone;
  }
  void forget() { zone_ = -1; }  // a project was loaded: that isn't a press

 private:
  int zone_ = -1;
  float at_ = 0.f;
  bool fired_ = true;
  std::chrono::steady_clock::time_point since_;
};

struct File {
  std::string name, sample;
  std::vector<std::pair<std::string, float>> values;  // parameter id, plain value
};

inline std::string path(const std::string &folder, int slot) { return folder + "/Preset " + std::to_string(slot + 1) + ".preset"; }

inline bool read(const std::string &p, File &f) {
  FILE *in = std::fopen(p.c_str(), "rb");
  if (!in) return false;
  std::string all;
  char b[4096];
  for (size_t n; all.size() < 200000 && (n = std::fread(b, 1, sizeof(b), in)) > 0;) all.append(b, n);
  std::fclose(in);
  size_t at = 0;
  auto line = [&](std::string &l) {
    const size_t e = all.find('\n', at);
    if (e == std::string::npos) return false;  // cut short: an unfinished line doesn't count
    l = all.substr(at, e - at);
    at = e + 1;
    return true;
  };
  std::string l;
  if (!line(l) || l != "Stretch Sampler preset 1") return false;
  while (line(l)) {
    if (l == "end") return !f.name.empty();
    const size_t eq = l.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = l.substr(0, eq), v = l.substr(eq + 1);
    if (k == "name") { for (unsigned char c : v) f.name += c >= 32 && c < 127 ? (char)c : '?'; }
    else if (k == "sample") f.sample = v;
    else { char *e = nullptr; const float x = std::strtof(v.c_str(), &e); if (e != v.c_str() && std::isfinite(x)) f.values.push_back({k, x}); }
  }
  return false;
}

// Whole file first, then swapped in: a power cut leaves the old one.
inline bool write(const std::string &p, const File &f) {
  const std::string tmp = p + ".tmp";
  FILE *o = std::fopen(tmp.c_str(), "wb");
  if (!o) return false;
  std::fprintf(o, "Stretch Sampler preset 1\nname=%s\nsample=%s\n", f.name.c_str(), f.sample.c_str());
  for (const auto &v : f.values) std::fprintf(o, "%s=%.9g\n", v.first.c_str(), (double)v.second);
  std::fputs("end\n", o);
  bool ok = std::fflush(o) == 0 && !std::ferror(o);
  fsync(fileno(o));
  ok = std::fclose(o) == 0 && ok;
  if (ok) ok = std::rename(tmp.c_str(), p.c_str()) == 0;
  if (!ok) std::remove(tmp.c_str());
  return ok;
}

}  // namespace presets
