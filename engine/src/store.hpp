// Segments on disk. A segment is raw log bytes (.log) plus an index file (.idx) written once when it is sealed.
#pragma once
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <vector>
#include "parse.hpp"
namespace fs = std::filesystem;

struct Rec { int64_t ts; uint32_t off, len; uint16_t svc; uint8_t lvl, raw; uint32_t pad; };
static_assert(sizeof(Rec) == 24);
struct Block { int64_t mn, mx; uint64_t svcs; uint32_t lvls, pad; };
constexpr uint32_t BLOCK = 1024, MAX_LINES = 1u << 20, MAX_LINE = 1u << 20;
constexpr size_t MAX_BLOCKS = MAX_LINES / BLOCK;

struct IdxHeader { char magic[8]; uint32_t lines, blocks, svc_bytes, posts; uint64_t raw_len, bloom_words; int64_t mn, mx; uint64_t levels[NLEVELS]; };

struct Map {  // RAII mmap
  void* p = nullptr; size_t n = 0;
  Map() = default; Map(const Map&) = delete; Map& operator=(const Map&) = delete;
  ~Map() { if (p) munmap(p, n); }
  void anon(size_t sz) { n = sz; p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); chk(); }
  void file(int fd, size_t sz, bool w) { n = sz; if (!n) return; p = mmap(nullptr, n, w ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0); chk(); }
  void chk() { if (p == MAP_FAILED) { p = nullptr; throw std::runtime_error("mmap failed"); } }
};

inline uint64_t mix64(uint64_t x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ull; return x ^ (x >> 33); }
struct Bloom {  // 10 bits per key, 7 probes: about 1% false positives
  const uint64_t* w = nullptr; uint64_t words = 0;
  static uint64_t size_for(size_t keys) { return std::max<uint64_t>(1, (keys * 10 + 63) / 64); }
  template <class F> static bool probe(uint32_t h, uint64_t bits, F&& f) {
    uint64_t m = mix64(h), a = uint32_t(m), b = (m >> 32) | 1;
    for (int i = 0; i < 7; i++) if (!f((a + uint64_t(i) * b) % bits)) return false;
    return true;
  }
  static void add(std::vector<uint64_t>& v, uint32_t h) { probe(h, v.size() * 64, [&](uint64_t b) { v[b >> 6] |= 1ull << (b & 63); return true; }); }
  bool maybe(uint32_t h) const { return !words || probe(h, words * 64, [&](uint64_t b) { return (w[b >> 6] >> (b & 63)) & 1; }); }
};

struct Segment {
  uint64_t id = 0; fs::path base; bool sealed = false; int64_t created = now_ms();
  Map mraw, mrec, mblk, midx;
  const char* raw = nullptr; const Rec* rec = nullptr; const Block* blk = nullptr;
  std::atomic<uint32_t> n{0};               // lines visible to readers; release-stored by the writer
  std::atomic<uint64_t> raw_len{0};
  std::atomic<int64_t> mn{INT64_MAX}, mx{INT64_MIN};
  Bloom bloom; const uint32_t* post_hash = nullptr; const uint16_t* post_blk = nullptr; uint32_t posts = 0;
  mutable std::mutex svc_mu; std::vector<std::string> svcs; size_t disk = 0;
  std::vector<std::string> services() const { std::lock_guard l(svc_mu); return svcs; }
  sv line(uint32_t i) const { return {raw + rec[i].off, rec[i].len}; }
  uint32_t blocks() const { return (n.load(std::memory_order_acquire) + BLOCK - 1) / BLOCK; }
  static fs::path name(const fs::path& dir, uint64_t id) { char b[32]; snprintf(b, sizeof b, "seg-%010llu", static_cast<unsigned long long>(id)); return dir / b; }

