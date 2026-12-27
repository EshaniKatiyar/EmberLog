// Query language, segment skipping and scanning.
//   service:payments level:ERROR,WARN trace_id:abc status:5*   field filters (comma = or, trailing * = prefix)
//   timeout            whole-token match, uses the Bloom filter and postings
//   "card declined"    substring match
//   /timed? out/i      regular expression (RE2, linear time)
//   -anything          excludes it
#pragma once
#include <re2/re2.h>
#include <bitset>
#include <future>
#include <optional>
#include <thread>
#include "store.hpp"

struct Term {
  enum Kind { SERVICE, LEVEL, FIELD, TOKEN, PHRASE, REGEX } kind; bool neg = false; std::string text; std::vector<std::string> vals;
  uint32_t mask = 0; std::vector<uint32_t> hashes; std::shared_ptr<re2::RE2> re;
};
inline bool val_match(sv v, const std::vector<std::string>& opts) {
  for (sv o : opts) if (!o.empty() && o.back() == '*' ? v.substr(0, o.size() - 1) == o.substr(0, o.size() - 1) : v == o) return true;
  return false;
}
inline const char* find_token(const char* p, const char* e, sv t) {
  for (const char* b = p; (p = find_bytes(p, e, t)); p++)
    if ((p == b || !is_tok(p[-1]) || !is_tok(t.front())) && (p + t.size() == e || !is_tok(p[t.size()]) || !is_tok(t.back()))) return p;
  return nullptr;
}

// The longest piece of plain text that every match of a regex must contain, or "" when that is not obvious.
inline std::string regex_literal(sv r) {
  if (r.find_first_of("(|") != sv::npos) return "";
  std::string best, cur; auto end = [&] { if (cur.size() > best.size()) best = cur; cur.clear(); };
  for (size_t i = 0; i < r.size(); i++) {
    char c = r[i];
    if (c == '\\') { end(); if (i + 1 < r.size() && strchr("pPxQ", r[i + 1])) return ""; i++; }
    else if (c == '[') { end(); i++; if (i < r.size() && r[i] == '^') i++; if (i < r.size() && r[i] == ']') i++; while (i < r.size() && r[i] != ']') i += r[i] == '\\' ? 2 : 1; if (i + 1 < r.size() && r.substr(i + 1).find(']') != sv::npos) return best.empty() ? "" : best; }
    else if (c == '{') { if (!cur.empty()) cur.pop_back(); end(); while (i < r.size() && r[i] != '}') i++; }
    else if (c == '?' || c == '*') { if (!cur.empty()) cur.pop_back(); end(); }
    else if (is_tok(c) || c == ' ' || c == '-' || c == '=' || c == ':' || c == ',') cur += c;
    else end();
  }
  end(); return best;
}

