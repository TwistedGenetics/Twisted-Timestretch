// browser.h - finds WAVs on the card and loads the chosen one, all on its own
// thread. The audio thread only ever picks up a finished sample through an
// atomic pointer, and never waits.
//
// The card is seen as Place (a top-level folder, or the plugin's own Samples),
// Folder (any folder inside it that holds WAVs; more than 32 files are split
// into numbered banks, so a knob can land on each) and Sample.
#pragma once

#include "mpc_plugin.h"
#include "dsp/wav.h"

#include "../../../Source/Engine/Akaizer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <dirent.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>

namespace browse {

constexpr double kRate = 44100.0;               // the MPC's fixed rate
constexpr long long kMaxBytes = 40LL << 20;     // biggest WAV: nearly 4 minutes of 16-bit stereo
constexpr size_t kBank = 32, kMaxFolders = 512;
constexpr int kMaxDepth = 7, kMaxDirs = 6000;

struct Loaded {
  std::vector<int16_t> data;      // interleaved stereo, 44.1 kHz
  std::atomic<int> users{0};      // voices reading it (audio thread)
  uint64_t retiredAt = 0;
};

inline std::string dirOf(const std::string &p) {
  const size_t s = p.find_last_of('/');
  return s == std::string::npos ? "." : p.substr(0, s);
}
inline std::string leaf(const std::string &p) {
  const size_t s = p.find_last_of('/');
  return s == std::string::npos ? p : p.substr(s + 1);
}
// 11 characters at most: start and end both kept ("Think B..74").
inline std::string shortName(const std::string &n, size_t max = 11) {
  std::string a;
  for (unsigned char c : n) a += c >= 32 && c < 127 ? (char)c : '?';
  return a.size() <= max ? a : a.substr(0, max - 4) + ".." + a.substr(a.size() - 2);
}

class Browser {
 public:
  // knobs: reads Place, Folder and Sample (0..1). move: sets one of them.
  Browser(std::function<float(int)> knob, std::function<void(int, float)> move, std::function<bool()> reverse,
          std::function<void()> also)
      : knob_(std::move(knob)), move_(std::move(move)), reverse_(std::move(reverse)), also_(std::move(also)) {}
  ~Browser() { stop(); }

  void begin() {
    findCard();
    thread_ = std::thread([this] { run(); });
  }
  void stop() {
    quit_ = true;
    if (thread_.joinable()) thread_.join();
    delete current_.exchange(nullptr);
    for (Loaded *l : retired_) delete l;
    retired_.clear();
  }

  // ---- audio thread ----
  Loaded *sample() const { return current_.load(std::memory_order_acquire); }
  void tick() { blocks_.fetch_add(1, std::memory_order_acq_rel); }
  bool takeChanged() { return changed_.exchange(false); }

  // ---- any thread ----
  std::string placeText() { std::lock_guard<std::mutex> g(m_); return shortName(place_ < places_.size() ? places_[place_].name : "MY WAVS"); }
  std::string folderText() { std::lock_guard<std::mutex> g(m_); return folder_ < folders_.size() ? folders_[folder_].name : "NO WAVS"; }
  std::string sampleText() {
    std::lock_guard<std::mutex> g(m_);
    if (!note_.empty()) return note_;
    if (path_.empty()) return "NO WAVS";
    const std::string f = leaf(path_);
    return shortName(f.substr(0, f.size() - 4));
  }
  // The plugin's data folder on the card, once begin() has found it.
  std::string dataFolder() const { return dirOf(own_); }
  std::string sampleName() { std::lock_guard<std::mutex> g(m_); const std::string f = leaf(path_); return f.size() > 4 ? f.substr(0, f.size() - 4) : f; }
  void redraw() { changed_ = true; }
  // Where recordings go: a folder of their own at the top of the card, where every plugin sees them.
  std::string newFolder() const {
    const std::string f = card_.empty() ? own_ + "/Resamples" : card_ + "/RESAMPLES";
    mkdir(f.c_str(), 0777);
    return f;
  }
  int nextNumber(const std::string &folder) const {  // "R07 Think 174.wav" is there: 8
    std::vector<std::string> w;
    list(folder, nullptr, &w);
    int n = 0;
    for (const std::string &x : w) if (x[0] == 'R') n = std::max(n, std::atoi(x.c_str() + 1));
    return std::min(n, 9998) + 1;
  }
  void open(const std::string &path) { restore(relative(path)); }
  // What a project stores: the file's place on the card, not a knob position.
  std::string saved() {
    std::lock_guard<std::mutex> g(m_);
    return want_.empty() ? relative(path_) : want_;
  }
  void restore(const std::string &p) { std::lock_guard<std::mutex> g(m_); want_ = p; }

