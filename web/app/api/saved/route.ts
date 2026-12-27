import { num, route, str } from "@/lib/api";
import { sql } from "@/lib/db";
export const GET = route("guest", async ({ user }) => sql("select id, name, search from saved where user_id = $1 order by name", [user.id]));
export const POST = route("viewer", async ({ user, body }) => sql("insert into saved (user_id, name, search) values ($1, $2, $3) on conflict (user_id, name) do update set search = excluded.search returning id", [user.id, str(body.name, "Name", 80), str(body.search, "Search", 2000)]));
export const DELETE = route("viewer", async ({ user, body }) => { await sql("delete from saved where id = $1 and user_id = $2", [num(body.id, "id", 1, 2 ** 31 - 1), user.id]); });
