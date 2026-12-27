// Line parsing. Everything here returns views into the original bytes; nothing is copied.
#pragma once
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
using sv = std::string_view;

enum Level : uint8_t { OTHER, DEBUG, INFO, WARN, ERROR_, FATAL, NLEVELS };
inline const char* LEVEL_NAME[NLEVELS] = {"OTHER", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"};

inline int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

inline Level parse_level(sv s) {
  if (s.empty()) return OTHER;
  switch (s[0] | 32) {
    case 't': case 'd': return DEBUG;
    case 'i': case 'n': return INFO;
    case 'w': return WARN;
    case 'e': return ERROR_;
    case 'f': case 'c': case 'p': return FATAL;  // fatal, critical, panic
    default: return OTHER;
  }
}

inline int64_t days_from_civil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097LL + int64_t(yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}

// ISO-8601 or epoch in s/ms/us/ns. Returns -1 when it is neither.
inline int64_t parse_ts(sv s) {
  auto num = [&](size_t p, int n) -> int {
    if (p + n > s.size()) return -1;
    int v = 0;
    for (int i = 0; i < n; i++) { unsigned c = unsigned(s[p + i]) - '0'; if (c > 9) return -1; v = v * 10 + int(c); }
    return v;
  };
  if (s.size() >= 19 && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ')) {
    int y = num(0, 4), mo = num(5, 2), d = num(8, 2), h = num(11, 2), mi = num(14, 2), se = num(17, 2);
    if (y < 0 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60) return -1;
    int64_t ms = (days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se) * 1000;
    size_t p = 19;
    if (p < s.size() && (s[p] == '.' || s[p] == ',')) {
      int mult = 100;
      for (p++; p < s.size() && s[p] >= '0' && s[p] <= '9'; p++) { ms += (s[p] - '0') * mult; mult /= 10; }
    }
    if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
      int oh = num(p + 1, 2), om = num(p + 3 + (p + 3 < s.size() && s[p + 3] == ':'), 2);
      if (oh >= 0) ms -= (s[p] == '+' ? 1 : -1) * (oh * 60 + (om > 0 ? om : 0)) * 60000LL;
    }
    return ms;
  }
  if (s.empty() || s.size() > 20) return -1;
  int64_t v = 0; size_t digits = 0;
  for (char c : s) { if (c == '.') break; if (c < '0' || c > '9' || digits >= 18 + 1) return -1; if (digits < 18) v = v * 10 + (c - '0'); digits++; }
  if (digits < 9) return -1;
  if (digits <= 11) return v * 1000;
  if (digits <= 14) return v;
  if (digits <= 17) return v / 1000;
  return digits == 19 ? v / 100000 : v / 1000000;
}

