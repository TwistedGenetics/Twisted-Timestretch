// recorder.h - records what the plugin plays and saves it as a WAV on the card.
// The browser's thread gets the memory ready, arms it, and writes the file; the
// audio thread only fills the memory it was given.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unistd.h>
#include <vector>

namespace resample {

constexpr double kRate = 44100.0;
constexpr int kMost = (int)(40 * kRate);   // as long as Choppage Mini takes
constexpr int kQuiet = (int)(0.03 * kRate);

class Recorder {
 public:
  enum { kIdle, kArmed, kRolling, kDone };

  // ---- the browser's thread ----
  int state() const { return state_.load(std::memory_order_acquire); }
  double seconds() const { return at_.load(std::memory_order_relaxed) / kRate; }
  double bpm() const { return bpm_; }
  int bars() const { return bars_; }
  bool arm(int bars) {  // 0: one note, to its end
    if (state() != kIdle) return false;
    buf_.assign((size_t)kMost * 2, 0);
    bars_ = bars;
    stop_ = false;
    at_ = 0;
    state_.store(kArmed, std::memory_order_release);
    return true;
  }
  void stop() {  // armed: never mind. Rolling: keep what there is
    int was = kArmed;
    if (!state_.compare_exchange_strong(was, kIdle) && was == kRolling) stop_ = true;
  }
  bool save(const std::string &path) {  // once kDone
    const int n = at_;
    std::vector<uint8_t> h;
    auto text = [&](const char *t) { h.insert(h.end(), t, t + 4); };
    auto num = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) h.push_back((uint8_t)(v >> (8 * i))); };
    const uint32_t size = (uint32_t)n * 4;
    text("RIFF"); num(36 + size, 4); text("WAVE"); text("fmt "); num(16, 4); num(1, 2); num(2, 2);
    num(44100, 4); num(44100 * 4, 4); num(4, 2); num(16, 2); text("data"); num(size, 4);
    const std::string tmp = path + ".tmp";  // swapped in when it is all there
    FILE *o = n > 0 ? std::fopen(tmp.c_str(), "wb") : nullptr;
    bool ok = o != nullptr;
    if (o) {
      ok = std::fwrite(h.data(), 1, h.size(), o) == h.size() && std::fwrite(buf_.data(), 4, (size_t)n, o) == (size_t)n;
      ok = std::fflush(o) == 0 && ok;
      fsync(fileno(o));
      ok = std::fclose(o) == 0 && ok;
      ok = ok && std::rename(tmp.c_str(), path.c_str()) == 0;
      if (!ok) std::remove(tmp.c_str());
    }
    std::vector<int16_t>().swap(buf_);
    state_.store(kIdle, std::memory_order_release);
    return ok;
  }

  // ---- the audio thread ----
  void note(double bpm) {
    int was = kArmed;
    if (!state_.compare_exchange_strong(was, kRolling, std::memory_order_acq_rel)) return;
    bpm_ = bpm;
    want_ = bars_ ? (int)std::min<double>(kMost, std::lround(bars_ * 240.0 / bpm * kRate)) : kMost;
    quiet_ = 0;
  }
  void write(float l, float r, bool sounding) {
    if (state_.load(std::memory_order_relaxed) != kRolling) return;
    int n = at_.load(std::memory_order_relaxed);
    buf_[(size_t)n * 2] = word(l);
    buf_[(size_t)n * 2 + 1] = word(r);
    ++n;
    quiet_ = sounding ? 0 : quiet_ + 1;
    const bool over = bars_ == 0 && quiet_ >= kQuiet, cut = n >= want_ || stop_.load(std::memory_order_relaxed);
    if (over) n -= quiet_;
    at_.store(n, std::memory_order_relaxed);
    if (!over && !cut) return;
    for (int i = 0; i < 88 && i < n; ++i) for (int c = 0; c < 2; ++c) {  // the last 2 ms fade, so it loops without a click
      int16_t &x = buf_[(size_t)(n - 1 - i) * 2 + (size_t)c];
      x = (int16_t)std::lround(x * (i / 88.0));
    }
    state_.store(kDone, std::memory_order_release);
  }

 private:
  static int16_t word(float x) { return (int16_t)std::lrintf(std::max(-1.f, std::min(1.f, x)) * 32767.f); }
  std::vector<int16_t> buf_;
  std::atomic<int> state_{kIdle}, at_{0};
  std::atomic<bool> stop_{false};
  int bars_ = 0, want_ = 0, quiet_ = 0;
  double bpm_ = 120;
};

}  // namespace resample
