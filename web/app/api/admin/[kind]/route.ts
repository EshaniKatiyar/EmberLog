import { Fail, num, pushConfig, route, str } from "@/lib/api";
import { hashPassword, sha, token } from "@/lib/auth";
import { sql } from "@/lib/db";
import { send, webhookKind } from "@/lib/webhook";
const id = (b: any) => num(b.id, "id", 1, 2 ** 31 - 1);

export const GET = route("admin", async ({ params }) => {
  switch (params.kind) {
    case "tokens": return sql("select id, name, prefix, created_at, revoked_at from tokens order by revoked_at nulls first, id desc");
    case "webhooks": return sql("select id, name, kind, '…' || right(url, 6) as hint from webhooks order by id");
    case "users": return sql("select id, email, role, created_at from users where role <> 'guest' order by id");
    case "retention": return (await sql("select value from settings where key = 'retention'"))[0].value;
    default: throw new Fail(404, "Not found");
  }
});
export const POST = route("admin", async ({ params, body: b }) => {
  switch (params.kind) {
    case "tokens": { const t = `ember_${token()}`; await sql("insert into tokens (name, prefix, hash) values ($1, $2, $3)", [str(b.name, "Name", 80), t.slice(0, 12), sha(t)]); return { token: t, ...(await pushConfig()) }; }
    case "webhooks": {
      if (b.test) { const [w] = await sql("select kind, url from webhooks where id = $1", [id(b)]); if (!w) throw new Fail(404, "This webhook no longer exists."); const e = await send(w.kind, w.url, "Emberlog test message. Alerts will arrive here."); if (e) throw new Fail(502, `Test failed. ${e}.`); return; }
      const url = str(b.url, "Webhook address", 500), kind = webhookKind(url); await sql("insert into webhooks (name, kind, url) values ($1, $2, $3)", [str(b.name, "Name", 80), kind, url]); return;
    }
    case "users": {
      const role = b.role === "admin" ? "admin" : "viewer";
      if (b.id) { if (role !== "admin") await keepAdmin(id(b)); await sql("update users set role = $2 where id = $1 and role <> 'guest'", [id(b), role]); return; }
      if (typeof b.password !== "string" || b.password.length < 10 || b.password.length > 200) throw new Fail(400, "Use a password of 10 to 200 characters.");
      const email = str(b.email, "Email").toLowerCase(); if (!/^\S+@\S+$/.test(email)) throw new Fail(400, "Enter a valid email address.");
      const r = await sql("insert into users (email, pass, role) values ($1, $2, $3) on conflict do nothing returning id", [email, await hashPassword(b.password), role]); if (!r.length) throw new Fail(409, "This email already has an account."); return;
    }
    case "retention": await sql("update settings set value = $1 where key = 'retention'", [{ max_mb: Math.round(num(b.max_mb, "Size limit", 0, 1e8)), max_hours: Math.round(num(b.max_hours, "Age limit", 0, 87600)) }]); return pushConfig();
    default: throw new Fail(404, "Not found");
  }
});
export const DELETE = route("admin", async ({ params, body: b, user }) => {
  switch (params.kind) {
    case "tokens": await sql("update tokens set revoked_at = now() where id = $1 and revoked_at is null", [id(b)]); return pushConfig();
    case "webhooks": await sql("delete from webhooks where id = $1", [id(b)]); return;
    case "users": if (id(b) === user.id) throw new Fail(400, "You cannot remove your own account."); await keepAdmin(id(b)); await sql("delete from users where id = $1 and role <> 'guest'", [id(b)]); return;
    default: throw new Fail(404, "Not found");
  }
});
async function keepAdmin(except: number) { if (!(await sql("select 1 from users where role = 'admin' and id <> $1 limit 1", [except])).length) throw new Fail(400, "Keep at least one admin."); }
