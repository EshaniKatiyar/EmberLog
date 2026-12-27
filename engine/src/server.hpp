// HTTP and WebSocket API, live tail, alerting loop, file and Docker sources.
#pragma once
#define CPPHTTPLIB_OPENSSL_SUPPORT  // the web app is usually behind https
#define CPPHTTPLIB_THREAD_POOL_COUNT 16
#define CPPHTTPLIB_THREAD_POOL_MAX_COUNT 256
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>
#include <malloc.h>
#include <condition_variable>
#include <set>
#include <unordered_map>
#include "../third_party/httplib.h"
#include "../third_party/json.hpp"
#include "detect.hpp"
#include "gen.hpp"
#include "query.hpp"
using json = nlohmann::json;

struct Config {
  fs::path data = "data"; int port = 7700; std::string secret, web_url, docker_sock; size_t segment = 64u << 20; uint64_t retain_bytes = 0; bool demo = false;
  std::vector<std::pair<std::string, std::string>> tails;  // path, service
};
inline std::string hex(const unsigned char* p, size_t n) { static const char* d = "0123456789abcdef"; std::string o; for (size_t i = 0; i < n; i++) { o += d[p[i] >> 4]; o += d[p[i] & 15]; } return o; }
inline std::string sha256(sv s) { unsigned char h[32]; SHA256(reinterpret_cast<const unsigned char*>(s.data()), s.size(), h); return hex(h, 32); }
inline std::string hmac(sv key, sv s) { unsigned char h[32]; unsigned n = 32; HMAC(EVP_sha256(), key.data(), int(key.size()), reinterpret_cast<const unsigned char*>(s.data()), s.size(), h, &n); return hex(h, 32); }
inline bool same(sv a, sv b) { return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0; }
inline std::string dump(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// Bounded lock-free queue (Vyukov): many producers, one consumer.
template <class T, size_t N> class Ring {
  static_assert((N & (N - 1)) == 0);
  struct Cell { std::atomic<size_t> seq; T v; };
 public:
  Ring() : c_(new Cell[N]) { for (size_t i = 0; i < N; i++) c_[i].seq.store(i, std::memory_order_relaxed); }
  bool push(T&& v) {
    size_t p = head_.load(std::memory_order_relaxed);
    while (true) {
      Cell& c = c_[p & (N - 1)]; auto d = intptr_t(c.seq.load(std::memory_order_acquire)) - intptr_t(p);
      if (d == 0) { if (head_.compare_exchange_weak(p, p + 1, std::memory_order_relaxed)) { c.v = std::move(v); c.seq.store(p + 1, std::memory_order_release); return true; } }
      else if (d < 0) return false;
      else p = head_.load(std::memory_order_relaxed);
    }
  }
  bool pop(T& o) {  // move-construct out of the cell: assigning would leave a string's old buffer behind in the ring
    Cell& c = c_[tail_ & (N - 1)]; if (c.seq.load(std::memory_order_acquire) != tail_ + 1) return false;
    T t(std::move(c.v)); std::swap(o, t); c.seq.store(tail_ + N, std::memory_order_release); tail_++; return true;
  }
 private:
  std::unique_ptr<Cell[]> c_; alignas(64) std::atomic<size_t> head_{0}; alignas(64) size_t tail_ = 0;
};

class Server {
 public:
  explicit Server(Config c) : cfg_(std::move(c)), store_(cfg_.data, cfg_.segment) { while (!cfg_.web_url.empty() && cfg_.web_url.back() == '/') cfg_.web_url.pop_back(); store_.retain_bytes = cfg_.retain_bytes; }
  void stop() { quit_ = true; http_.stop(); }

  int run() {
    mallopt(M_ARENA_MAX, 2); mallopt(M_MMAP_THRESHOLD, 256 << 10); mallopt(M_TRIM_THRESHOLD, 1 << 20);  // give freed request buffers back to the system at once
    store_.on_line = [this](sv l, const Rec& r, const std::string& svc) { counters_.add(svc, r.ts, r.lvl >= ERROR_); if (clients_n_) fan_out(l, r, svc); };
    std::vector<std::jthread> th; if (cfg_.demo) backfill();
    routes();
    th.emplace_back([this] { writer(); }); th.emplace_back([this] { boot(); alert_loop(); }); th.emplace_back([this] { event_loop(); });
    for (auto& t : cfg_.tails) th.emplace_back([this, t] { tail_file(t.first, t.second); });
    if (!cfg_.docker_sock.empty()) th.emplace_back([this] { docker_loop(); });
    if (cfg_.demo) th.emplace_back([this] { demo_loop(); });
    fprintf(stderr, "emberlog listening on :%d, data in %s\n", cfg_.port, cfg_.data.c_str());
    bool ok = http_.listen("0.0.0.0", cfg_.port) || quit_; quit_ = true; ev_cv_.notify_all(); if (!ok) fprintf(stderr, "could not listen on port %d\n", cfg_.port); return ok ? 0 : 1;
  }

 private:
  struct Batch { std::string data, svc; };
  static inline const Rule BASE{"base", "", "*", "spike", 4, 10, 1, 1, 5, 0};  // tracks each service's usual error rate for the overview
  static constexpr size_t MAX_QUEUED = 32u << 20;

  // ---- ingest ----
  bool enqueue(std::string&& d, const std::string& svc) {
    size_t n = d.size(); if (queued_ + n > MAX_QUEUED) return false;
    queued_ += n; if (!ring_.push({std::move(d), svc})) { queued_ -= n; return false; }
    return true;
  }
  void enqueue_wait(std::string&& d, const std::string& svc) { while (!quit_ && !enqueue(std::move(d), svc)) nap(10); }
  static void nap(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
  void writer() {
    Batch b; int64_t tick = now_ms(), maint = tick; uint64_t pl = 0, pb = 0;
    while (!quit_) {
      try {
        bool got = false; for (int i = 0; i < 64 && ring_.pop(b); i++) { got = true; store_.append(b.data, b.svc); queued_ -= b.data.size(); std::string().swap(b.data); }
        if (!got) nap(5);
        int64_t t = now_ms();
        if (t - tick >= 2000) { double s = double(t - tick) / 1000; uint64_t l = store_.stats.lines, y = store_.stats.bytes; lps_ = double(l - pl) / s; bps_ = double(y - pb) / s; pl = l; pb = y; tick = t; }
        if (t - maint > 30000) { store_.maintain(); malloc_trim(0); maint = t; }
      } catch (std::exception& e) { queued_ -= std::min(queued_.load(), b.data.size()); if (write_error_.exchange(true) == false) fprintf(stderr, "write error: %s\n", e.what()); nap(500); }
    }
  }
  void tail_file(std::string path, std::string svc) {  // plain reads: another process may truncate this file at any time
    auto mark = cfg_.data / ("tail-" + sha256(path).substr(0, 16)); uint64_t off = 0, ino = 0;
    if (FILE* f = fopen(mark.c_str(), "r")) { unsigned long long a = 0, b = 0; if (fscanf(f, "%llu %llu", &a, &b) == 2) { ino = a; off = b; } fclose(f); }
    std::vector<char> buf(1u << 20); std::string rest; int fd = -1;
    while (!quit_) {
      struct stat st{}; bool have = stat(path.c_str(), &st) == 0;
      if (have && (fd < 0 || st.st_ino != ino || uint64_t(st.st_size) < off)) {
        if (fd >= 0 && st.st_ino != ino) for (ssize_t k; (k = pread(fd, buf.data(), buf.size(), off_t(off))) > 0; off += uint64_t(k)) rest.append(buf.data(), size_t(k));  // finish the rotated file
        if (st.st_ino != ino || uint64_t(st.st_size) < off) { off = 0; if (!rest.empty()) { enqueue_wait(std::move(rest), svc); rest.clear(); } }
        if (fd >= 0) close(fd);
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC); ino = st.st_ino;
      }
      ssize_t k = fd < 0 ? 0 : pread(fd, buf.data(), buf.size(), off_t(off));
      if (k <= 0) { nap(200); continue; }
      off += uint64_t(k); rest.append(buf.data(), size_t(k)); size_t nl = rest.rfind('\n');
      if (nl == std::string::npos && rest.size() < MAX_LINE) continue;
      std::string full = nl == std::string::npos ? std::exchange(rest, "") : rest.substr(0, nl + 1); if (nl != std::string::npos) rest.erase(0, nl + 1);
      enqueue_wait(std::move(full), svc);
      if (FILE* f = fopen(mark.c_str(), "w")) { fprintf(f, "%llu %llu", static_cast<unsigned long long>(ino), static_cast<unsigned long long>(off - rest.size())); fclose(f); }
    }
    if (fd >= 0) close(fd);
  }
  std::unique_ptr<httplib::Client> docker() const { auto c = std::make_unique<httplib::Client>(cfg_.docker_sock); c->set_address_family(AF_UNIX); c->set_default_headers({{"Host", "docker"}}); return c; }
  void docker_loop() {
    std::mutex mu; std::set<std::string> on; std::vector<std::jthread> th;  // threads last, so they are joined before what they use goes away
    while (!quit_) {
      if (auto r = docker()->Get("/containers/json"); r && r->status == 200) try {
        for (auto& c : json::parse(r->body)) {
          std::string id = c.at("Id"), name = c.at("Names").at(0); if (!name.empty() && name[0] == '/') name.erase(0, 1);
          { std::lock_guard l(mu); if (!on.insert(id).second) continue; }
          th.emplace_back([this, id, name, &mu, &on] { docker_follow(id, name); std::lock_guard l(mu); on.erase(id); });
        }
      } catch (std::exception& e) { fprintf(stderr, "docker: %s\n", e.what()); }
      for (int i = 0; i < 50 && !quit_; i++) nap(100);
    }
  }
  void docker_follow(const std::string& id, const std::string& name) {
    auto c = docker(); bool tty = false; if (auto r = c->Get("/containers/" + id + "/json"); r && r->status == 200) tty = json::parse(r->body, nullptr, false).value("/Config/Tty"_json_pointer, false);
    c->set_read_timeout(5, 0); std::string in; int64_t since = now_ms() / 1000;
    while (!quit_) {
      auto r = c->Get("/containers/" + id + "/logs?follow=1&stdout=1&stderr=1&since=" + std::to_string(since), [&](const char* d, size_t n) {
        in.append(d, n); std::string out;
        if (tty) { size_t nl = in.rfind('\n'); if (nl != std::string::npos) { out = in.substr(0, nl + 1); in.erase(0, nl + 1); } }
        else while (in.size() >= 8) {  // 8-byte frame header: stream, 0,0,0, big-endian length
          auto* u = reinterpret_cast<const unsigned char*>(in.data()); size_t len = size_t(u[4]) << 24 | size_t(u[5]) << 16 | size_t(u[6]) << 8 | u[7];
          if (in.size() < 8 + len) break;
          out.append(in, 8, len); if (!out.empty() && out.back() != '\n') out += '\n';
          in.erase(0, 8 + len);
        }
        if (!out.empty()) { enqueue_wait(std::move(out), name); since = now_ms() / 1000; }
        return !quit_.load();
      });
      if (!r && r.error() == httplib::Error::Read) { in.clear(); auto s = c->Get("/containers/" + id + "/json"); if (s && s->status == 200 && json::parse(s->body, nullptr, false).value("/State/Running"_json_pointer, true)) continue; }
      return;
    }
  }

  // ---- live tail ----
  struct Client { Query q; std::mutex mu; std::condition_variable cv; std::deque<std::string> out; size_t bytes = 0; uint64_t dropped = 0; };
  static std::string hit_json(sv line, int64_t ts, const std::string& seq, int lvl, sv svc) {
    return dump({{"ts", ts}, {"seq", seq}, {"level", LEVEL_NAME[lvl]}, {"service", svc}, {"line", line}});
  }
  void fan_out(sv l, const Rec& r, const std::string& svc) {
    std::lock_guard g(cl_mu_); std::string j;
    for (auto& c : clients_) {
      if (!c->q.match(l, r, svc)) continue;
      if (j.empty()) j = hit_json(l, r.ts, "t" + std::to_string(++tail_seq_), r.lvl, svc);
      std::lock_guard k(c->mu);
      if (c->out.size() >= 2000 || c->bytes + j.size() > (4u << 20)) { c->dropped++; dropped_++; continue; }  // a slow tab loses lines; the engine never grows
      c->out.push_back(j); c->bytes += j.size(); if (c->out.size() == 1) c->cv.notify_one();
    }
  }
  bool ticket_ok(const std::string& t) {
    size_t a = t.find('.'), b = t.rfind('.'); if (a == std::string::npos || a == b) return false;
    if (!same(hmac(cfg_.secret, "tail." + t.substr(0, b)), t.substr(b + 1))) return false;
    int64_t exp = atoll(t.c_str()), now = now_ms(); if (exp < now || exp > now + 120000) return false;
    std::lock_guard l(cl_mu_); std::erase_if(used_, [&](auto& p) { return p.second < now; }); return used_.emplace(t.substr(0, b), exp).second;
  }
  void tail_ws(const httplib::Request& req, httplib::ws::WebSocket& ws) {
    auto c = std::make_shared<Client>();
    if (!ticket_ok(req.get_param_value("ticket"))) { ws.send(R"({"error":"This live-tail ticket is invalid or already used."})"); return; }
    try { c->q = Query::parse(req.get_param_value("q")); } catch (std::exception& e) { ws.send(dump({{"error", e.what()}})); return; }
    { std::lock_guard l(cl_mu_); if (clients_.size() >= 100) { ws.send(R"({"error":"Too many live tails are open."})"); return; } clients_.push_back(c); clients_n_++; }
    while (!quit_ && ws.is_open()) {
      std::deque<std::string> o; uint64_t d;
      { std::unique_lock l(c->mu); c->cv.wait_for(l, std::chrono::seconds(5), [&] { return !c->out.empty(); }); o.swap(c->out); c->bytes = 0; d = c->dropped; }
      std::string m = "{\"dropped\":" + std::to_string(d) + ",\"lines\":["; for (size_t i = 0; i < o.size(); i++) { if (i) m += ','; m += o[i]; } m += "]}";
      if (!ws.send(m)) break;
      nap(80);  // batch what arrives in between
    }
    std::lock_guard l(cl_mu_); std::erase(clients_, c); clients_n_--;
  }

  // ---- alerts ----
  void apply(const json& j) {
    std::lock_guard l(cfg_mu_);
    if (j.contains("tokens")) { tokens_.clear(); for (auto& t : j["tokens"]) tokens_.insert(t.get<std::string>()); }
    if (j.contains("rules")) { rules_.clear(); for (auto& r : j["rules"]) rules_.push_back(rule(r)); std::erase_if(det_, [&](auto& p) { for (auto& r : rules_) if (p.first.first == r.id) return false; if (p.second.firing) push_event("resolve", p.first.second, Rule{p.first.first, "", "*", "spike", 0, 5, 1, 1, 1, 0}, p.second, now_ms(), 0, 0, "Rule was changed or removed"); return true; }); }
    if (j.contains("retention")) { store_.retain_bytes = cfg_.retain_bytes ? std::min<uint64_t>(cfg_.retain_bytes, j["retention"].value("max_mb", 0ull) ? j["retention"].value("max_mb", 0ull) << 20 : UINT64_MAX) : j["retention"].value("max_mb", 0ull) << 20; store_.retain_ms = j["retention"].value("max_hours", int64_t(0)) * 3600'000; }
    configured_ = true;
  }
  static Rule rule(const json& j) {
    Rule r; r.id = j.value("id", ""); r.name = j.value("name", ""); r.service = j.value("service", "*"); r.mode = j.value("mode", "spike"); r.threshold = j.value("threshold", 4.0);
    r.window_s = std::clamp(j.value("window_s", 5), 1, 300); r.n = std::clamp(j.value("n", 3), 1, 20); r.k = std::clamp(j.value("k", 2), 1, r.n); r.min_count = std::max(1, j.value("min_count", 20)); r.cooldown_s = std::max(0, j.value("cooldown_s", 120)); return r;
  }
  httplib::Client web() const { httplib::Client c(cfg_.web_url); c.set_connection_timeout(5); c.set_read_timeout(30); c.set_default_headers({{"x-engine-secret", cfg_.secret}}); return c; }
  void boot() {  // the disk may be new after a restart, so rules and tokens always come from the web app
    for (int wait = 1000; !quit_ && !cfg_.web_url.empty(); wait = std::min(wait * 2, 30000)) {
      try {
        auto c = web(); auto r = c.Get(cfg_.demo ? "/api/engine/config?boot=demo" : "/api/engine/config?boot=1");
        if (r && r->status == 200) { apply(json::parse(r->body)); if (cfg_.demo) replay(); learn(); fprintf(stderr, "loaded rules and tokens from %s\n", cfg_.web_url.c_str()); return; }
        std::string why = r ? "it answered " + std::to_string(r->status) + (r->status == 401 ? " (ENGINE_SECRET differs between the two)" : "") : httplib::to_string(r.error());
        fprintf(stderr, "cannot load rules from %s: %s; trying again\n", cfg_.web_url.c_str(), why.c_str());
      } catch (std::exception& e) { fprintf(stderr, "cannot load rules from WEB_URL \"%s\": %s; trying again\n", cfg_.web_url.c_str(), e.what()); }
      for (int i = 0; i < wait / 100 && !quit_; i++) nap(100);
    }
  }
  void push_event(const char* type, const std::string& svc, const Rule& r, Detector& d, int64_t t, uint64_t total, uint64_t errors, const char* note = "") {
    if (!strcmp(type, "fire")) d.fire_id = sha256(r.id + svc + std::to_string(t) + std::to_string(now_ms())).substr(0, 24);
    std::lock_guard l(ev_mu_); if (events_.size() > 1000) events_.pop_front();
    events_.push_back({{"type", type}, {"id", d.fire_id}, {"rule_id", r.id}, {"rule", r.name}, {"service", svc}, {"ts", t}, {"rate", d.rate}, {"baseline", d.mean}, {"z", d.z}, {"total", total}, {"errors", errors}, {"window_s", r.window_s}, {"note", note}, {"quiet", replaying_.load()}});
    ev_cv_.notify_one();
  }
  void alert_loop() {
    int64_t last = now_ms() / 1000 - 3;
    while (!quit_) {
      nap(200); int64_t s = now_ms() / 1000 - 2;  // two seconds of grace for late lines
      for (int64_t e = std::max(last + 1, s - 60); e <= s; e++) {
        std::lock_guard l(cfg_mu_);
        if (e % 10 == 0) for (auto& [svc, p] : counters_.window(e - 10, e)) { base_[svc].step(BASE, e * 1000, p.first, p.second); }
        for (auto& r : rules_) if (e % r.window_s == 0) for (auto& [svc, p] : counters_.window(e - r.window_s, e)) {
          if (r.service != "*" && r.service != svc) continue;
          auto& d = det_[{r.id, svc}]; auto ev = d.step(r, e * 1000, p.first, p.second);
          if (ev != Detector::NONE) push_event(ev == Detector::FIRE ? "fire" : "resolve", svc, r, d, e * 1000, p.first, p.second);
        }
      }
      last = std::max(last, s);
    }
  }
  void event_loop() {  // delivers incidents to the web app; keeps trying until it answers
    int wait = 500; bool pending = false; int64_t next = 0;
    while (!quit_) {
      json batch = json::array();
      { std::unique_lock l(ev_mu_); ev_cv_.wait_for(l, std::chrono::milliseconds(1000), [&] { return quit_ || !events_.empty(); }); for (auto& e : events_) batch.push_back(e); }
      if (quit_ || cfg_.web_url.empty() || (batch.empty() && !(pending && now_ms() > next))) continue;
      httplib::Result r; try { r = web().Post("/api/engine/events", dump(batch), "application/json"); } catch (std::exception&) {}  // boot() reports a bad address
      if (r && r->status == 200) { std::lock_guard l(ev_mu_); for (size_t i = 0; i < batch.size() && !events_.empty(); i++) events_.pop_front(); pending = json::parse(r->body, nullptr, false).value("pending", 0) > 0; next = now_ms() + 10000; wait = 500; }
      else { nap(wait); wait = std::min(wait * 2, 15000); }
    }
  }
  // Runs a rule over stored history. Used by the rule preview and the demo's first incident.
  struct Fired { std::string svc; int64_t from, to; Detector d; uint64_t total, errors; };
  std::vector<Fired> preview(const Rule& r, int64_t from, int64_t to, std::map<std::string, Detector>* end = nullptr) {
    int64_t w = r.window_s * 1000LL; from = from / w * w; uint32_t nb = uint32_t(std::clamp<int64_t>((to - from) / w, 1, 20000));
    Opts o; o.from = from; o.to = from + int64_t(nb) * w; o.limit = 0; o.buckets = nb; o.by_service = true; auto res = run_query(store_.snapshot(), Query::parse(r.service == "*" ? "" : "service:" + r.service), o);
    std::vector<Fired> out;
    for (auto& [svc, a] : res.svcs) { Detector d; for (uint32_t b = 0; b < nb; b++) { auto e = d.step(r, from + int64_t(b + 1) * w, a.tb[b], a.eb[b]); if (e == Detector::FIRE) out.push_back({svc, from + int64_t(b + 1) * w, 0, d, a.tb[b], a.eb[b]}); if (e == Detector::RESOLVE) out.back().to = from + int64_t(b + 1) * w; } if (end) (*end)[svc] = d; }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.from < b.from; }); return out;
  }

  // ---- demo ----
  void backfill() {
    if (store_.snapshot().front()->n > 0) return;
    Generator g(42); std::string b; int64_t now = now_ms(), a = now - 3600'000;
    for (int64_t t = a; t < now; t += 50) { bool f = t > now - 38 * 60000 && t < now - 34 * 60000; g.trace(t, f ? "payments" : "", b); if (b.size() > (1u << 20)) { store_.append(b, ""); b.clear(); } }
    store_.append(b, "");
  }
  // Learns what is normal from the last half hour of stored logs, so alerts work from the first second after a restart.
  void learn() {
    std::vector<Rule> rs; { std::lock_guard l(cfg_mu_); rs = rules_; } rs.push_back(BASE); int64_t to = now_ms() - 60000;
    for (auto& r : rs) {
      std::map<std::string, Detector> m; preview(r, to - 1800'000, to, &m); std::lock_guard l(cfg_mu_);
      for (auto& [svc, d] : m) { d.firing = false; d.last.clear(); d.calm = 0; if (r.id == BASE.id) base_[svc] = d; else det_[{r.id, svc}] = d; }
    }
  }
  void replay() {
    std::vector<Rule> rs; { std::lock_guard l(cfg_mu_); rs = rules_; }
    replaying_ = true;
    for (auto& r : rs) for (auto& f : preview(r, now_ms() - 3600'000, now_ms())) if (f.to) { push_event("fire", f.svc, r, f.d, f.from, f.total, f.errors); push_event("resolve", f.svc, r, f.d, f.to, 0, 0); }
    replaying_ = false;
  }
  void demo_loop() {
    Generator g{uint64_t(now_ms())}; std::string b;
    while (!quit_) { std::string f; { std::lock_guard l(cfg_mu_); if (now_ms() < fault_until_) f = fault_; } g.trace(now_ms(), f, b); enqueue(std::move(b), ""); b.clear(); nap(50); }
  }

  // ---- API ----
  static int64_t num(const httplib::Request& q, const char* k, int64_t d) { return q.has_param(k) ? atoll(q.get_param_value(k).c_str()) : d; }
  static void send(httplib::Response& r, const json& j, int status = 200) { r.status = status; r.set_content(dump(j), "application/json"); }
  static long mem_kb(const char* key) { FILE* f = fopen("/proc/self/status", "r"); if (!f) return 0; char l[256]; long v = 0; while (fgets(l, sizeof l, f)) if (!strncmp(l, key, strlen(key))) v = atol(l + strlen(key) + 1); fclose(f); return v; }
  static json hits_json(const Result& r) { json a = json::array(); for (auto& h : r.hits) a.push_back({{"ts", h.ts}, {"seq", std::to_string(h.seq)}, {"level", LEVEL_NAME[h.lvl]}, {"service", h.svc}, {"line", h.line}}); return a; }
  Opts opts(const httplib::Request& q) {
    Opts o; o.to = num(q, "to", now_ms() + 1); o.from = num(q, "from", o.to - 3600'000); if (o.from >= o.to) throw std::invalid_argument("The time range is empty.");
    o.limit = uint32_t(std::clamp<int64_t>(num(q, "limit", 200), 0, 2000)); o.buckets = uint32_t(std::clamp<int64_t>(num(q, "buckets", 0), 0, 500));
    if (q.has_param("before_ts")) { o.before_ts = num(q, "before_ts", 0); o.before_seq = strtoull(q.get_param_value("before_seq").c_str(), nullptr, 10); }
    std::string skip = q.get_param_value("disable"); o.bloom = skip.find("bloom") == std::string::npos; o.postings = skip.find("index") == std::string::npos; o.prune = skip.find("blocks") == std::string::npos; return o;
  }
  struct CancelSlot { Server* s; std::string key; std::shared_ptr<std::atomic<bool>> f; ~CancelSlot() { if (key.empty()) return; std::lock_guard l(s->can_mu_); auto i = s->can_.find(key); if (i != s->can_.end() && i->second == f) s->can_.erase(i); } };
  void routes() {
    http_.new_task_queue = [] { return new httplib::ThreadPool(16, 256); };
    http_.set_socket_options([](auto s) { int on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on); });  // no port sharing: a second engine must fail to start
    http_.set_payload_max_length(16u << 20); http_.set_keep_alive_timeout(30); http_.set_tcp_nodelay(true);
    http_.set_pre_routing_handler([this](const httplib::Request& q, httplib::Response& r) {
      if (q.path == "/healthz" || q.path == "/ingest" || q.path == "/tail") return httplib::Server::HandlerResponse::Unhandled;
      if (same(q.get_header_value("x-engine-secret"), cfg_.secret)) return httplib::Server::HandlerResponse::Unhandled;
      send(r, {{"error", "Unauthorised"}}, 401); return httplib::Server::HandlerResponse::Handled;
    });
    http_.set_exception_handler([](const auto&, auto& r, std::exception_ptr p) { try { std::rethrow_exception(p); } catch (std::invalid_argument& e) { send(r, {{"error", e.what()}}, 400); } catch (json::exception&) { send(r, {{"error", "Bad JSON"}}, 400); } catch (std::exception& e) { send(r, {{"error", e.what()}}, 500); } });
    http_.Get("/healthz", [this](const auto&, auto& r) { send(r, {{"ok", !write_error_}, {"configured", configured_.load()}}); });
    http_.WebSocket("/tail", [this](const httplib::Request& q, httplib::ws::WebSocket& ws) { tail_ws(q, ws); });
    http_.Post("/ingest", [this](const httplib::Request& q, httplib::Response& r, const httplib::ContentReader& read) {  // streamed, so curl's default form type is not parsed as a form
      std::string a = q.get_header_value("Authorization"); bool ok = false; if (a.rfind("Bearer ", 0) == 0) { std::string h = sha256(sv(a).substr(7)); std::lock_guard l(cfg_mu_); ok = tokens_.count(h); }
      if (!ok) return send(r, {{"error", "Unknown or revoked ingest token"}}, 401);
      std::string body; body.reserve(std::min<size_t>(strtoull(q.get_header_value("Content-Length").c_str(), nullptr, 10), 16u << 20)); if (!read([&](const char* d, size_t n) { if (body.size() + n > (16u << 20)) return false; body.append(d, n); return true; })) return send(r, {{"error", "Send at most 16 MB per request"}}, 413);
      size_t lines = size_t(std::count(body.begin(), body.end(), '\n')) + (!body.empty() && body.back() != '\n');
      if (!enqueue(std::move(body), q.get_param_value("service"))) { r.set_header("Retry-After", "1"); rejected_++; return send(r, {{"error", "Buffer full, retry shortly"}}, 429); }
      send(r, {{"accepted", lines}}, 202);
    });
    http_.Get("/query", [this](const auto& q, auto& r) {
      auto t = Query::parse(q.get_param_value("q")); auto o = opts(q); o.by_service = q.has_param("by_service"); if (t.has_regex) o.deadline_ms = 10000;
      CancelSlot slot{this, q.get_param_value("cancel_key"), std::make_shared<std::atomic<bool>>(false)}; o.cancel = slot.f;
      if (!slot.key.empty()) { std::lock_guard l(can_mu_); auto& c = can_[slot.key]; if (c) *c = true; c = slot.f; }
      auto x = run_query(store_.snapshot(), t, o);
      if (x.cancelled) return send(r, {{"error", "Cancelled by a newer search"}, {"cancelled", true}}, 409);
      { std::lock_guard l(can_mu_); recent_.push_back({now_ms(), x.ms}); while (recent_.size() > 500) recent_.pop_front(); }
      json hist = json::array(); for (auto& b : x.hist) hist.push_back(b);
      json j{{"hits", hits_json(x)}, {"more", x.more}, {"from", o.from}, {"to", o.to}, {"hist", hist}, {"matched", x.matched}, {"timed_out", x.timed_out}, {"stats", {{"ms", x.ms}, {"segments", x.segments}, {"scanned", x.scanned}, {"skip_time", x.skip_time}, {"skip_meta", x.skip_meta}, {"skip_bloom", x.skip_bloom}, {"skip_index", x.skip_index}, {"blocks", x.blocks}, {"bytes", x.bytes_scanned}}}};
      if (o.by_service) { json s = json::object(); for (auto& [k, a] : x.svcs) s[k] = {{"total", a.total}, {"errors", a.errors}, {"eb", a.eb}, {"tb", a.tb}}; j["services"] = s; }
      send(r, j);
    });
    http_.Get("/patterns", [this](const auto& q, auto& r) {  // groups error messages, and marks those absent from the period before
      auto t = Query::parse(q.get_param_value("q") + " level:ERROR,FATAL"); auto o = opts(q); o.limit = 20000; o.buckets = 0; int64_t prior = num(q, "prior", 1800'000);
      struct P { uint64_t n = 0; Hit first; }; std::map<std::pair<std::string, std::string>, P> m; std::set<std::pair<std::string, std::string>> old;
      auto key = [](const Hit& h) { auto p = parse_line(h.line); return std::pair{h.svc, pattern_of(p.ok && !p.msg.empty() ? p.msg : sv(h.line))}; };
      auto cur = run_query(store_.snapshot(), t, o); for (auto& h : cur.hits) { auto& p = m[key(h)]; p.n++; p.first = h; }
      auto b = o; b.from = o.from - prior; b.to = o.from; for (auto& h : run_query(store_.snapshot(), t, b).hits) old.insert(key(h));
      std::vector<std::pair<std::pair<std::string, std::string>, P>> v(m.begin(), m.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& c) { return a.second.n > c.second.n; }); if (v.size() > 50) v.resize(50);
      json a = json::array(); for (auto& [k, p] : v) a.push_back({{"service", k.first}, {"pattern", k.second}, {"count", p.n}, {"new", !old.count(k)}, {"first", {{"ts", p.first.ts}, {"line", p.first.line}}}});
      send(r, {{"patterns", a}, {"errors", cur.hits.size()}, {"sampled", cur.more}});
    });
    http_.Get("/suggest", [this](const auto& q, auto& r) {
      std::string f = q.get_param_value("field"), p = q.get_param_value("prefix"); std::set<std::string> out; auto segs = store_.snapshot();
      if (f == "service") { for (auto& s : segs) for (auto& n : s->services()) if (n.rfind(p, 0) == 0) out.insert(n); }
      else if (f == "level") { for (int i = 1; i < NLEVELS; i++) if (std::string(LEVEL_NAME[i]).rfind(p, 0) == 0) out.insert(LEVEL_NAME[i]); }
      else for (size_t k = 0; k < std::min<size_t>(3, segs.size()); k++) { auto& s = segs[segs.size() - 1 - k]; uint32_t n = s->n, step = std::max(1u, n / 700); for (uint32_t i = 0; i < n && out.size() < 400; i += step) each_field(s->line(i), [&](sv a, sv v) { sv c = f.empty() ? a : a == sv(f) ? v : sv(); if (!c.empty() && c.size() < 80 && c.substr(0, p.size()) == p) out.emplace(c); }); }
      json a = json::array(); for (auto& s : out) if (a.size() < 20) a.push_back(s);
      send(r, a);
    });
    http_.Get("/services", [this](const auto&, auto& r) {
      int64_t e = now_ms() / 1000 - 1; auto w = counters_.window(e - 60, e); std::lock_guard l(cfg_mu_); json a = json::object();
      for (auto& [k, p] : w) { bool f = false; for (auto& [dk, d] : det_) f |= dk.second == k && d.firing; a[k] = {{"total", p.first}, {"errors", p.second}, {"usual", base_.count(k) ? base_[k].mean : 0.0}, {"firing", f}}; }
      send(r, a);
    });
    http_.Get("/stats", [this](const auto&, auto& r) {
      auto segs = store_.snapshot(); uint64_t disk = 0, lines = 0; int64_t oldest = INT64_MAX; for (auto& s : segs) { disk += s->sealed ? s->disk : s->raw_len.load(); lines += s->n; oldest = std::min(oldest, s->mn.load()); }
      double slow = 0; { std::lock_guard l(can_mu_); int64_t cut = now_ms() - 3600'000; for (auto& [t, ms] : recent_) if (t > cut) slow = std::max(slow, ms); }
      send(r, {{"lines_per_s", lps_.load()}, {"bytes_per_s", bps_.load()}, {"private_kb", mem_kb("RssAnon")}, {"mapped_kb", mem_kb("RssFile")}, {"segments", segs.size()}, {"stored_lines", lines}, {"disk_bytes", disk}, {"oldest", oldest == INT64_MAX ? 0 : oldest}, {"received", store_.stats.lines.load()}, {"unparsed", store_.stats.unparsed.load()}, {"truncated", store_.stats.truncated.load()}, {"dropped", dropped_.load()}, {"rejected", rejected_.load()}, {"queued_bytes", queued_.load()}, {"tails", clients_n_.load()}, {"slowest_ms", slow}, {"uptime_s", (now_ms() - start_) / 1000}, {"write_error", write_error_.load()}, {"demo", cfg_.demo}});
    });
    http_.Put("/config", [this](const auto& q, auto& r) { apply(json::parse(q.body)); send(r, {{"ok", true}}); });
    http_.Post("/preview", [this](const auto& q, auto& r) {
      auto j = json::parse(q.body); int64_t to = j.value("to", now_ms() - 2000), from = j.value("from", to - 3600'000); json a = json::array();
      for (auto& f : preview(rule(j.at("rule")), from, to)) a.push_back({{"service", f.svc}, {"from", f.from}, {"to", f.to ? f.to : to}, {"rate", f.d.rate}, {"baseline", f.d.mean}});
      send(r, {{"fires", a}, {"from", from}, {"to", to}});
    });
    http_.Post("/demo/fault", [this](const auto& q, auto& r) {
      if (!cfg_.demo) return send(r, {{"error", "The fault button only works in demo mode."}}, 404);
      auto j = json::parse(q.body); std::string s = j.value("service", "payments"); auto& v = Generator::services(); if (std::find(v.begin(), v.end(), s) == v.end()) throw std::invalid_argument("Unknown demo service");
      std::lock_guard l(cfg_mu_); fault_ = s; fault_until_ = now_ms() + std::clamp(j.value("seconds", 45), 5, 120) * 1000LL; send(r, {{"service", s}, {"until", fault_until_}});
    });
  }

  Config cfg_; Store store_; Counters counters_; httplib::Server http_; Ring<Batch, 4096> ring_; std::atomic<size_t> queued_{0};
  std::atomic<bool> quit_{false}, write_error_{false}, configured_{false}; std::atomic<double> lps_{0}, bps_{0}; std::atomic<uint64_t> dropped_{0}, rejected_{0}; std::atomic<int> clients_n_{0};
  std::mutex cl_mu_, cfg_mu_, ev_mu_, can_mu_; std::vector<std::shared_ptr<Client>> clients_; std::map<std::string, int64_t> used_; uint64_t tail_seq_ = 0;
  std::set<std::string> tokens_; std::vector<Rule> rules_; std::map<std::pair<std::string, std::string>, Detector> det_; std::map<std::string, Detector> base_;
  std::deque<json> events_; std::condition_variable ev_cv_; std::map<std::string, std::shared_ptr<std::atomic<bool>>> can_; std::deque<std::pair<int64_t, double>> recent_;
  std::string fault_; int64_t fault_until_ = 0, start_ = now_ms(); std::atomic<bool> replaying_{false};
};