struct Query {
  std::vector<Term> terms; std::string needle; bool has_regex = false, slow = false;
  static Query parse(sv q) {  // throws std::invalid_argument with a message for the user
    Query r; size_t i = 0;
    auto until = [&](char c) { std::string o; for (i++; i < q.size() && q[i] != c; i++) { if (q[i] == '\\' && i + 1 < q.size() && q[i + 1] == c) i++; o += q[i]; } if (i >= q.size()) throw std::invalid_argument(std::string("Missing closing ") + c); i++; return o; };
    while (true) {
      while (i < q.size() && isspace(static_cast<unsigned char>(q[i]))) i++;
      if (i >= q.size()) break;
      Term t; if (q[i] == '-' && i + 1 < q.size() && !isspace(static_cast<unsigned char>(q[i + 1]))) { t.neg = true; i++; }
      if (q[i] == '"') { t.kind = Term::PHRASE; t.text = until('"'); if (t.text.empty()) continue; }
      else if (q[i] == '/' && q.find('/', i + 1) != sv::npos) {
        t.kind = Term::REGEX; t.text = until('/'); re2::RE2::Options o; o.set_log_errors(false); o.set_max_mem(8 << 20);
        if (i < q.size() && q[i] == 'i') { o.set_case_sensitive(false); i++; }
        t.re = std::make_shared<re2::RE2>(t.text, o); if (!t.re->ok()) throw std::invalid_argument("Bad regex: " + t.re->error());
        r.has_regex = true; if (!t.neg && t.re->options().case_sensitive()) if (auto lit = regex_literal(t.text); lit.size() > r.needle.size()) r.needle = lit;
      } else {
        size_t b = i; while (i < q.size() && !isspace(static_cast<unsigned char>(q[i])) && q[i] != ':') i++;
        if (i < q.size() && q[i] == ':' && i > b && i + 1 < q.size() && !isspace(static_cast<unsigned char>(q[i + 1]))) {
          t.text = std::string(q.substr(b, i - b)); i++;
          std::string v; if (q[i] == '"') t.vals.push_back(until('"')); else { while (i < q.size() && !isspace(static_cast<unsigned char>(q[i]))) v += q[i++]; size_t a = 0; while (a <= v.size()) { size_t c = std::min(v.find(',', a), v.size()); if (c > a) t.vals.push_back(v.substr(a, c - a)); a = c + 1; } }
          std::erase(t.vals, ""); if (t.vals.empty()) continue;
          if (t.text == "service" || t.text == "svc") t.kind = Term::SERVICE;
          else if (t.text == "level") { t.kind = Term::LEVEL; for (auto& x : t.vals) t.mask |= 1u << (x == "OTHER" ? OTHER : parse_level(x)); }
          else t.kind = Term::FIELD;
        } else { while (i < q.size() && !isspace(static_cast<unsigned char>(q[i]))) i++; t.kind = Term::TOKEN; t.text = std::string(q.substr(b, i - b)); }
      }
      if (!t.neg) {
        auto hashes = [&](sv s, bool ends) {  // only tokens that must appear whole in the line
          size_t a = 0, z = s.size(); if (!ends) { while (a < z && is_tok(s[a])) a++; while (z > a && is_tok(s[z - 1])) z--; }
          each_token(s.substr(a, z - a), [&](uint32_t h) { t.hashes.push_back(h); });
        };
        sv lit; if (t.kind == Term::TOKEN) { hashes(t.text, true); lit = t.text; }
        if (t.kind == Term::PHRASE) { hashes(t.text, false); lit = t.text; }
        if (t.kind == Term::FIELD && t.vals.size() == 1 && t.vals[0].back() != '*' && t.vals[0].find_first_of("\"\\") == std::string::npos) { hashes(t.vals[0], true); lit = t.vals[0]; }
        if (lit.size() > r.needle.size()) r.needle = lit;
      }
      if (t.kind == Term::FIELD || t.kind == Term::TOKEN || t.kind == Term::PHRASE || t.kind == Term::REGEX) r.slow = true;
      r.terms.push_back(std::move(t));
    }
    return r;
  }
  bool text_match(sv l) const {
    for (auto& t : terms) {
      bool m = true;
      switch (t.kind) {
        case Term::TOKEN: m = find_token(l.data(), l.data() + l.size(), t.text); break;
        case Term::PHRASE: m = find_bytes(l.data(), l.data() + l.size(), t.text); break;
        case Term::REGEX: m = re2::RE2::PartialMatch(re2::StringPiece(l.data(), l.size()), *t.re); break;
        case Term::FIELD: m = false; each_field(l, [&](sv k, sv v) { if (k == t.text && val_match(v, t.vals)) m = true; }); break;
        default: continue;
      }
      if (m == t.neg) return false;
    }
    return true;
  }
  bool match(sv l, const Rec& r, sv svc) const {  // one live line
    for (auto& t : terms) {
      if (t.kind == Term::LEVEL && bool((t.mask >> r.lvl) & 1) == t.neg) return false;
      if (t.kind == Term::SERVICE && val_match(svc, t.vals) == t.neg) return false;
    }
    return !slow || text_match(l);
  }
};

struct Hit { int64_t ts; uint64_t seq; uint8_t lvl; std::string svc, line; };
struct Opts {
  int64_t from = 0, to = INT64_MAX; uint32_t limit = 200, buckets = 0; bool by_service = false, bloom = true, postings = true, prune = true;
  int64_t before_ts = INT64_MAX; uint64_t before_seq = UINT64_MAX; int64_t deadline_ms = 30000; unsigned threads = 0; std::shared_ptr<std::atomic<bool>> cancel;
};
struct SvcAgg { uint64_t total = 0, errors = 0; std::vector<uint32_t> tb, eb; };
struct Result {
  std::vector<Hit> hits; std::vector<std::array<uint64_t, NLEVELS>> hist; std::map<std::string, SvcAgg> svcs; uint64_t matched = 0, bytes_scanned = 0;
  uint32_t segments = 0, scanned = 0, skip_time = 0, skip_meta = 0, skip_bloom = 0, skip_index = 0, blocks = 0; bool timed_out = false, cancelled = false, more = false; double ms = 0;
  std::string error;
};

