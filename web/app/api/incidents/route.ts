import { route } from "@/lib/api";
import { sql } from "@/lib/db";
export const GET = route("guest", async ({ req }) => {
  const s = new URL(req.url).searchParams.get("state");
  return sql("select * from incidents where ($1::text is null or state = $1) order by (state = 'resolved'), started_at desc limit 200", [s]);
});