 private:
  struct Place { std::string name, path; bool deep; };
  struct Folder { std::string name, path; size_t first, count; };

  void findCard() {
    const std::string lib = mpc::detail::libraryPath();
    std::string base = dirOf(lib);
    struct stat st;
    if (stat((base + "/data/Samples").c_str(), &st) != 0) base = dirOf(base);  // (VST/ in Akai's layout)
    own_ = base + "/data/Samples";
    // SXL runs the plugin from a folder in RAM where each file is a link to
    // the card: README.txt's link leads to the real one.
    if (char *real = realpath((own_ + "/README.txt").c_str(), nullptr)) {
      own_ = dirOf(real);
      free(real);
    }
    for (const char *mark : {"/SXL/VST2 Plugins/", "/Melodee/Plugins/", "/VST2 Plugins/"}) {
      const size_t at = own_.rfind(mark);
      if (at != std::string::npos) { card_ = own_.substr(0, at); break; }
    }
  }

  std::string relative(const std::string &p) const {
    if (p.empty()) return p;
    if (p.compare(0, own_.size() + 1, own_ + "/") == 0) return p.substr(own_.size() + 1);  // just the name
    if (!card_.empty() && p.compare(0, card_.size() + 1, card_ + "/") == 0) return p.substr(card_.size());  // "/Samples/..."
    return p;
  }