  static std::shared_ptr<Segment> open(const fs::path& base, uint64_t id) {
    auto s = std::make_shared<Segment>(); s->id = id; s->base = base; s->sealed = true;
    auto load = [](const fs::path& p, Map& m) {
      int fd = ::open(p.c_str(), O_RDONLY); if (fd < 0) throw std::runtime_error("open " + p.string());
      struct stat st{}; fstat(fd, &st);
      try { m.file(fd, size_t(st.st_size), false); } catch (...) { close(fd); throw; }
      close(fd);
    };
    load(base.string() + ".idx", s->midx); load(base.string() + ".log", s->mraw);
    if (s->midx.n < sizeof(IdxHeader)) throw std::runtime_error("short index");
    auto* h = static_cast<const IdxHeader*>(s->midx.p);
    if (memcmp(h->magic, "EMBER01", 8)) throw std::runtime_error("bad index");
    const char* p = static_cast<const char*>(s->midx.p) + sizeof *h;
    size_t need = sizeof *h + h->lines * sizeof(Rec) + h->blocks * sizeof(Block) + h->bloom_words * 8 + size_t(h->posts) * 6 + h->svc_bytes;
    if (need != s->midx.n || h->raw_len != s->mraw.n) throw std::runtime_error("truncated segment");
    s->rec = reinterpret_cast<const Rec*>(p); p += h->lines * sizeof(Rec);
    s->blk = reinterpret_cast<const Block*>(p); p += h->blocks * sizeof(Block);
    s->bloom = {reinterpret_cast<const uint64_t*>(p), h->bloom_words}; p += h->bloom_words * 8;
    s->post_hash = reinterpret_cast<const uint32_t*>(p); p += size_t(h->posts) * 4;
    s->post_blk = reinterpret_cast<const uint16_t*>(p); p += size_t(h->posts) * 2;
    s->posts = h->posts;
    for (const char* e = p + h->svc_bytes; p < e;) { s->svcs.emplace_back(p, strnlen(p, size_t(e - p))); p += s->svcs.back().size() + 1; }
    s->raw = static_cast<const char*>(s->mraw.p); s->raw_len = h->raw_len; s->mn = h->mn; s->mx = h->mx; s->n = h->lines;
    s->disk = s->midx.n + s->mraw.n;
    return s;
  }
};
using SegPtr = std::shared_ptr<Segment>;

class Store {
 public:
  struct Stats { std::atomic<uint64_t> lines{0}, bytes{0}, unparsed{0}, truncated{0}; } stats;
  std::atomic<uint64_t> retain_bytes{0}; std::atomic<int64_t> retain_ms{0};
  // Called by the writer for every stored line.
  std::function<void(sv line, const Rec&, const std::string& svc)> on_line;

