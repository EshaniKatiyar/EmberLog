#include <csignal>
#include <iostream>
#include "server.hpp"

static Server* g_server = nullptr;
static const char* USAGE = R"(emberlog serve                         run the engine (settings come from the environment, see README)
emberlog import DIR FILE...           load log files into a data directory
emberlog search DIR 'QUERY' [--limit N] [--count] [--disable bloom,index,blocks] [--repeat N] [--threads N] [--from MS] [--to MS]
emberlog gen MEGABYTES [SEED] [steady] write synthetic JSON logs to stdout
)";
static std::string env(const char* k, const char* d = "") { const char* v = getenv(k); return v && *v ? v : d; }

static int serve() {
  Config c; c.data = env("DATA_DIR", "data"); c.port = atoi(env("PORT", "7700").c_str()); c.secret = env("ENGINE_SECRET"); c.web_url = env("WEB_URL"); c.docker_sock = env("DOCKER_SOCK");
  c.segment = std::clamp<size_t>(strtoull(env("SEGMENT_MB", "64").c_str(), nullptr, 10), 1, 1024) << 20; c.retain_bytes = strtoull(env("RETAIN_MB", "0").c_str(), nullptr, 10) << 20; c.demo = env("DEMO") == "1";
  if (c.secret.size() < 16) { fprintf(stderr, "Set ENGINE_SECRET to at least 16 characters (openssl rand -hex 32).\n"); return 2; }
  std::string t = env("TAIL");  // path=service,path=service
  for (size_t a = 0; a < t.size();) { size_t z = std::min(t.find(',', a), t.size()); auto one = t.substr(a, z - a); size_t e = one.rfind('='); if (!one.empty()) c.tails.push_back({one.substr(0, e), e == std::string::npos ? fs::path(one).stem().string() : one.substr(e + 1)}); a = z + 1; }
  Server s(c); g_server = &s; auto h = [](int) { if (g_server) g_server->stop(); }; signal(SIGINT, h); signal(SIGTERM, h); signal(SIGPIPE, SIG_IGN); return s.run();
}
static int import_files(int n, char** a) {
  auto t0 = std::chrono::steady_clock::now(); Store st(a[0]); std::vector<char> buf(4u << 20); std::string rest;
  for (int i = 1; i < n; i++) {
    int fd = open(a[i], O_RDONLY); if (fd < 0) { perror(a[i]); return 1; }
    size_t have = 0;
    for (ssize_t k; (k = read(fd, buf.data() + have, buf.size() - have)) > 0;) {
      have += size_t(k); auto* nl = static_cast<char*>(memrchr(buf.data(), '\n', have)); if (!nl && have < buf.size()) continue;
      size_t use = nl ? size_t(nl - buf.data()) + 1 : have; st.append({buf.data(), use}, fs::path(a[i]).stem().string()); memmove(buf.data(), buf.data() + use, have - use); have -= use;
    }
    if (have) st.append({buf.data(), have}, fs::path(a[i]).stem().string());
    close(fd);
  }
  st.seal(false); double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), mb = double(st.stats.bytes) / 1e6;
  printf("{\"lines\":%llu,\"mb\":%.1f,\"seconds\":%.3f,\"mb_per_s\":%.1f,\"unparsed\":%llu}\n", static_cast<unsigned long long>(st.stats.lines), mb, s, mb / s, static_cast<unsigned long long>(st.stats.unparsed)); return 0;
}
static int search(int n, char** a) {
  std::vector<SegPtr> segs; Opts o; o.from = INT64_MIN / 4; o.to = INT64_MAX / 4; o.limit = 20; bool count = false; int repeat = 1; std::string dis;
  for (int i = 2; i < n; i++) { std::string k = a[i]; auto v = [&] { return i + 1 < n ? std::string(a[++i]) : std::string("0"); }; if (k == "--count") count = true; else if (k == "--limit") o.limit = uint32_t(stoul(v())); else if (k == "--repeat") repeat = stoi(v()); else if (k == "--threads") o.threads = unsigned(stoul(v())); else if (k == "--from") o.from = stoll(v()); else if (k == "--to") o.to = stoll(v()); else if (k == "--disable") dis = v(); else { fputs(USAGE, stderr); return 2; } }
  o.bloom = dis.find("bloom") == std::string::npos; o.postings = dis.find("index") == std::string::npos; o.prune = dis.find("blocks") == std::string::npos;
  for (auto& e : fs::directory_iterator(a[0])) if (e.path().extension() == ".idx") segs.push_back(Segment::open(e.path().parent_path() / e.path().stem(), std::stoull(e.path().stem().string().substr(4))));
  auto q = Query::parse(a[1]); if (count) { o.limit = 0; o.buckets = 1; }
  for (int k = 0; k < repeat; k++) {
    auto r = run_query(segs, q, o); if (!count && k == 0) for (auto& h : r.hits) std::cout << h.line << "\n";
    fprintf(stderr, "{\"matched\":%llu,\"ms\":%.2f,\"segments\":%u,\"scanned\":%u,\"skip_time\":%u,\"skip_meta\":%u,\"skip_bloom\":%u,\"skip_index\":%u,\"blocks\":%u,\"bytes\":%llu}\n", static_cast<unsigned long long>(r.matched), r.ms, r.segments, r.scanned, r.skip_time, r.skip_meta, r.skip_bloom, r.skip_index, r.blocks, static_cast<unsigned long long>(r.bytes_scanned));
  }
  return 0;
}
static int gen(int n, char** a) {
  uint64_t left = strtoull(a[0], nullptr, 10) * 1000000ull; bool steady = n > 2 && std::string(a[2]) == "steady"; Generator g(n > 1 ? strtoull(a[1], nullptr, 10) : 1); std::string b; int64_t t = 1767225600000;  // 2026-01-01
  while (left) { g.trace(t, !steady && (t / 600000) % 50 == 7 ? "payments" : "", b); t += 40; if (b.size() > (1u << 20) || b.size() >= left) { size_t k = std::min<uint64_t>(b.size(), left); if (k < b.size()) k = b.rfind('\n', k) + 1; fwrite(b.data(), 1, k, stdout); left = k < b.size() ? 0 : left - k; b.clear(); } }
  return 0;
}
int main(int c, char** v) {
  try {
    std::string m = c > 1 ? v[1] : "";
    if (m == "serve") return serve();
    if (m == "import" && c > 3) return import_files(c - 2, v + 2);
    if (m == "search" && c > 3) return search(c - 2, v + 2);
    if (m == "gen" && c > 2) return gen(c - 2, v + 2);
  } catch (std::exception& e) { fprintf(stderr, "error: %s\n", e.what()); return 1; }
  fputs(USAGE, stderr); return 2;
}
