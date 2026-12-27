import { engineOnly } from "@/lib/api";
import { sql } from "@/lib/db";
import { deliver } from "@/lib/webhook";
export const POST = engineOnly(async (_req, events: any[]) => {
  for (const e of events) {
    if (e.type === "fire") await sql("insert into incidents (id, rule_id, rule, service, state, started_at, rate, baseline, total, errors, window_s) values ($1,$2,$3,$4,'firing',to_timestamp($5/1000.0),$6,$7,$8,$9,$10) on conflict do nothing", [e.id, e.rule_id, e.rule, e.service, e.ts, e.rate, e.baseline, e.total, e.errors, e.window_s]);
    else { const r = await sql("update incidents set state = 'resolved', resolved_at = to_timestamp($2/1000.0), note = $3 where id = $1 and state <> 'resolved' returning id", [e.id, e.ts, e.note]); if (!r.length) continue; }
    if (!e.quiet) await sql("insert into deliveries (incident_id, webhook_id, target, event) select $1, id, name, $2 from webhooks on conflict do nothing", [e.id, e.type]);
  }
  return { pending: await deliver() };
});
