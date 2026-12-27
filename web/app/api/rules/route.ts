import { Fail, num, pushConfig, route, str } from "@/lib/api";
import { sql } from "@/lib/db";
import { cleanRule } from "@/lib/rule";
export const GET = route("guest", async () => sql("select * from rules order by id"));
export const POST = route("admin", async ({ body }) => {
  const r = cleanRule(body), cols = [str(body.name, "Name", 80), r.service, r.mode, r.threshold, r.window_s, r.k, r.n, r.min_count, r.cooldown_s, body.enabled !== false];
  if (body.id) { const x = await sql("update rules set name=$1, service=$2, mode=$3, threshold=$4, window_s=$5, k=$6, n=$7, min_count=$8, cooldown_s=$9, enabled=$10 where id=$11 returning id", [...cols, num(body.id, "id", 1, 2 ** 31 - 1)]); if (!x.length) throw new Fail(404, "This rule no longer exists."); }
  else await sql("insert into rules (name, service, mode, threshold, window_s, k, n, min_count, cooldown_s, enabled) values ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10)", cols);
  return pushConfig();
});
export const DELETE = route("admin", async ({ body }) => { await sql("delete from rules where id = $1", [num(body.id, "id", 1, 2 ** 31 - 1)]); return pushConfig(); });
