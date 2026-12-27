import { timingSafeEqual } from "node:crypto";
import { currentUser, sha, type Role, type User } from "./auth";
import { sql } from "./db";

export class Fail extends Error { constructor(public status: number, message: string) { super(message); } }
type Ctx = { params: Promise<Record<string, string>> };
type Args = { req: Request; user: User; params: Record<string, string>; body: any };
const rank: Record<Role, number> = { guest: 0, viewer: 1, admin: 2 };

const respond = async (fn: () => Promise<unknown>) => {
  try { const r = await fn(); return r instanceof Response ? r : Response.json(r ?? { ok: true }); }
  catch (e) {
    if (e instanceof Fail) return Response.json({ error: e.message }, { status: e.status });
    console.error(e); return Response.json({ error: "Something failed on the server. Check its log for details." }, { status: 500 });
  }
};
/** Wraps a handler for signed-in users: role check, same-origin check on writes, JSON errors. */
export const route = (role: Role, fn: (a: Args) => Promise<unknown>) => (req: Request, ctx: Ctx) => respond(async () => {
  sameOrigin(req);
  const user = await currentUser(); if (!user) throw new Fail(401, "Please sign in again.");
  if (rank[user.role] < rank[role]) throw new Fail(403, role === "admin" ? "Only an admin can change this." : "The demo account is read-only.");
  return fn({ req, user, params: await ctx.params, body: await json(req) });
});
export const open = (fn: (req: Request, body: any) => Promise<unknown>) => (req: Request) => respond(async () => { sameOrigin(req); return fn(req, await json(req)); });
/** Wraps a handler that only the engine may call. */
export const engineOnly = (fn: (req: Request, body: any) => Promise<unknown>) => (req: Request) => respond(async () => {
  if (!timingSafeEqual(Buffer.from(sha(req.headers.get("x-engine-secret") ?? "")), Buffer.from(sha(secret())))) throw new Fail(401, "Unauthorised");
  return fn(req, await json(req));
});
const json = async (req: Request) => { if (req.method === "GET") return {}; const t = await req.text(); try { return t ? JSON.parse(t) : {}; } catch { throw new Fail(400, "Bad JSON"); } };
function sameOrigin(req: Request) {
  if (req.method === "GET") return;
  const o = req.headers.get("origin"), h = req.headers.get("x-forwarded-host") ?? req.headers.get("host");
  if (!o || !URL.canParse(o) || new URL(o).host !== h) throw new Fail(403, "Cross-site request refused.");
}
export function secret() { const s = process.env.ENGINE_SECRET; if (!s || s.length < 16) throw new Error("ENGINE_SECRET is not set"); return s; }

export async function engine(path: string, init: RequestInit & { ms?: number } = {}): Promise<Response> {
  try {
    const r = await fetch((process.env.ENGINE_URL ?? "http://localhost:7700") + path, { ...init, cache: "no-store", signal: AbortSignal.timeout(init.ms ?? 35000), headers: { "x-engine-secret": secret(), "content-type": "application/json" } });
    if (r.status >= 502 || !r.headers.get("content-type")?.includes("json")) throw new Error(String(r.status)); // while the engine wakes, the host answers with an error or its own HTML loading page
    return r;
  } catch (e) { if (init.signal?.aborted) throw e; throw new Fail(503, "engine_offline"); }
}
export async function engineConfig() {
  const [rules, tokens, [ret]] = await Promise.all([sql("select id::text, name, service, mode, threshold, window_s, k, n, min_count, cooldown_s from rules where enabled order by id"), sql<{ hash: string }>("select hash from tokens where revoked_at is null"), sql("select value from settings where key = 'retention'")]);
  return { rules, tokens: tokens.map((t) => t.hash), retention: ret?.value ?? {} };
}
/** Sends rules, tokens and retention to the engine. It also fetches them itself whenever it starts. */
export async function pushConfig() { try { return { engine: (await engine("/config", { method: "PUT", body: JSON.stringify(await engineConfig()), ms: 5000 })).ok }; } catch { return { engine: false }; } }
export const str = (v: unknown, name: string, max = 200) => { const s = typeof v === "string" ? v.trim() : ""; if (!s) throw new Fail(400, `${name} is required.`); if (s.length > max) throw new Fail(400, `${name} is too long.`); return s; };
export const num = (v: unknown, name: string, lo: number, hi: number) => { const n = Number(v); if (v === "" || v == null || !Number.isFinite(n) || n < lo || n > hi) throw new Fail(400, `${name} must be between ${lo} and ${hi}.`); return n; };