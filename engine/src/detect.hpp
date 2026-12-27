// Error-spike detection. The same state machine runs live and in the rule preview.
#pragma once
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include "parse.hpp"

struct Rule { std::string id, name, service = "*", mode = "spike"; double threshold = 4; int window_s = 5, k = 2, n = 3, min_count = 20, cooldown_s = 120; };

struct Detector {
  double mean = 0, var = 0, rate = 0, z = 0; int warm = 0, calm = 0; std::deque<bool> last; bool firing = false; int64_t resolved_at = INT64_MIN / 2; std::string fire_id;
  enum Event { NONE, FIRE, RESOLVE };
  Event step(const Rule& r, int64_t t, uint64_t total, uint64_t errors) {
    bool breach = false;
    if (total) {
      rate = double(errors) / double(total);
      // Floor on the spread: a quiet service has almost none, and one stray error must not look like a spike.
      double sd = std::max({std::sqrt(var), 0.01, std::sqrt(std::max(mean, 0.005) / double(total))}); 
      // Error counts are skewed, so also score them on a square-root scale and keep the more cautious of the two.
      double root = 2 * (std::sqrt(double(errors) + 0.375) - std::sqrt(mean * double(total) + 0.375)); z = std::min((rate - mean) / sd, root);
      if (total >= uint64_t(r.min_count)) breach = r.mode == "static" ? rate >= r.threshold / 100 : warm >= 6 && z >= r.threshold && rate >= mean + 0.02;
      if (warm < 6) { warm++; double a = 1.0 / warm, d = rate - mean; mean += a * d; var = (1 - a) * (var + a * d * d); }
      else if (breach || firing) mean += 0.002 * (rate - mean);  // a spike moves the baseline very slowly and never widens the spread, or it would hide itself
      else { double a = 0.05, d = rate - mean; mean += a * d; var = (1 - a) * (var + a * d * d); }
    }
    last.push_back(breach); while (int(last.size()) > r.n) last.pop_front();
    calm = breach ? 0 : calm + 1; int hot = 0; for (bool b : last) hot += b;
    if (!firing && hot >= r.k && t - resolved_at >= r.cooldown_s * 1000LL) { firing = true; return FIRE; }
    if (firing && calm >= r.n) { firing = false; resolved_at = t; last.clear(); return RESOLVE; }
    return NONE;
  }
};

// Per-second counters for live lines, one hour deep.
class Counters {
 public:
  struct Sec { int64_t s = -1; uint32_t total = 0, errors = 0; };
  static constexpr int DEPTH = 3600;
  void add(const std::string& svc, int64_t ts, bool err) {
    if (std::abs(now_ms() - ts) > 60000) return;  // old imports must not trigger alerts
    std::lock_guard l(mu_); if (m_.size() > 1000 && !m_.count(svc)) return;
    auto& v = m_[svc]; if (v.empty()) v.resize(DEPTH);
    int64_t s = ts / 1000; Sec& c = v[size_t(s % DEPTH)]; if (c.s != s) c = {s, 0, 0}; c.total++; c.errors += err;
  }
  std::map<std::string, std::pair<uint64_t, uint64_t>> window(int64_t from_s, int64_t to_s) {
    std::lock_guard l(mu_); std::map<std::string, std::pair<uint64_t, uint64_t>> o;
    for (auto& [k, v] : m_) { auto& p = o[k]; for (int64_t s = from_s; s < to_s; s++) { auto& c = v[size_t(s % DEPTH)]; if (c.s == s) { p.first += c.total; p.second += c.errors; } } }
    return o;
  }
 private:
  std::mutex mu_; std::map<std::string, std::vector<Sec>> m_;
};
