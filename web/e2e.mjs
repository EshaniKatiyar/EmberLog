// Drives a fresh demo install in a real browser: npm i --no-save playwright axe-core && npx playwright install chromium && node e2e.mjs
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { chromium } from "playwright";
const B = process.env.APP_URL ?? "http://localhost:3000", AXE = readFileSync(createRequire(import.meta.url).resolve("axe-core/axe.min.js"), "utf8"); let failed = 0;
const check = (n, ok, d = "") => { console.log(ok ? "ok  " : "FAIL", n, d); if (!ok) failed++; };
const b = await chromium.launch(), c = await b.newContext({ viewport: { width: 1440, height: 900 } }), p = await c.newPage(); p.on("pageerror", (e) => check("no page errors", false, String(e)));
const axe = async (n) => { await p.waitForTimeout(900); await p.evaluate(AXE); const v = await p.evaluate(async () => (await axe.run(document, { runOnly: ["wcag2a", "wcag2aa", "wcag21aa"] })).violations.map((x) => `${x.id} ${x.nodes[0].target}`)); check(`accessibility: ${n}`, !v.length, v.join("; ")); };
await p.goto(`${B}/login`); await axe("sign in"); await p.click("text=Open the demo"); await p.waitForSelector(".strip"); await axe("overview");
for (const [n, u] of [["explore", "/explore?q=level%3AERROR"], ["incidents", "/incidents"], ["rules", "/rules"], ["engine", "/engine"]]) { await p.goto(B + u); await p.waitForTimeout(1500); await axe(n); }
await p.goto(`${B}/explore`); await p.waitForSelector(".logs .line"); await p.keyboard.press("/"); await p.keyboard.type("service:pay"); await p.waitForTimeout(500); await p.keyboard.press("Tab"); check("autocomplete by keyboard", (await p.inputValue("#q")) === "service:payments "); await p.keyboard.press("Enter"); await p.waitForURL(/payments/);
await p.waitForTimeout(800); await p.keyboard.press("Escape"); await p.locator(".logs").focus(); await p.keyboard.press("j"); await p.waitForSelector(".drawer"); await p.click("text=Follow this request"); await p.waitForSelector(".trace"); check("trace spans services", (await p.locator(".trace").count()) > 2); await p.keyboard.press("Escape");
await p.goto(`${B}/explore?live=1`); await p.waitForSelector(".logs .line"); const n0 = await p.locator(".logs .line").count(); check("live tail streams", n0 > 0);
await p.goto(B); await p.waitForSelector("text=Break it"); const t = Date.now(); await p.click("text=Break it"); await p.waitForSelector(".hero.hot", { timeout: 60000 }); check("fault turns the panel red", true, `${((Date.now() - t) / 1000).toFixed(1)} s`); await axe("overview while failing");
await p.click("text=Open incident"); await p.waitForSelector("text=First bad line"); await axe("incident");
for (const x of ["rules", "saved", "admin/tokens"]) check(`guest cannot write ${x}`, (await c.request.post(`${B}/api/${x}`, { data: { name: "x" }, headers: { origin: B } })).status() === 403);
check("cross-site writes refused", (await c.request.post(`${B}/api/fault`, { data: {}, headers: { origin: "http://evil.example" } })).status() === 403);
await b.close(); process.exit(failed ? 1 : 0);
