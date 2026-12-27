#!/usr/bin/env node
// Reproduces every number in the README. Needs Node 22+, ripgrep for the comparison, and about 15 GB of free disk.
//   node scripts/bench.mjs [path/to/emberlog] [--mb 5000] [--detect 20]
import { execFileSync, spawn, spawnSync } from "node:child_process";
import { createHash, createHmac, randomBytes } from "node:crypto";
import { closeSync, mkdtempSync, openSync, readdirSync, readSync, rmSync, statSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { cpus, tmpdir, totalmem } from "node:os";
import { join } from "node:path";

const arg = (k, d) => { const i = process.argv.indexOf(k); return i > 0 ? Number(process.argv[i + 1]) : d; };
const BIN = process.argv[2]?.startsWith("--") || !process.argv[2] ? "engine/build/emberlog" : process.argv[2], MB = arg("--mb", 5000), RUNS = arg("--detect", 20);
const dir = mkdtempSync(join(process.env.BENCH_DIR ?? tmpdir(), "ember-bench-")), log = join(dir, "logs.json"), data = join(dir, "data"), secret = randomBytes(24).toString("hex"), H = { "x-engine-secret": secret, "content-type": "application/json" };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms)), pick = (a, p) => [...a].sort((x, y) => x - y)[Math.min(a.length - 1, Math.ceil(a.length * p) - 1)], out = [], row = (m, t, r, n) => { out.push([m, t, r, n]); console.error(`${m}: ${r}`); };
const gen = (file, ...a) => { const fd = openSync(file, "w"); spawnSync(BIN, ["gen", ...a.map(String)], { stdio: ["ignore", fd, "inherit"] }); closeSync(fd); };
const cli = (q, ...a) => spawnSync(BIN, ["search", data, q, "--count", ...a], { encoding: "utf8", maxBuffer: 1 << 28 }).stderr.trim().split("\n").map(JSON.parse);
const dropCache = () => { try { execFileSync("sync"); writeFileSync("/proc/sys/vm/drop_caches", "3"); return true; } catch { return false; } };
let port = 7800;
async function engine(env, config) {
  const p = port++, w = 9000 + p, events = [], web = createServer(async (q, r) => { let b = ""; for await (const c of q) b += c; if (q.method === "POST") events.push(...JSON.parse(b).filter((e) => !e.quiet).map((e) => ({ ...e, at: Date.now() }))); r.setHeader("content-type", "application/json"); r.end(JSON.stringify(q.method === "POST" ? { pending: 0 } : config)); }).listen(w);
  const c = spawn(BIN, ["serve"], { stdio: ["ignore", "ignore", "ignore"], env: { ...process.env, ENGINE_SECRET: secret, PORT: String(p), WEB_URL: `http://127.0.0.1:${w}`, ...env } }), url = `http://127.0.0.1:${p}`;
  for (let i = 0; i < 300; i++) { try { if ((await (await fetch(url + "/healthz")).json()).configured) break; } catch {} await sleep(100); }
  return { url, events, get: async (x) => (await fetch(url + x, { headers: H })).json(), post: async (x, b) => (await fetch(url + x, { method: "POST", headers: H, body: JSON.stringify(b) })).json(), stop: async () => { c.kill(); await new Promise((r) => c.once("exit", r)); web.closeAllConnections(); web.close(); } };
}
const RULE = { id: "1", name: "default", service: "*", mode: "spike", threshold: 4, window_s: 5, k: 2, n: 3, min_count: 15, cooldown_s: 120 };
try {
  console.error(`Writing ${MB} MB of logs to ${dir}`); gen(log, MB, 1);
  const rates = []; for (let i = 0; i < 5; i++) { rmSync(data, { recursive: true, force: true }); rates.push(JSON.parse(execFileSync(BIN, ["import", data, log])).mb_per_s); }
  row("Import rate", "at least 150 MB/s", `${pick(rates, 0.5).toFixed(0)} MB/s`, `median of 5 runs, slowest ${Math.min(...rates).toFixed(0)}`);
  const bytes = (ext) => readdirSync(data).filter((f) => f.endsWith(ext)).reduce((a, f) => a + statSync(join(data, f)).size, 0); row("Index size on disk", "no target", `${((bytes(".idx") / bytes(".log")) * 100).toFixed(0)}% of the logs`, "on top of the logs, which are stored as they are");
  const checks = [["service:payments level:ERROR", `"level":"ERROR","service":"payments"`], ["ERR_CARD_DECLINED", `"code":"ERR_CARD_DECLINED"`], [`"charge authorised"`, "charge authorised"]].map(([q, g]) => [cli(q)[0].matched, Number(spawnSync("grep", ["-cF", g, log], { encoding: "utf8" }).stdout)]);
  row("Match counts equal grep", "all equal", checks.every(([a, b]) => a === b) ? "all equal" : `MISMATCH ${JSON.stringify(checks)}`, `${checks.length} queries, ${checks.map((c) => c[0].toLocaleString("en")).join(", ")} lines`);

  const e = await engine({ DATA_DIR: data }, { rules: [], tokens: [createHash("sha256").update("bench").digest("hex")], retention: {} }), t0 = 1767225600000, all = await e.get(`/query?q=&from=0&to=4000000000000&limit=1`), end = all.hits[0].ts, svc = ["gateway", "auth", "catalog", "inventory", "checkout", "payments", "email", "search"];
  const hour = (i) => Math.floor(t0 + ((i * 0.618034) % 1) * (end - t0 - 3600e3)), narrow = (i) => { const f = hour(i); return `/query?q=service:${svc[i % 8]}%20level:${i % 3 ? "ERROR" : "WARN"}&from=${f}&to=${f + 3600e3}&limit=200&buckets=100`; };
  const timed = async (u) => { const t = performance.now(); await e.get(u); return performance.now() - t; };
  let cold = "not measured, needs root"; if (dropCache()) { const c = []; for (let i = 0; i < 20; i++) { dropCache(); c.push(await timed(narrow(i))); } cold = `cold cache p95 ${pick(c, 0.95).toFixed(0)} ms over 20`; }
  for (let i = 0; i < 100; i++) await timed(narrow(i)); const warm = []; for (let i = 0; i < 100; i++) warm.push(await timed(narrow(i)));
  row("Narrow search (service, level, 1 hour)", "p95 under 200 ms", `p95 ${pick(warm, 0.95).toFixed(1)} ms`, `100 queries over HTTP, warm; ${cold}`);
  const mem = []; const scans = ["/query?q=%22e%20rejected%20f%22&from=0&to=4000000000000&buckets=100", "/query?q=/declined%20for%20order%2012/&from=0&to=4000000000000"]; for (const s of scans) { const p = e.get(s); for (let i = 0; i < 20; i++) { mem.push((await e.get("/stats")).private_kb); await sleep(40); } await p; }
  const st = await e.get("/stats"), inMem = [], part = openSync(log, "r"), buf = Buffer.alloc(8 << 20); // then push 400 MB through the HTTP API
  for (let i = 0, carry = 0; i < 50; i++) { const n = readSync(part, buf, carry, buf.length - carry, null) + carry, cut = buf.lastIndexOf(10, n - 1) + 1; while ((await fetch(`${e.url}/ingest`, { method: "POST", headers: { authorization: "Bearer bench" }, body: buf.subarray(0, cut) })).status === 429) await sleep(50); inMem.push((await e.get("/stats")).private_kb); buf.copy(buf, 0, cut, n); carry = n - cut; }
  closeSync(part); while ((await e.get("/stats")).queued_bytes) await sleep(100);
  row("Engine private memory", "under 200 MB", `peak ${(Math.max(...mem, st.private_kb) / 1000).toFixed(0)} MB searching, ${(Math.max(...inMem) / 1000).toFixed(0)} MB ingesting`, `RssAnon; mapped log pages counted separately, ${(st.mapped_kb / 1e6).toFixed(1)} GB while searching`);

  // Live tail: 5,000 lines/s in, time from POST to WebSocket message
  const tk = `${Date.now() + 60000}.${randomBytes(8).toString("hex")}`, ws = new WebSocket(`${e.url.replace("http", "ws")}/tail?ticket=${tk}.${createHmac("sha256", secret).update("tail." + tk).digest("hex")}&q=`), lag = []; let got = 0, dropped = 0;
  ws.onmessage = (m) => { const j = JSON.parse(m.data), n = Date.now(); dropped = j.dropped; for (const l of j.lines) { got++; lag.push(n - Number(/"sent":(\d+)/.exec(l.line)[1])); } }; await new Promise((r) => (ws.onopen = r));
  const start = Date.now(); let sent = 0; while (Date.now() - start < 20000) { const now = Date.now(), n = Math.min(500, Math.floor((now - start) * 5) - sent); if (n > 0) { sent += n; await fetch(`${e.url}/ingest`, { method: "POST", headers: { authorization: "Bearer bench" }, body: `{"level":"INFO","service":"bench","msg":"tail","sent":${now}}\n`.repeat(n) }); } await sleep(20); } await sleep(1000); ws.close();
  row("Live-tail delay at 5,000 lines/s", "p95 under 500 ms", `p95 ${pick(lag, 0.95)} ms`, `${got.toLocaleString("en")} of ${sent.toLocaleString("en")} lines received, ${dropped} dropped; excludes browser drawing`); await e.stop();

  // The CLI scans the same files without HTTP
  const best = (q, ...a) => { const r = cli(q, "--repeat", "6", ...a).slice(1); r.sort((x, y) => x.ms - y.ms); return r[2]; }, scan = best(`"zzqx"`);
  row("Full-scan search", "at least 1 GB/s", `${(scan.bytes / scan.ms / 1e6).toFixed(1)} GB/s`, `${scan.ms.toFixed(0)} ms for a string that is nowhere in ${(scan.bytes / 1e9).toFixed(1)} GB, warm`);
  const cmp = [], trace = JSON.parse(spawnSync(BIN, ["search", data, "service:payments", "--limit", "1"], { encoding: "utf8" }).stdout).trace_id;
  const rg = (...a) => { const t = []; for (let i = 0; i < 4; i++) { const s = performance.now(); if (spawnSync("rg", ["-c", ...a, log]).error) return null; t.push(performance.now() - s); } return pick(t.slice(1), 0.5); };
  const f = (r) => (r === null ? "not installed" : r < 10 ? `${r.toFixed(1)} ms` : `${Math.round(r).toLocaleString("en")} ms`);
  for (const [name, q, ...r] of [["One trace ID (rare token)", trace, "-F", trace], ["service + level fields", "service:payments level:ERROR", "-F", `"level":"ERROR","service":"payments"`], ["Word that appears only during outages", "timed", "-F", "timed"], ["Absent string", `"zzqx"`, "-F", "zzqx"], ["Regex", "/declined for order 12\\d+5/", "declined for order 12\\d+5"]]) cmp.push([name, f(best(q).ms), f(best(q, "--disable", "index").ms), f(best(q, "--disable", "bloom,index").ms), f(rg(...r))]);
  rmSync(log); rmSync(data, { recursive: true });

  // Detection: five engines side by side, each broken repeatedly
  const times = [], quick = { ...RULE, cooldown_s: 0 }, per = Math.ceil(RUNS / 5);
  await Promise.all(Array.from({ length: 5 }, async (_, k) => { const d = await engine({ DATA_DIR: join(dir, `d${k}`), DEMO: "1", SEGMENT_MB: "16" }, { rules: [quick], tokens: [], retention: {} }); await sleep(45000 + k * 1700); for (let i = 0; i < per; i++) { const s = svc[[5, 0, 1, 3][i % 4]], t = Date.now(); await d.post("/demo/fault", { service: s, seconds: 30 }); let hit; while (!(hit = d.events.find((x) => x.type === "fire" && x.service === s && x.at >= t)) && Date.now() - t < 60000) await sleep(50); times.push(hit ? (hit.at - t) / 1000 : Infinity); await sleep(65000 - (Date.now() - t) % 60000 + k * 300); } await d.stop(); }));
  row("Time to detect a fault", "under 30 s", `slowest ${Math.max(...times).toFixed(1)} s`, `${times.length} runs, median ${pick(times, 0.5).toFixed(1)} s`);

  // False alarms: a day of steady traffic replayed through the live detector code
  gen(log, 1700, 5, "steady"); execFileSync(BIN, ["import", data, log]); const s = await engine({ DATA_DIR: data }, { rules: [], tokens: [], retention: {} }), to = (await s.get(`/query?q=&from=0&to=4000000000000&limit=1`)).hits[0].ts, h = (to - t0) / 3600e3, fires = (await s.post("/preview", { rule: RULE, from: Math.max(t0, to - 24 * 3600e3), to })).fires.length; await s.stop();
  row("False alarms", "0 in 24 hours", `${fires} in ${Math.min(24, h).toFixed(0)} hours`, "8 services of steady generated traffic, replayed, default rule");

  const table = (h, r) => [h, h.map(() => "---"), ...r].map((x) => `| ${x.join(" | ")} |`).join("\n");
  console.log(`Machine: ${cpus()[0].model.trim()}, ${cpus().length} threads, ${(totalmem() / 2 ** 30).toFixed(0)} GB RAM, ${process.platform} ${process.arch}. ${MB.toLocaleString("en")} MB of generated JSON logs. ${new Date().toISOString().slice(0, 10)}.\n\n${table(["Measure", "Target", "Result", "Detail"], out)}\n\nMedian search time over the whole data set, warm cache:\n\n${table(["Search", "Emberlog", "Without token index", "Without index or Bloom filter", "ripgrep on the raw file"], cmp)}`);
} finally { rmSync(dir, { recursive: true, force: true }); }
