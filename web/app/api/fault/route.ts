import { engine, Fail, route, str } from "@/lib/api";
import { DEMO } from "@/lib/auth";
import { under } from "@/lib/db";
export const POST = route("guest", async ({ body }) => {
  if (!DEMO) throw new Fail(404, "The fault button only works in demo mode.");
  if (!(await under("fault", 6, 60))) throw new Fail(429, "The demo is already being broken a lot. Try again in a minute.");
  const r = await engine("/demo/fault", { method: "POST", body: JSON.stringify({ service: str(body.service, "Service", 40), seconds: 45 }) }); return new Response(r.body, { status: r.status });
});
