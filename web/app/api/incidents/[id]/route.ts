import { Fail, route } from "@/lib/api";
import { sql } from "@/lib/db";
export const GET = route("guest", async ({ params }) => {
  const [i] = await sql("select * from incidents where id = $1", [params.id]); if (!i) throw new Fail(404, "This incident does not exist, or the demo has restarted since.");
  return { ...i, deliveries: await sql("select id, target, event, status, attempts, last_error, updated_at from deliveries where incident_id = $1 order by id", [params.id]) };
});
export const POST = route("admin", async ({ params, body, user }) => {
  if (body.action === "ack") await sql("update incidents set state = 'acknowledged', acked_by = $2 where id = $1 and state = 'firing'", [params.id, user.email]);
  else if (body.action === "resolve") await sql("update incidents set state = 'resolved', resolved_at = now(), note = $2 where id = $1 and state <> 'resolved'", [params.id, `Resolved by ${user.email}`]);
  else throw new Fail(400, "Unknown action");
});
