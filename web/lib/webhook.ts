import { Fail } from "./api";
import { sql } from "./db";

/** Only Slack and Discord webhook addresses are accepted, so a webhook cannot be pointed at an internal host. */
export function webhookKind(raw: string) {
  const u = URL.canParse(raw) ? new URL(raw) : null;
  if (u?.protocol === "https:" && ["discord.com", "discordapp.com"].includes(u.host) && u.pathname.startsWith("/api/webhooks/")) return "discord";
  if (u?.protocol === "https:" && u.host === "hooks.slack.com" && u.pathname.startsWith("/services/")) return "slack";
  if (u && process.env.WEBHOOK_TEST_ORIGIN && u.origin === process.env.WEBHOOK_TEST_ORIGIN) return "discord";
  throw new Fail(400, "Use a Discord (discord.com/api/webhooks/…) or Slack (hooks.slack.com/services/…) webhook address.");
}
export async function send(kind: string, url: string, text: string) {
  try {
    const r = await fetch(url, { method: "POST", redirect: "error", signal: AbortSignal.timeout(6000), headers: { "content-type": "application/json" }, body: JSON.stringify(kind === "slack" ? { text } : { content: text, allowed_mentions: { parse: [] } }) });
    return r.ok ? null : `The service answered ${r.status}`;
  } catch (e) { return e instanceof Error && e.name === "TimeoutError" ? "No answer within 6 seconds" : "Could not connect"; }
}
const pct = (x: number) => `${(x * 100).toFixed(1)}%`;
const DELAYS = [10, 30, 120, 600];
/** Sends what is due and returns how many are still waiting. The engine calls again while any are. */
export async function deliver() {
  const due = await sql(`update deliveries d set attempts = attempts + 1, next_at = now() + interval '60 seconds', updated_at = now() where id in
    (select id from deliveries where status = 'pending' and next_at <= now() order by next_at limit 10 for update skip locked) returning *`);
  await Promise.all(due.map(async (d) => {
    const [[i], [w]] = await Promise.all([sql("select * from incidents where id = $1", [d.incident_id]), sql("select * from webhooks where id = $1", [d.webhook_id])]);
    const link = `${process.env.PUBLIC_URL ?? "http://localhost:3000"}/incidents/${d.incident_id}`;
    const text = d.event === "fire" ? `🔥 ${i.service} error rate is ${pct(i.rate)}, usually ${pct(i.baseline)} (${i.errors} of ${i.total} lines in ${i.window_s}s).\nRule: ${i.rule}\n${link}` : `✅ ${i.service} has recovered.\n${link}`;
    const err = w ? await send(w.kind, w.url, text) : "The webhook was deleted", dead = err && (!w || d.attempts > DELAYS.length);
    await sql("update deliveries set status = $2, last_error = $3, next_at = now() + make_interval(secs => $4), updated_at = now() where id = $1", [d.id, err ? (dead ? "failed" : "pending") : "sent", err, DELAYS[d.attempts - 1] ?? 0]);
  }));
  return Number((await sql("select count(*) n from deliveries where status = 'pending'"))[0].n);
}
