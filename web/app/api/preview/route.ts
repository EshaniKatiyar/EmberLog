import { engine, num, route } from "@/lib/api";
import { cleanRule } from "@/lib/rule";
export const POST = route("guest", async ({ body }) => { const to = Date.now() - 2000, h = num(body.hours, "Hours", 1, 24); const r = await engine("/preview", { method: "POST", body: JSON.stringify({ rule: cleanRule(body.rule), from: to - h * 3600e3, to }) }); return new Response(r.body, { status: r.status }); });
