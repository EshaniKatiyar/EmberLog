// libFuzzer target: parser, query parser and matcher on arbitrary bytes.
#include "../src/query.hpp"
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  sv s(reinterpret_cast<const char*>(d), n); size_t c = std::min(s.find('\n'), n); sv a = s.substr(0, c), b = c < n ? s.substr(c + 1) : sv();
  auto p = parse_line(b); parse_ts(a); pattern_of(b); each_token(b, [](uint32_t) {});
  if (p.ok && p.msg.data() && (p.msg.data() < b.data() || p.msg.data() + p.msg.size() > b.data() + b.size())) abort();
  try { auto q = Query::parse(a); q.match(b, Rec{0, 0, uint32_t(b.size()), 0, uint8_t(p.lvl), 0, 0}, p.service); } catch (std::invalid_argument&) {}
  // Any line a regex matches must contain the literal we search for first.
  if (a.size() < 200) { re2::RE2::Options o; o.set_log_errors(false); o.set_max_mem(1 << 20); re2::RE2 r(a, o); if (r.ok() && re2::RE2::PartialMatch(b, r) && b.find(regex_literal(a)) == sv::npos) abort(); }
  return 0;
}