  static bool isWav(const std::string &n) {
    if (n.size() < 5 || n[0] == '.') return false;
    std::string x = n.substr(n.size() - 4);
    std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return x == ".wav";
  }
  static bool lessName(const std::string &a, const std::string &b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
        [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
  }
  static void list(const std::string &dir, std::vector<std::string> *dirs, std::vector<std::string> *wavs) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (const dirent *e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.empty() || n[0] == '.') continue;
      bool isDir = e->d_type == DT_DIR;
      if (e->d_type == DT_UNKNOWN) {
        struct stat st;
        isDir = lstat((dir + "/" + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
      }
      if (isDir) { if (dirs && n != "VST2 Plugins" && n != "System Volume Information") dirs->push_back(n); }
      else if (wavs && isWav(n)) wavs->push_back(n);
    }
    closedir(d);
    if (dirs) std::sort(dirs->begin(), dirs->end(), lessName);
    if (wavs) std::sort(wavs->begin(), wavs->end(), lessName);
  }

  void scanPlaces() {
    std::vector<Place> p = {{"MY WAVS", own_, true}};
    if (!card_.empty()) {
      std::vector<std::string> dirs, wavs;
      list(card_, &dirs, &wavs);
      if (!wavs.empty()) p.push_back({"CARD", card_, false});
      for (const std::string &d : dirs) p.push_back({d, card_ + "/" + d, true});
    }
    std::lock_guard<std::mutex> g(m_);
    places_ = std::move(p);
    place_ = std::min(place_, places_.size() - 1);
  }

  void walk(const std::string &dir, int depth, int &left, std::vector<Folder> &out) {
    if (quit_ || --left < 0 || out.size() >= kMaxFolders) return;
    std::vector<std::string> dirs, wavs;
    list(dir, depth < kMaxDepth ? &dirs : nullptr, &wavs);
    for (size_t a = 0; a < wavs.size(); a += kBank) {
      std::string n = leaf(dir);
      if (wavs.size() > kBank) { const std::string num = " " + std::to_string(a / kBank + 1); n = shortName(n, 11 - num.size()) + num; }
      else n = shortName(n);
      out.push_back({n, dir, a, std::min(kBank, wavs.size() - a)});
    }
    for (const std::string &d : dirs) walk(dir + "/" + d, depth + 1, left, out);
  }
  void scanFolders() {
    Place p;
    { std::lock_guard<std::mutex> g(m_); p = places_[place_]; }
    std::vector<Folder> f;
    int left = kMaxDirs;
    walk(p.path, p.deep ? 0 : kMaxDepth, left, f);
    std::lock_guard<std::mutex> g(m_);
    folders_ = std::move(f);
  }
  std::vector<std::string> files() {
    Folder f;
    { std::lock_guard<std::mutex> g(m_); if (folder_ >= folders_.size()) return {}; f = folders_[folder_]; }
    std::vector<std::string> w;
    list(f.path, nullptr, &w);
    if (f.first >= w.size()) return {};
    w = std::vector<std::string>(w.begin() + (long)f.first, w.begin() + (long)std::min(w.size(), f.first + kBank));
    for (std::string &x : w) x = f.path + "/" + x;
    return w;
  }

  static size_t index(float v, size_t n) { return n ? std::min(n - 1, (size_t)(v * (float)n)) : 0; }
  static float middle(size_t i, size_t n) { return n ? ((float)i + 0.5f) / (float)n : 0.f; }
  void setKnob(int k, float v) { move_(k, v); last_[k] = knob_(k); }

  void choose(const std::string &p) {
    { std::lock_guard<std::mutex> g(m_); path_ = p; note_.clear(); }
    loadAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(120);  // let the knob settle
    pending_ = true;
    changed_ = true;
  }

  // Put the knobs where a stored path is.
  void goTo(const std::string &stored) {
    std::string p = stored;
    if (p[0] != '/') p = own_ + "/" + p;
    else if (!card_.empty() && p.compare(0, card_.size() + 1, card_ + "/") != 0) p = card_ + p;
    scanPlaces();
    size_t pl = 0;
    { std::lock_guard<std::mutex> g(m_);
      for (size_t i = 0; i < places_.size(); ++i) {
        const Place &q = places_[i];
        if (q.deep ? p.compare(0, q.path.size() + 1, q.path + "/") == 0 : dirOf(p) == q.path) { pl = i; break; }
      }
      place_ = pl; folder_ = 0; }
    scanFolders();
    size_t nf = 0, np = 0;
    bool found = false;
    { std::lock_guard<std::mutex> g(m_); nf = folders_.size(); np = places_.size(); }
    for (size_t i = 0; i < nf && !found; ++i) {
      { std::lock_guard<std::mutex> g(m_); if (folders_[i].path != dirOf(p)) continue; folder_ = i; }
      files_ = files();
      for (size_t k = 0; k < files_.size(); ++k) if (files_[k] == p) { sample_ = k; found = true; break; }
    }
    setKnob(0, middle(pl, np));
    setKnob(1, middle(folder_, nf));
    if (found) { setKnob(2, middle(sample_, files_.size())); choose(p); }
    else {
      if (files_.empty()) files_ = files();
      last_[2] = knob_(2);
      std::lock_guard<std::mutex> g(m_);
      path_ = p;            // kept, so saving the project again doesn't lose it
      note_ = "MISSING";
      publish(nullptr);
    }
    changed_ = true;
  }

  void enterFolder(size_t f, size_t n) {
    { std::lock_guard<std::mutex> g(m_); folder_ = f; }
    (void)n;
    files_ = files();
    sample_ = 0;
    setKnob(2, files_.empty() ? 0.f : middle(0, files_.size()));
    if (files_.empty()) { { std::lock_guard<std::mutex> g(m_); path_.clear(); note_.clear(); } pending_ = false; publish(nullptr); }
    else choose(files_[0]);
    changed_ = true;
  }

  void publish(Loaded *l) {
    if (Loaded *old = current_.exchange(l, std::memory_order_acq_rel)) {
      old->retiredAt = blocks_.load(std::memory_order_acquire);
      retired_.push_back(old);
    }
  }
  // Free old samples once no voice reads them and the audio thread has been
  // round twice, so it can't be about to.
  void sweep() {
    const uint64_t now = blocks_.load(std::memory_order_acquire);
    for (size_t i = 0; i < retired_.size();) {
      Loaded *l = retired_[i];
      if (now > l->retiredAt + 2 && l->users.load(std::memory_order_acquire) == 0) { delete l; retired_.erase(retired_.begin() + (long)i); }
      else ++i;
    }
  }

  void load() {
    std::string p;
    { std::lock_guard<std::mutex> g(m_); p = path_; }
    const bool rev = reverse_();
    loadedRev_ = rev;
    struct stat st;
    std::string bad;
    std::unique_ptr<Loaded> out(new Loaded);
    ::dsp::WavData w;
    if (stat(p.c_str(), &st) != 0) bad = "MISSING";
    else if (st.st_size > kMaxBytes) bad = "TOO BIG";
    else if (!::dsp::loadWav(p, w)) bad = "CAN'T READ";
    else {
      const size_t n = w.numFrames();
      out->data.resize(n * 2);
      const std::vector<float> &L = w.channels[0], &R = w.channels[w.numChannels() > 1 ? 1 : 0];
      auto word = [](float x) { return (int16_t)std::lrintf(std::max(-32768.f, std::min(32767.f, x * 32768.f))); };
      for (size_t k = 0; k < n; ++k) {
        const size_t s = rev ? n - 1 - k : k;
        out->data[k * 2] = word(L[s]);
        out->data[k * 2 + 1] = word(R[s]);
      }
      if (std::fabs(w.sampleRate - kRate) > 1.0)
        out->data = akaizer::repitch(out->data.data(), out->data.size(), 2, 12.0 * std::log2(w.sampleRate / kRate));
      if (out->data.size() < 256) bad = "TOO SHORT";
    }
    { std::lock_guard<std::mutex> g(m_); note_ = bad; }
    publish(bad.empty() ? out.release() : nullptr);
    changed_ = true;
  }

  void run() {
    // The host may have started us from its audio thread: never run at its priority.
    sched_param sp{};
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    scanPlaces();
    for (int k = 0; k < 3; ++k) last_[k] = knob_(k);
    { std::lock_guard<std::mutex> g(m_); place_ = index(last_[0], places_.size()); }
    scanFolders();
    { size_t n; { std::lock_guard<std::mutex> g(m_); n = folders_.size(); } if (!hasWant()) enterFolder(index(last_[1], n), n); }

    int idle = 0;
    while (!quit_) {
      std::string want;
      { std::lock_guard<std::mutex> g(m_); want.swap(want_); }
      if (!want.empty()) goTo(want);

      size_t np, nf;
      { std::lock_guard<std::mutex> g(m_); np = places_.size(); nf = folders_.size(); }
      const float a = knob_(0), b = knob_(1), c = knob_(2);
      if (a != last_[0]) {
        last_[0] = a;
        const size_t i = index(a, np);
        if (i != place_) {
          { std::lock_guard<std::mutex> g(m_); place_ = i; folder_ = 0; }
          scanFolders();
          { std::lock_guard<std::mutex> g(m_); nf = folders_.size(); }
          setKnob(1, middle(0, nf));
          enterFolder(0, nf);
        }
      } else if (b != last_[1]) {
        last_[1] = b;
        const size_t i = index(b, nf);
        if (i != folder_) enterFolder(i, nf);
      } else if (c != last_[2]) {
        last_[2] = c;
        const size_t i = index(c, files_.size());
        if (!files_.empty() && (i != sample_ || !loadedOk())) { sample_ = i; choose(files_[i]); }
      }
      if (reverse_() != loadedRev_ && !pending_ && loadedOk()) { pending_ = true; loadAt_ = std::chrono::steady_clock::now(); }
      if (pending_ && std::chrono::steady_clock::now() >= loadAt_) { pending_ = false; load(); }
      sweep();
      also_();  // the presets

      // New files (a fresh resample, say) turn up in the folder by themselves.
      if (++idle >= 200) { idle = 0; refresh(); }
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
  }
  bool hasWant() { std::lock_guard<std::mutex> g(m_); return !want_.empty(); }
  bool loadedOk() { return current_.load() != nullptr; }

  // A folder made on the card since (RESAMPLES, say) turns up in Place.
  void lookAgain() {
    std::string at;
    size_t was, n;
    { std::lock_guard<std::mutex> g(m_); was = places_.size(); if (place_ < was) at = places_[place_].path; }
    scanPlaces();
    { std::lock_guard<std::mutex> g(m_);
      n = places_.size();
      if (n == was) return;
      for (size_t i = 0; i < n; ++i) if (places_[i].path == at) place_ = i; }
    setKnob(0, middle(place_, n));
    changed_ = true;
  }
  void refresh() {
    if (pending_) return;
    lookAgain();
    std::string p;
    size_t nf;
    { std::lock_guard<std::mutex> g(m_); p = path_; nf = folders_.size(); }
    if (nf == 0) {  // nothing here before: is there now?
      scanPlaces();
      scanFolders();
      { std::lock_guard<std::mutex> g(m_); nf = folders_.size(); }
      if (nf) enterFolder(0, nf);
      return;
    }
    std::vector<std::string> now = files();
    if (now == files_ || now.empty()) return;
    files_ = std::move(now);
    for (size_t k = 0; k < files_.size(); ++k)
      if (files_[k] == p) { sample_ = k; setKnob(2, middle(k, files_.size())); changed_ = true; }
  }

  std::function<float(int)> knob_;
  std::function<void(int, float)> move_;
  std::function<bool()> reverse_;
  std::function<void()> also_;
  std::string own_, card_;

  std::mutex m_;  // what the screen and project saving read
  std::vector<Place> places_;
  std::vector<Folder> folders_;
  size_t place_ = 0, folder_ = 0;
  std::string path_, note_, want_;

  std::vector<std::string> files_;  // the loader thread's own
  size_t sample_ = 0;
  float last_[3] = {};
  bool pending_ = false, loadedRev_ = false;
  std::chrono::steady_clock::time_point loadAt_;
  std::vector<Loaded *> retired_;

  std::atomic<Loaded *> current_{nullptr};
  std::atomic<uint64_t> blocks_{0};
  std::atomic<bool> changed_{false}, quit_{false};
  std::thread thread_;
};

}  // namespace browse
