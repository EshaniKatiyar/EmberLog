// Unit tests: `emberlog_tests`. Search results are checked against a naive scan of the same lines.
#include <set>
#include <random>
#include "../src/detect.hpp"
#include "../src/gen.hpp"
#include "../src/query.hpp"
static int fails = 0, checks = 0;
#define CHECK(x) do { checks++; if (!(x)) { fails++; fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)
static fs::path tmp() { auto p = fs::temp_directory_path() / ("ember-" + std::to_string(std::random_device{}())); fs::remove_all(p); return p; }

static void parsing() {
  CHECK(parse_ts("2026-01-01T00:00:00.123Z") == 1767225600123); CHECK(parse_ts("2026-01-01T05:30:00+05:30") == 1767225600000); CHECK(parse_ts("1767225600") == 1767225600000);
  CHECK(parse_ts("1767225600123") == 1767225600123); CHECK(parse_ts("1767225600123456789") == 1767225600123); CHECK(parse_ts("yesterday") == -1); CHECK(parse_ts("2026-13-01T00:00:00Z") == -1);
  auto p = parse_line(R"({"ts":"2026-01-01T00:00:00Z","level":"error","service":"pay","ctx":{"level":"info","a":["}"]},"msg":"say \"hi\"","trace_id":"ab"})");
  CHECK(p.ok && p.lvl == ERROR_ && p.service == "pay" && p.msg == R"(say \"hi\")" && p.trace == "ab");
  p = parse_line(R"(time=2026-01-01T00:00:00Z level=warn service=auth msg="two words" n=3)"); CHECK(p.ok && p.lvl == WARN && p.msg == "two words" && p.service == "auth");
  CHECK(!parse_line("java.lang.NullPointerException at Foo.bar").ok); CHECK(!parse_line(R"({"ts":"2026)").ok); CHECK(!parse_line("").ok);
  sv h = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaneedlebbbb"; CHECK(find_bytes(h.data(), h.data() + h.size(), "needle") == h.data() + 28); CHECK(!find_bytes(h.data(), h.data() + h.size(), "needles"));
  CHECK(pattern_of("order 123 failed for 7f3a-22-9b in 30ms") == "order * failed for * in *");
}
static void literals() {
  auto L = [](sv r) { return regex_literal(r); };
  CHECK(L("declined for order 12\\d+5") == "declined for order 12"); CHECK(L("colou?r") == "colo"); CHECK(L("ab*c") == "a" || L("ab*c") == "c"); CHECK(L("(a|bcd)ef") == ""); CHECK(L("x{0,3}hello") == "hello"); CHECK(L("[abc]def") == "def"); CHECK(L("a.b") == "a"); CHECK(L("lost+found") == "lost" || L("lost+found") == "found");
}
static uint64_t count(const Store& s, const char* q, Opts o = {}) { o.limit = 50; o.buckets = 10; o.from = 0; o.to = 4102444800000; return run_query(s.snapshot(), Query::parse(q), o).matched; }
static void searching() {
  auto d = tmp(); std::string all; Generator g(7); int64_t t = 1767225600000; while (all.size() < 7'000'000) { g.trace(t, "", all); t += 40; }
  all += "stack trace line, no fields\n{\"broken\": \n";
  std::vector<sv> lines; for (sv r = all; !r.empty();) { size_t n = r.find('\n'); lines.push_back(r.substr(0, n)); r.remove_prefix(n + 1); }
  std::string trace; for (auto l : lines) if (l.find("payments") != sv::npos) { trace = std::string(parse_line(l).trace); break; }
  Store st(d, 2u << 20); st.append(all, "file");
  auto naive = [&](auto f) { uint64_t n = 0; for (auto l : lines) n += f(l); return n; };
  auto has = [](sv l, sv x) { return l.find(x) != sv::npos; };
  for (int pass = 0; pass < 4; pass++) {  // every combination of index switches must agree
    Opts o; o.bloom = pass & 1; o.postings = pass & 2;
    CHECK(count(st, "", o) == lines.size());
    CHECK(count(st, "service:payments level:ERROR", o) == naive([&](sv l) { return has(l, "\"service\":\"payments\"") && has(l, "\"level\":\"ERROR\""); }));
    CHECK(count(st, "ERR_CARD_DECLINED", o) == naive([&](sv l) { return has(l, "\"ERR_CARD_DECLINED\""); }));
    CHECK(count(st, "ERR_CARD", o) == 0); CHECK(count(st, "\"ERR_CARD\"", o) == naive([&](sv l) { return has(l, "ERR_CARD"); }));
    CHECK(count(st, "\"card declined for ord\"", o) == naive([&](sv l) { return has(l, "card declined for ord"); }));
    CHECK(count(st, "-service:gateway -level:INFO", o) == naive([&](sv l) { return !has(l, "\"service\":\"gateway\"") && !has(l, "\"level\":\"INFO\""); }));
    CHECK(count(st, ("trace_id:" + trace).c_str(), o) == naive([&](sv l) { return has(l, "\"trace_id\":\"" + trace + "\""); }));
    CHECK(count(st, "service:c*", o) == naive([&](sv l) { return has(l, "\"service\":\"c"); }));
    CHECK(count(st, "/declined for order 1\\d+/", o) == naive([&](sv l) { return has(l, "declined for order 1"); }));
    CHECK(count(st, "status:500", o) == naive([&](sv l) { return has(l, "\"status\":500"); }));
  }
  std::set<uint64_t> seen; Opts o; o.from = 0; o.to = INT64_MAX; o.limit = 200; int64_t prev = INT64_MAX; size_t got = 0; auto q = Query::parse("service:auth");
  for (int i = 0; i < 20; i++) { auto r = run_query(st.snapshot(), q, o); for (auto& h : r.hits) { CHECK(h.ts <= prev); prev = h.ts; seen.insert(h.seq); got++; } if (!r.more) break; o.before_ts = r.hits.back().ts; o.before_seq = r.hits.back().seq; }
  CHECK(seen.size() == got && got == 4000);
  for (const char* bad : {"\"open", "/(/", "msg:\"x"}) { bool threw = false; try { Query::parse(bad); } catch (std::invalid_argument&) { threw = true; } CHECK(threw); }
  CHECK(st.stats.unparsed == 2);
  st.retain_bytes = 6u << 20; size_t before = st.snapshot().size(); st.retain(); CHECK(st.snapshot().size() < before);
  fs::remove_all(d);
}
static void recovery() {
  auto d = tmp(), c = tmp(); { Store a(d, 1u << 20); std::string s; Generator g(3); for (int i = 0; i < 500; i++) g.trace(1767225600000 + i, "", s); a.append(s, ""); fs::copy(d, c, fs::copy_options::recursive); uint64_t n = count(a, ""); Store b(c, 1u << 20); CHECK(count(b, "") == n && n > 1000); }  // copy = state after a crash
  uint64_t n; { Store a(d, 1u << 20); n = count(a, ""); } { Store a(d, 1u << 20); CHECK(count(a, "") == n && n > 1000); }
  fs::remove_all(d); fs::remove_all(c);
}
static void concurrent() {  // readers must see a consistent store while the writer seals segments
  auto d = tmp(); Store st(d, 1u << 20); std::atomic<bool> done{false};
  std::jthread w([&] { Generator g(9); std::string s; for (int i = 0; i < 6000; i++) { g.trace(1767225600000 + i * 10, "", s); if (s.size() > 20000) { st.append(s, ""); s.clear(); } } done = true; });
  uint64_t last = 0; while (!done) { uint64_t n = count(st, ""), m = count(st, "service:auth"); CHECK(n >= last && m <= count(st, "")); last = n; }
  w.join(); fs::remove_all(d);
}
static void detecting() {
  Rule r; int64_t t = 0; auto run = [&](Detector& d, uint64_t n, uint64_t e) { return d.step(r, t += 5000, n, e); };
  Detector d; for (int i = 0; i < 50; i++) CHECK(run(d, 200, 2) == Detector::NONE);
  CHECK(run(d, 200, 100) == Detector::NONE); CHECK(run(d, 200, 100) == Detector::FIRE); CHECK(run(d, 200, 100) == Detector::NONE);
  int resolved = 0; for (int i = 0; i < 3; i++) resolved += run(d, 200, 2) == Detector::RESOLVE; CHECK(resolved == 1);
  int fires = 0; for (int i = 0; i < 10; i++) fires += run(d, 200, 100) == Detector::FIRE; CHECK(fires == 0);  // cooldown: 50 s of 120 s
  Detector lg; for (int i = 0; i < 50; i++) run(lg, 30, 0); int ends = 0; for (int i = 0; i < 120; i++) ends += run(lg, 27, 13 + i % 5) == Detector::RESOLVE; CHECK(ends == 0 && lg.firing);  // a ten-minute outage stays one incident
  Detector q; for (int i = 0; i < 50; i++) run(q, 30, 0); CHECK(run(q, 30, 1) == Detector::NONE); CHECK(run(q, 30, 1) == Detector::NONE);  // one stray error on a quiet service
  Detector few; for (int i = 0; i < 50; i++) run(few, 5, 0); for (int i = 0; i < 5; i++) CHECK(run(few, 5, 5) == Detector::NONE);  // below the minimum sample count
  std::mt19937 rng(1); std::binomial_distribution<int> b(100, 0.01); Detector n; int fp = 0; for (int i = 0; i < 17280 * 7; i++) fp += run(n, 100, uint64_t(b(rng))) == Detector::FIRE; CHECK(fp == 0);  // a week of steady noise
}
int main() { parsing(); literals(); searching(); recovery(); concurrent(); detecting(); printf("%d checks, %d failed\n", checks, fails); return fails != 0; }
