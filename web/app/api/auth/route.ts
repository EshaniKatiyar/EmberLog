import { Fail, open, str } from "@/lib/api";
import { checkPassword, DEMO, endSession, hashPassword, startSession } from "@/lib/auth";
import { sql, under } from "@/lib/db";

export const POST = open(async (req, b) => {
  if (b.action === "logout") return endSession();
  if (b.action === "demo") {
    if (!DEMO) throw new Fail(404, "Demo mode is off.");
    const [u] = await sql("insert into users (email, role) values ('demo guest', 'guest') on conflict (email) do update set role = 'guest' returning id"); return startSession(u.id);
  }
  const email = str(b.email, "Email").toLowerCase(), password = typeof b.password === "string" ? b.password : "", ip = (req.headers.get("x-forwarded-for") ?? "local").split(",")[0];
  if (password.length > 200) throw new Fail(400, "Password is too long.");
  if (!(await under(`login:${ip}`, 30, 600)) || !(await under(`login:${email}`, 10, 600))) throw new Fail(429, "Too many attempts. Wait ten minutes and try again.");
  if (b.action === "setup") {
    const key = process.env.SETUP_KEY, isPublic = (process.env.PUBLIC_URL ?? "").startsWith("https:") || !!process.env.VERCEL;
    if (key ? b.setup_key !== key : isPublic) throw new Fail(403, key ? "The setup key is wrong." : "Set SETUP_KEY on the server first, so that a stranger cannot claim this install.");
    if (password.length < 10) throw new Fail(400, "Use a password of at least 10 characters.");
    const [u] = await sql("insert into users (email, pass, role) select $1, $2, 'admin' where not exists (select 1 from users where role = 'admin') returning id", [email, await hashPassword(password)]);
    if (!u) throw new Fail(409, "An admin already exists. Sign in instead."); return startSession(u.id);
  }
  const [u] = await sql("select id, pass from users where email = $1", [email]);
  if (!(await checkPassword(password, u?.pass ?? null))) throw new Fail(401, "Email or password is wrong.");
  return startSession(u.id);
});