  Store(fs::path dir, size_t seg_bytes = 64u << 20) : dir_(std::move(dir)), cap_(seg_bytes) {
    fs::create_directories(dir_);
    std::vector<std::pair<uint64_t, bool>> found;
    for (auto& e : fs::directory_iterator(dir_)) {
      auto f = e.path().filename().string();
      if (f.rfind("seg-", 0) == 0 && e.path().extension() == ".log") {
        uint64_t id = std::stoull(f.substr(4)); found.push_back({id, fs::exists(dir_ / (f.substr(0, f.size() - 4) + ".idx"))});
        next_ = std::max(next_, id + 1);
      }
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> redo;
    for (auto [id, has] : found) {
      auto b = Segment::name(dir_, id);
      if (has) try { segs_.push_back(Segment::open(b, id)); continue; } catch (std::exception& e) { fprintf(stderr, "segment %llu: %s, rebuilding\n", static_cast<unsigned long long>(id), e.what()); }
      redo.push_back(b);
    }
    open_active();
    for (auto& b : redo) {  // unsealed at last shutdown: read it back through the normal path
      int fd = ::open((b.string() + ".log").c_str(), O_RDONLY); struct stat st{}; fstat(fd, &st);
      { Map m; m.file(fd, size_t(st.st_size), false); close(fd);
        sv all(static_cast<const char*>(m.p), m.n); append(all.substr(0, std::min(all.find('\0'), all.size())), ""); }
      fs::remove(b.string() + ".log"); fs::remove(b.string() + ".idx");
    }
  }
  ~Store() { try { seal(false); } catch (...) {} }

  // Single writer. Splits a batch into lines and stores each one.
  void append(sv data, sv default_service) {
    while (!data.empty()) {
      size_t nl = data.find('\n'); sv l = data.substr(0, nl);
      data.remove_prefix(nl == sv::npos ? data.size() : nl + 1);
      if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
      if (l.empty()) continue;
      if (l.size() > MAX_LINE) { l = l.substr(0, MAX_LINE); stats.truncated++; }
      add(l, default_service);
    }
  }
  void seal(bool reopen = true) {
    if (!act_) return;
    uint32_t n = act_->n;
    if (n == 0) { if (!reopen) { auto b = act_->base; act_.reset(); fs::remove(b.string() + ".log"); } return; }
    flush_block();
    // Postings are gathered per block. Merge them one slice of the hash space at a time, which keeps the peak memory low.
    std::vector<uint32_t> ph; std::vector<uint16_t> pb; ph.reserve(post_.size()); pb.reserve(post_.size()); size_t distinct = 0;
    { std::vector<uint64_t> part; std::vector<size_t> at(post_at_.begin(), post_at_.end()); post_at_.push_back(post_.size());
      for (uint64_t top = 0; top < 32; top++) {
        part.clear();
        for (size_t k = 0; k < at.size(); k++) for (; at[k] < post_at_[k + 1] && (post_[at[k]] >> 27) == top; at[k]++) part.push_back((uint64_t(post_[at[k]]) << 16) | k);
        std::sort(part.begin(), part.end());
        for (uint64_t x : part) { uint32_t w = uint32_t(x >> 16); if (ph.empty() || ph.back() != w) distinct++; ph.push_back(w); pb.push_back(uint16_t(x)); }
      } }
    std::vector<uint64_t> bloom(Bloom::size_for(distinct)); for (size_t i = 0; i < ph.size(); i++) if (!i || ph[i] != ph[i - 1]) Bloom::add(bloom, ph[i]);
    std::string names; for (auto& s : act_->svcs) { names += s; names += '\0'; }
    IdxHeader h{}; memcpy(h.magic, "EMBER01", 8); h.lines = n; h.blocks = act_->blocks(); h.svc_bytes = uint32_t(names.size()); h.posts = uint32_t(ph.size());
    h.raw_len = act_->raw_len; h.bloom_words = bloom.size(); h.mn = act_->mn; h.mx = act_->mx; memcpy(h.levels, lvl_, sizeof lvl_);
    auto base = act_->base; if (truncate((base.string() + ".log").c_str(), off_t(h.raw_len))) throw std::runtime_error("truncate failed");
    auto tmp = base.string() + ".tmp"; FILE* f = fopen(tmp.c_str(), "wb"); if (!f) throw std::runtime_error("cannot write index");
    bool ok = true; auto w = [&](const void* p, size_t b) { ok &= b == 0 || fwrite(p, 1, b, f) == b; };
    w(&h, sizeof h); w(act_->rec, n * sizeof(Rec)); w(act_->blk, h.blocks * sizeof(Block)); w(bloom.data(), bloom.size() * 8); w(ph.data(), ph.size() * 4); w(pb.data(), pb.size() * 2); w(names.data(), names.size());
    ok &= fclose(f) == 0; if (!ok) throw std::runtime_error("disk full while sealing");
    fs::rename(tmp, base.string() + ".idx");
    auto s = Segment::open(base, act_->id);
    { std::unique_lock l(mu_); if (!segs_.empty() && segs_.back() == act_) segs_.back() = s; else segs_.push_back(s); act_.reset(); }
    if (reopen) { open_active(); retain(); }
  }
  void maintain() { if (act_ && act_->n && now_ms() - act_->created > 3600'000) seal(); else retain(); }
  void retain() {
    std::unique_lock l(mu_); uint64_t total = 0; for (auto& s : segs_) total += s->sealed ? s->disk : s->raw_len.load();
    int64_t cut = retain_ms ? now_ms() - retain_ms : INT64_MIN;
    while (segs_.size() > 1 && segs_.front()->sealed && ((retain_bytes && total > retain_bytes) || segs_.front()->mx < cut)) {
      auto s = segs_.front(); total -= s->disk; segs_.erase(segs_.begin());
      fs::remove(s->base.string() + ".log"); fs::remove(s->base.string() + ".idx");  // running queries keep their mapping
    }
  }
  std::vector<SegPtr> snapshot() const { std::shared_lock l(mu_); return segs_; }

 private:
  void open_active() {
    auto s = std::make_shared<Segment>(); s->id = next_++; s->base = Segment::name(dir_, s->id);
    int fd = ::open((s->base.string() + ".log").c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644); if (fd < 0) throw std::runtime_error("cannot create segment");
    size_t sz = cap_ + MAX_LINE + 1;
    if (posix_fallocate(fd, 0, off_t(sz))) { close(fd); throw std::runtime_error("not enough disk for a new segment"); }  // reserve now, so a full disk is an error, not a crash
    s->mraw.file(fd, sz, true); close(fd);
    s->mrec.anon(MAX_LINES * sizeof(Rec)); s->mblk.anon(MAX_BLOCKS * sizeof(Block));
    s->raw = static_cast<char*>(s->mraw.p); s->rec = static_cast<Rec*>(s->mrec.p); s->blk = static_cast<Block*>(s->mblk.p);
    ids_.clear(); post_.clear(); post_at_.clear(); memset(lvl_, 0, sizeof lvl_); last_svc_.clear(); if (seen_.empty()) seen_.assign(1u << 17, 0);
    std::unique_lock l(mu_); act_ = s; segs_.push_back(s);
  }
  uint16_t svc_id(sv s) {
    if (s == last_svc_ && !ids_.empty()) return last_id_;
    auto it = ids_.find(s);
    if (it == ids_.end()) {
      if (ids_.size() >= 65535) return 65534;
      std::lock_guard l(act_->svc_mu); act_->svcs.emplace_back(s.substr(0, s.find('\0'))); it = ids_.emplace(std::string(s), uint16_t(act_->svcs.size() - 1)).first;
    }
    last_svc_ = it->first; return last_id_ = it->second;
  }
  void add(sv l, sv dsvc) {
    if (act_->raw_len + l.size() + 1 > cap_ + MAX_LINE || act_->raw_len >= cap_ || act_->n >= MAX_LINES) seal();
    Parsed p = parse_line(l); Segment& s = *act_; uint32_t i = s.n.load(std::memory_order_relaxed); uint64_t off = s.raw_len.load(std::memory_order_relaxed);
    if (p.ts < 0) p.ts = p.ok || !last_ts_ ? now_ms() : last_ts_;  // a stack-trace line belongs with the line before it
    last_ts_ = p.ts;
    if (p.service.empty()) p.service = dsvc.empty() ? sv("unknown") : dsvc;
    char* dst = static_cast<char*>(s.mraw.p) + off; memcpy(dst, l.data(), l.size()); dst[l.size()] = '\n';
    Rec r{p.ts, uint32_t(off), uint32_t(l.size()), svc_id(p.service), p.lvl, uint8_t(!p.ok), 0};
    static_cast<Rec*>(s.mrec.p)[i] = r;
    uint32_t b = i / BLOCK; if (i % BLOCK == 0) { if (b) flush_block(); cur_ = {INT64_MAX, INT64_MIN, 0, 0, 0}; serial_++; post_at_.push_back(post_.size()); }
    cur_.mn = std::min(cur_.mn, r.ts); cur_.mx = std::max(cur_.mx, r.ts); cur_.svcs |= 1ull << (r.svc & 63); cur_.lvls |= 1u << r.lvl; lvl_[r.lvl]++;
    if (r.ts < s.mn) s.mn = r.ts;
    if (r.ts > s.mx) s.mx = r.ts;
    each_token(l, [&](uint32_t h) {  // remember each token once per block
      uint64_t key = (uint64_t(h) << 32) | serial_; size_t k = h & (seen_.size() - 1);
      if (seen_[k] == key) return;
      seen_[k] = key; post_.push_back(h);
    });
    s.raw_len.store(off + l.size() + 1, std::memory_order_relaxed); s.n.store(i + 1, std::memory_order_release);
    stats.lines++; stats.bytes += l.size() + 1; if (!p.ok) stats.unparsed++;
    if (on_line) on_line(sv(dst, l.size()), r, last_svc_);
  }
  void flush_block() {
    uint32_t n = act_->n; if (!n) return;
    static_cast<Block*>(act_->mblk.p)[(n - 1) / BLOCK] = cur_;
    auto from = post_.begin() + long(post_at_.back()); std::sort(from, post_.end());
    post_.erase(std::unique(from, post_.end()), post_.end());
  }
  fs::path dir_; size_t cap_; uint64_t next_ = 1; mutable std::shared_mutex mu_; std::vector<SegPtr> segs_; SegPtr act_;
  std::map<std::string, uint16_t, std::less<>> ids_; std::string last_svc_; uint16_t last_id_ = 0; int64_t last_ts_ = 0;
  Block cur_{}; uint64_t lvl_[NLEVELS]{}; std::vector<uint32_t> post_; std::vector<size_t> post_at_; std::vector<uint64_t> seen_; uint32_t serial_ = 0;
};