// Calls f(key, value) for each top-level field. Returns false if the line is not a JSON object.
template <class F> bool each_json(sv s, F&& f) {
  const char *p = s.data(), *e = p + s.size();
  auto ws = [&] { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r')) p++; };
  auto str = [&](sv& out) {  // p is on the opening quote
    const char* b = ++p;
    while (true) {
      const char* q = p < e ? static_cast<const char*>(memchr(p, '"', size_t(e - p))) : nullptr;
      if (!q) return false;
      const char* t = q; while (t > b && t[-1] == '\\') t--;
      p = q + 1;
      if (((q - t) & 1) == 0) { out = sv(b, size_t(q - b)); return true; }
    }
  };
  ws(); if (p >= e || *p != '{') return false;
  p++; ws(); if (p < e && *p == '}') return true;
  while (p < e) {
    ws(); sv k, v;
    if (p >= e || *p != '"' || !str(k)) return false;
    ws(); if (p >= e || *p != ':') return false;
    p++; ws(); if (p >= e) return false;
    if (*p == '"') { if (!str(v)) return false; }
    else if (*p == '{' || *p == '[') {
      const char* b = p; int depth = 0;
      while (p < e) {
        if (*p == '"') { sv t; if (!str(t)) return false; continue; }
        if (*p == '{' || *p == '[') depth++;
        if ((*p == '}' || *p == ']') && --depth == 0) { p++; break; }
        p++;
      }
      if (depth) return false;
      v = sv(b, size_t(p - b));
    } else {
      const char* b = p; while (p < e && *p != ',' && *p != '}' && *p != ' ') p++;
      v = sv(b, size_t(p - b));
    }
    f(k, v); ws();
    if (p < e && *p == ',') { p++; continue; }
    return p < e && *p == '}';
  }
  return false;
}

template <class F> bool each_logfmt(sv s, F&& f) {
  size_t i = 0, n = s.size(); bool any = false;
  while (i < n) {
    while (i < n && s[i] == ' ') i++;
    size_t b = i; while (i < n && s[i] != '=' && s[i] != ' ' && s[i] != '"') i++;
    if (i >= n || s[i] != '=' || i == b) { while (i < n && s[i] != ' ') i++; continue; }
    sv k = s.substr(b, i - b); i++; sv v;
    if (i < n && s[i] == '"') {
      size_t q = ++i; while (i < n && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
      if (i > n) i = n;
      v = s.substr(q, i - q); if (i < n) i++;
    } else { size_t q = i; while (i < n && s[i] != ' ') i++; v = s.substr(q, i - q); }
    f(k, v); any = true;
  }
  return any;
}
template <class F> bool each_field(sv line, F&& f) { return !line.empty() && line[0] == '{' ? each_json(line, f) : each_logfmt(line, f); }

struct Parsed { int64_t ts = -1; Level lvl = OTHER; sv service, trace, msg; bool ok = false; };

inline Parsed parse_line(sv line) {
  Parsed r; bool known = false;
  auto field = [&](sv k, sv v) {
    if (k.empty()) return;
    switch (k[0]) {
      case 't':
        if (k == "ts" || k == "time" || k == "timestamp") { r.ts = parse_ts(v); known = true; }
        if (k == "trace_id" || k == "traceId" || k == "trace") r.trace = v;
        break;
      case '@': if (k == "@timestamp") { r.ts = parse_ts(v); known = true; } break;
      case 'l': if (k == "level" || k == "lvl") { r.lvl = parse_level(v); known = true; } break;
      case 's': if (k == "service" || k == "svc") { r.service = v; known = true; } else if (k == "severity") { r.lvl = parse_level(v); known = true; } break;
      case 'a': if (k == "app" && r.service.empty()) r.service = v; break;
      case 'm': if (k == "msg" || k == "message") { r.msg = v; known = true; } break;
    }
  };
  bool json = !line.empty() && line[0] == '{';
  bool good = json ? each_json(line, field) : each_logfmt(line, field);
  r.ok = good && known;
  if (!r.ok) r = Parsed{};
  return r;
}

// Tokens are runs of [A-Za-z0-9_].
inline constexpr auto TOK = [] { struct { bool t[256]{}; } a; for (int c = 0; c < 256; c++) a.t[c] = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; return a; }();
inline bool is_tok(char c) { return TOK.t[static_cast<unsigned char>(c)]; }
inline uint32_t hash_fin(uint64_t h) { h ^= h >> 32; h *= 0x9E3779B97F4A7C15ull; return uint32_t(h >> 32); }
template <class F> void each_token(sv s, F&& f) {
  const char *p = s.data(), *e = p + s.size();
  while (p < e) {
    while (p < e && !is_tok(*p)) p++;
    if (p == e) break;
    uint64_t h = 1469598103934665603ull;
    while (p < e && is_tok(*p)) h = (h ^ static_cast<unsigned char>(*p++)) * 1099511628211ull;
    f(hash_fin(h));
  }
}

// Substring search: compare the first and last byte 16 positions at a time, then confirm.
inline const char* find_bytes(const char* p, const char* e, sv n) {
  const size_t k = n.size();
  if (k == 0) return p;
  if (size_t(e - p) < k) return nullptr;
  if (k == 1) return static_cast<const char*>(memchr(p, n[0], size_t(e - p)));
#if defined(__SSE2__)
  const __m128i a = _mm_set1_epi8(n[0]), z = _mm_set1_epi8(n[k - 1]);
  for (; p + k - 1 + 16 <= e; p += 16) {
    __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + k - 1));
    unsigned m = unsigned(_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(x, a), _mm_cmpeq_epi8(y, z))));
    while (m) { int i = __builtin_ctz(m); if (memcmp(p + i + 1, n.data() + 1, k - 2) == 0) return p + i; m &= m - 1; }
  }
#endif
  return size_t(e - p) < k ? nullptr : static_cast<const char*>(memmem(p, size_t(e - p), n.data(), k));
}
