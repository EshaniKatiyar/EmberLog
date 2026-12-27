// Re-records web/lib/recording.json from a freshly started demo engine (its first hour contains one payments outage).
// ENGINE_URL=http://localhost:7700 ENGINE_SECRET=... node scripts/record.mjs
import { writeFileSync } from "node:fs";
const u = process.env.ENGINE_URL ?? "http://localhost:7700", h = { "x-engine-secret": process.env.ENGINE_SECRET ?? "", "content-type": "application/json" };
const { fires: [f] } = await (await fetch(`${u}/preview`, { method: "POST", headers: h, body: JSON.stringify({ rule: { service: "payments", min_count: 15 } }) })).json();
const from = f.from - 420000, to = f.to + 360000, n = 68, r = await (await fetch(`${u}/query?q=service:payments&from=${from}&to=${to}&buckets=${n}&limit=0`, { headers: h })).json(), k = (to - from) / n;
writeFileSync(new URL("../web/lib/recording.json", import.meta.url), JSON.stringify({ ms: to - from, band: [Math.floor((f.from - 10000 - from) / k), Math.ceil((f.to - from) / k)], hist: r.hist }));