namespace detail {
struct Ref { int64_t ts; uint64_t seq; const Segment* s; uint32_t i; bool operator>(const Ref& o) const { return ts != o.ts ? ts > o.ts : seq > o.seq; } };
struct Local { std::vector<Ref> heap; std::vector<std::array<uint64_t, NLEVELS>> hist; std::map<std::string, SvcAgg> svcs; Result st; };

inline void scan(const Segment& s, const Query& q, const Opts& o, Local& L, const std::function<bool()>& stop) {
  const uint32_t n = s.n.load(std::memory_order_acquire); if (!n) return;
  if (s.mx < o.from || s.mn >= o.to) { L.st.skip_time++; return; }
  const bool count = o.buckets > 0, paging = o.before_ts != INT64_MAX; const uint64_t base = s.id << 32;
  if (!count && L.heap.size() >= o.limit && s.mx < L.heap.front().ts) { L.st.skip_time++; return; }
  auto names = s.services(); std::vector<char> ok(names.size(), 1); uint32_t lv = (1u << NLEVELS) - 1; uint64_t sm = 0;
  for (auto& t : q.terms) {
    if (t.kind == Term::LEVEL) lv &= t.neg ? ~t.mask : t.mask;
    if (t.kind == Term::SERVICE) for (size_t i = 0; i < names.size(); i++) if (val_match(names[i], t.vals) == t.neg) ok[i] = 0;
  }
  bool any = false; for (size_t i = 0; i < ok.size(); i++) if (ok[i]) { any = true; sm |= 1ull << (i & 63); }
  if (!any || !lv) { L.st.skip_meta++; return; }
  const bool all_svc = std::find(ok.begin(), ok.end(), 0) == ok.end();
  std::bitset<MAX_BLOCKS> want; bool use_index = false;
  if (s.sealed) {
    for (auto& t : q.terms) for (uint32_t h : t.hashes) if (o.bloom && !s.bloom.maybe(h)) { L.st.skip_bloom++; return; }
    if (o.postings && s.posts) {
      want.set();
      for (auto& t : q.terms) for (uint32_t h : t.hashes) {
        auto [a, z] = std::equal_range(s.post_hash, s.post_hash + s.posts, h); std::bitset<MAX_BLOCKS> w;
        for (auto* p = a; p != z; ++p) w.set(s.post_blk[p - s.post_hash]);
        want &= w; use_index = true;
      }
      if (use_index && want.none()) { L.st.skip_index++; return; }
    }
  }
  const double bw = count ? double(o.to - o.from) / o.buckets : 1; std::vector<SvcAgg> agg(o.by_service ? names.size() : 0);
  if (o.by_service) for (auto& a : agg) { a.tb.assign(o.buckets, 0); a.eb.assign(o.buckets, 0); }
  auto cheap = [&](const Rec& r) { return r.ts >= o.from && r.ts < o.to && (lv >> r.lvl & 1) && (all_svc || r.svc >= ok.size() || ok[r.svc]); };
  auto take = [&](uint32_t i, const Rec& r) {
    if (count) {
      size_t b = std::min<size_t>(size_t(double(r.ts - o.from) / bw), o.buckets - 1); L.hist[b][r.lvl]++;
      if (o.by_service && r.svc < agg.size()) { auto& a = agg[r.svc]; a.total++; a.tb[b]++; if (r.lvl >= ERROR_) { a.errors++; a.eb[b]++; } }
    }
    L.st.matched++;
    if (!o.limit) return;
    Ref x{r.ts, base | i, &s, i};
    if (paging && (x.ts > o.before_ts || (x.ts == o.before_ts && x.seq >= o.before_seq))) return;
    if (L.heap.size() < o.limit) { L.heap.push_back(x); std::push_heap(L.heap.begin(), L.heap.end(), std::greater<>()); }
    else if (x > L.heap.front()) { std::pop_heap(L.heap.begin(), L.heap.end(), std::greater<>()); L.heap.back() = x; std::push_heap(L.heap.begin(), L.heap.end(), std::greater<>()); }
  };
  L.st.scanned++; const uint32_t nb = (n + BLOCK - 1) / BLOCK;
  for (uint32_t bi = 0; bi < nb; bi++) {
    const uint32_t b = nb - 1 - bi, lo = b * BLOCK, hi = std::min(n, lo + BLOCK);
    if (use_index && !want[b]) continue;
    if (o.prune && (s.sealed || hi < n)) {
      const Block& k = s.blk[b]; if (k.mx < o.from || k.mn >= o.to || !(k.lvls & lv) || !(k.svcs & sm)) continue;
      if (!count && L.heap.size() >= o.limit && k.mx < L.heap.front().ts) continue;
    }
    if (stop()) break;
    L.st.blocks++;
    if (!q.needle.empty()) {
      const char *p = s.raw + s.rec[lo].off, *e = s.raw + s.rec[hi - 1].off + s.rec[hi - 1].len; L.st.bytes_scanned += uint64_t(e - p); uint32_t i = lo;
      while (p < e && (p = find_bytes(p, e, q.needle))) {
        uint32_t off = uint32_t(p - s.raw); i = uint32_t(std::upper_bound(s.rec + i, s.rec + hi, off, [](uint32_t a, const Rec& r) { return a < r.off; }) - s.rec) - 1;
        const Rec& r = s.rec[i]; if (cheap(r) && q.text_match(s.line(i))) take(i, r);
        p = s.raw + r.off + r.len + 1;
      }
    } else for (uint32_t i = lo; i < hi; i++) {
      const Rec& r = s.rec[i]; if (!cheap(r)) continue;
      if (q.slow) { L.st.bytes_scanned += r.len; if ((i & 63) == 0 && stop()) break; if (!q.text_match(s.line(i))) continue; }
      take(i, r);
    }
  }
  for (size_t i = 0; i < agg.size(); i++) if (agg[i].total) {
    auto& d = L.svcs[names[i]]; d.tb.resize(o.buckets); d.eb.resize(o.buckets); d.total += agg[i].total; d.errors += agg[i].errors;
    for (uint32_t b = 0; b < o.buckets; b++) { d.tb[b] += agg[i].tb[b]; d.eb[b] += agg[i].eb[b]; }
  }
}
}  // namespace detail

