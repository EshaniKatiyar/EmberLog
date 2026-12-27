import { engineConfig, engineOnly } from "@/lib/api";
import { sql } from "@/lib/db";
/** The engine asks for this when it starts. Incidents it was tracking before are closed, because its memory of them is gone. */
export const GET = engineOnly(async (req) => {
  const boot = new URL(req.url).searchParams.get("boot");
  if (boot === "demo") await sql("delete from incidents"); // the demo's logs are rebuilt on every start
  else if (boot) await sql("update incidents set state = 'resolved', resolved_at = now(), note = 'Closed because the engine restarted' where state <> 'resolved'");
  return engineConfig();
});
