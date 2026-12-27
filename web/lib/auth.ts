import { createHash, randomBytes, scrypt, timingSafeEqual } from "node:crypto";
import { cookies } from "next/headers";
import { cache } from "react";
import { sql } from "./db";

export type Role = "admin" | "viewer" | "guest";
export type User = { id: number; email: string; role: Role };
export const DEMO = process.env.DEMO === "1";
const COOKIE = "emberlog", DAYS = 14;

export const sha = (s: string) => createHash("sha256").update(s).digest("hex");
export const token = () => randomBytes(24).toString("base64url");
const derive = (p: string, salt: string) => new Promise<Buffer>((ok, no) => scrypt(p.normalize(), salt, 64, { N: 32768, r: 8, p: 1, maxmem: 64 << 20 }, (e, k) => (e ? no(e) : ok(k))));

export async function hashPassword(p: string) { const salt = randomBytes(16).toString("hex"); return `${salt}:${(await derive(p, salt)).toString("hex")}`; }
export async function checkPassword(p: string, stored: string | null) {
  const [salt, key] = (stored ?? `${"0".repeat(32)}:${"0".repeat(128)}`).split(":"); // same work for unknown users
  return timingSafeEqual(await derive(p, salt), Buffer.from(key, "hex")) && stored !== null;
}
export async function startSession(userId: number) {
  const t = token();
  await sql("delete from sessions where expires_at < now()");
  await sql("insert into sessions values ($1, $2, now() + make_interval(days => $3))", [sha(t), userId, DAYS]);
  (await cookies()).set(COOKIE, t, { httpOnly: true, sameSite: "lax", secure: (process.env.PUBLIC_URL ?? "").startsWith("https:") || !!process.env.VERCEL, path: "/", maxAge: DAYS * 86400 });
}
export async function endSession() { const c = await cookies(); const t = c.get(COOKIE)?.value; if (t) await sql("delete from sessions where hash = $1", [sha(t)]); c.delete(COOKIE); }
export const currentUser = cache(async (): Promise<User | null> => {
  const t = (await cookies()).get(COOKIE)?.value; if (!t) return null;
  return (await sql<User>("select u.id, u.email, u.role from sessions s join users u on u.id = s.user_id where s.hash = $1 and s.expires_at > now()", [sha(t)]))[0] ?? null;
});
export const sessionKey = async () => sha((await cookies()).get(COOKIE)?.value ?? "").slice(0, 24);