inline Result run_query(const std::vector<SegPtr>& all, const Query& q, const Opts& o) {
  using clock = std::chrono::steady_clock; auto t0 = clock::now(); auto end = t0 + std::chrono::milliseconds(o.deadline_ms);
  auto segs = all; std::sort(segs.begin(), segs.end(), [](auto& a, auto& b) { return a->mx.load() > b->mx.load(); });
  std::atomic<bool> timed{false}; std::function<bool()> stop = [&] { if (o.cancel && *o.cancel) return true; if (clock::now() > end) timed = true; return timed.load(); };
  unsigned nt = std::min<unsigned>(o.threads ? o.threads : std::max(1u, std::thread::hardware_concurrency()), std::max<unsigned>(1, unsigned(segs.size())));
  std::vector<detail::Local> loc(nt); std::atomic<size_t> next{0};
  auto work = [&](unsigned t) { auto& L = loc[t]; L.hist.assign(o.buckets, {}); for (size_t i; (i = next++) < segs.size() && !stop();) detail::scan(*segs[i], q, o, L, stop); };
  { std::vector<std::jthread> th; for (unsigned t = 1; t < nt; t++) th.emplace_back(work, t); work(0); }
  Result r; r.hist.assign(o.buckets, {}); r.segments = uint32_t(segs.size()); std::vector<detail::Ref> refs;
  for (auto& L : loc) {
    refs.insert(refs.end(), L.heap.begin(), L.heap.end());
    for (uint32_t b = 0; b < o.buckets; b++) for (int l = 0; l < NLEVELS; l++) r.hist[b][size_t(l)] += L.hist[b][size_t(l)];
    for (auto& [k, a] : L.svcs) { auto& d = r.svcs[k]; d.tb.resize(o.buckets); d.eb.resize(o.buckets); d.total += a.total; d.errors += a.errors; for (uint32_t b = 0; b < o.buckets; b++) { d.tb[b] += a.tb[b]; d.eb[b] += a.eb[b]; } }
    auto& s = L.st; r.matched += s.matched; r.bytes_scanned += s.bytes_scanned; r.scanned += s.scanned; r.skip_time += s.skip_time; r.skip_meta += s.skip_meta; r.skip_bloom += s.skip_bloom; r.skip_index += s.skip_index; r.blocks += s.blocks;
  }
  std::sort(refs.begin(), refs.end(), std::greater<>()); if (refs.size() > o.limit) refs.resize(o.limit);
  r.more = o.limit && refs.size() == o.limit;
  for (auto& x : refs) { auto& rec = x.s->rec[x.i]; std::string svc; { std::lock_guard l(x.s->svc_mu); if (rec.svc < x.s->svcs.size()) svc = x.s->svcs[rec.svc]; } r.hits.push_back({x.ts, x.seq, rec.lvl, svc, std::string(x.s->line(x.i))}); }
  r.timed_out = timed; r.cancelled = o.cancel && *o.cancel; r.ms = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  return r;
}

// Collapses IDs and numbers so that similar messages share one pattern.
inline std::string pattern_of(sv m) {
  std::string o; size_t i = 0;
  while (i < m.size() && o.size() < 240) {
    if (!is_tok(m[i])) { o += m[i++]; continue; }
    size_t b = i; bool digit = false; for (; i < m.size() && is_tok(m[i]); i++) digit |= m[i] >= '0' && m[i] <= '9';
    if (!digit) o += m.substr(b, i - b);
    else if (o.size() >= 2 && o.back() == '-' && o[o.size() - 2] == '*') o.pop_back();  // uuid parts
    else o += '*';
  }
  return o;
}
