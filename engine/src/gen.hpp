// A fake shop. Each trace crosses several services, and a fault can be switched on for one of them.
#pragma once
#include <random>
#include <string>
#include "parse.hpp"

inline std::string iso(int64_t ms) {
  time_t s = time_t(ms / 1000); tm t{}; gmtime_r(&s, &t); char b[40]; size_t n = strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &t); snprintf(b + n, sizeof b - n, ".%03dZ", int(ms % 1000)); return b;
}
class Generator {
 public:
  explicit Generator(uint64_t seed) : r_(seed) {}
  static const std::vector<std::string>& services() { static const std::vector<std::string> s{"gateway", "auth", "catalog", "inventory", "checkout", "payments", "email", "search"}; return s; }
  void trace(int64_t ts, const std::string& fault, std::string& out) {
    char id[33]; snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(r_())); int64_t user = 1000 + rnd(90000), order = 100000 + rnd(900000); int kind = int(rnd(10));
    bool failed = false;
    auto step = [&](const char* svc, std::string ok, const char* err_code, std::string err, double p) {
      bool hit = fault == svc && u() < 0.55, bad = hit || u() < p; int ms = int(3 + rnd(60)) + (hit ? 3000 : 0); ts += 1 + ms / 8;
      const char* lvl = bad ? "ERROR" : u() < 0.04 ? "WARN" : u() < 0.12 ? "DEBUG" : "INFO";
      if (!bad && *lvl == 'W') ok = "slow response: " + ok;
      out += "{\"ts\":\"" + iso(ts) + "\",\"level\":\"" + lvl + "\",\"service\":\"" + svc + "\",\"trace_id\":\"" + id + "\",\"msg\":\"" + (bad ? err : ok) + "\",\"user_id\":" + std::to_string(user) + ",\"duration_ms\":" + std::to_string(ms) + (bad ? std::string(",\"code\":\"") + (hit ? "ERR_UPSTREAM_TIMEOUT" : err_code) + "\",\"status\":" + (hit ? "504" : "500") : ",\"status\":200") + "}\n";
      failed |= bad; return hit;
    };
    auto T = [&](const std::string& what) { return what + " timed out after " + std::to_string(3000 + rnd(900)) + "ms"; };
    step("gateway", "request accepted path=" + std::string(kind < 5 ? "/api/products" : kind < 7 ? "/api/search" : "/api/orders"), "ERR_BAD_GATEWAY", fault == "gateway" ? T("upstream connection pool") : "client closed connection early", 0.004);
    step("auth", "session verified", "ERR_TOKEN", fault == "auth" ? T("token store") : "token signature rejected for user " + std::to_string(user), 0.006);
    if (kind < 5) step("catalog", "listed " + std::to_string(10 + rnd(40)) + " products", "ERR_CACHE", fault == "catalog" ? T("product cache") : "cache entry corrupt, key product_" + std::to_string(rnd(5000)), 0.004);
    else if (kind < 7) step("search", "query returned " + std::to_string(rnd(300)) + " results", "ERR_QUERY", fault == "search" ? T("search shard " + std::to_string(rnd(8))) : "could not parse query", 0.006);
    else {
      step("inventory", "reserved " + std::to_string(1 + rnd(4)) + " items for order " + std::to_string(order), "ERR_STOCK", fault == "inventory" ? T("stock lock for order " + std::to_string(order)) : "stock count went negative for sku_" + std::to_string(rnd(9000)), 0.006);
      bool pay = step("payments", "charge authorised for order " + std::to_string(order), "ERR_CARD_DECLINED", fault == "payments" ? T("card processor for order " + std::to_string(order)) : "card declined for order " + std::to_string(order), 0.012);
      if (pay && u() < 0.25) step("checkout", "", "ERR_PAYMENT_FAILED", "order " + std::to_string(order) + " abandoned: payments returned 504", 1); else step("checkout", "order " + std::to_string(order) + " completed", "ERR_CHECKOUT", fault == "checkout" ? T("order database") : "cart version conflict for order " + std::to_string(order), 0.005);
      if (!failed) step("email", "receipt queued for user " + std::to_string(user), "ERR_SMTP", fault == "email" ? T("mail relay") : "mail relay refused recipient", 0.005);
    }
  }
 private:
  int64_t rnd(int64_t n) { return int64_t(r_() % uint64_t(n)); }
  double u() { return double(r_() >> 11) * 0x1.0p-53; }
  std::mt19937_64 r_;
};
