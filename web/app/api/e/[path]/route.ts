import { engine, Fail, route } from "@/lib/api";
import { sessionKey } from "@/lib/auth";
const ALLOWED = new Set(["query", "patterns", "suggest", "services", "stats"]);
export const GET = route("guest", async ({ req, params }) => {
  if (!ALLOWED.has(params.path)) throw new Fail(404, "Not found");
  const q = new URL(req.url).searchParams; q.delete("cancel_key"); q.delete("disable");
  const last = Number(q.get("last")); if (last > 0) { q.delete("last"); q.set("to", String(Date.now())); q.set("from", String(Date.now() - last)); } // "the last hour", on the server's clock
  if (q.get("scope")) { q.set("cancel_key", `${await sessionKey()}:${q.get("scope")}`); q.delete("scope"); } // a newer search from the same tab cancels the older one
  const r = await engine(`/${params.path}?${q}`); return new Response(r.body, { status: r.status, headers: { "content-type": "application/json", "cache-control": "no-store" } });
});
