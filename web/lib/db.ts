import { Pool, type QueryResultRow } from "pg";

const SCHEMA = `
create table if not exists users (id serial primary key, email text unique not null, pass text, role text not null check (role in ('admin','viewer','guest')), created_at timestamptz not null default now());
create table if not exists sessions (hash text primary key, user_id int not null references users on delete cascade, expires_at timestamptz not null);
create table if not exists tokens (id serial primary key, name text not null, prefix text not null, hash text unique not null, created_at timestamptz not null default now(), revoked_at timestamptz);
create table if not exists saved (id serial primary key, user_id int not null references users on delete cascade, name text not null, search text not null, created_at timestamptz not null default now(), unique (user_id, name));
create table if not exists rules (id serial primary key, name text not null, service text not null, mode text not null, threshold real not null, window_s int not null, k int not null, n int not null, min_count int not null, cooldown_s int not null, enabled boolean not null default true);
create table if not exists webhooks (id serial primary key, name text not null, kind text not null, url text not null, created_at timestamptz not null default now());
create table if not exists incidents (id text primary key, rule_id text not null, rule text not null, service text not null, state text not null, started_at timestamptz not null, resolved_at timestamptz, acked_by text, rate real not null, baseline real not null, total int not null, errors int not null, window_s int not null, note text not null default '');
create index if not exists incidents_started on incidents (started_at desc);
create table if not exists deliveries (id serial primary key, incident_id text not null references incidents on delete cascade, webhook_id int references webhooks on delete set null, target text not null, event text not null, status text not null default 'pending', attempts int not null default 0, last_error text, next_at timestamptz not null default now(), updated_at timestamptz not null default now(), unique (incident_id, webhook_id, event));
create table if not exists settings (key text primary key, value jsonb not null);
create table if not exists hits (key text primary key, n int not null, until timestamptz not null);
insert into rules (name, service, mode, threshold, window_s, k, n, min_count, cooldown_s) select 'Error spike, any service', '*', 'spike', 4, 5, 2, 3, 15, 120 where not exists (select 1 from settings where key = 'seeded');
insert into settings values ('seeded', 'true'), ('retention', '{"max_mb": 5120, "max_hours": 0}') on conflict do nothing;
`;
const g = globalThis as unknown as { pool?: Pool; ready?: Promise<void> };
const pool = (g.pool ??= new Pool({ connectionString: process.env.DATABASE_URL, max: 5 }));

async function migrate() {
  const c = await pool.connect();
  try {
    await c.query("begin; select pg_advisory_xact_lock(7700)");
    await c.query(SCHEMA);
    await c.query("commit");
  } catch (e) { await c.query("rollback"); throw e; } finally { c.release(); }
}
export async function sql<T extends QueryResultRow = QueryResultRow>(text: string, args: unknown[] = []): Promise<T[]> {
  await (g.ready ??= migrate().catch((e) => { g.ready = undefined; throw e; }));
  return (await pool.query<T>(text, args)).rows;
}
/** True while the caller is under `max` uses of `key` in the current window. */
export async function under(key: string, max: number, seconds: number) {
  const [r] = await sql<{ n: number }>(`insert into hits values ($1, 1, now() + make_interval(secs => $2)) on conflict (key) do update set
    n = case when hits.until < now() then 1 else hits.n + 1 end, until = case when hits.until < now() then excluded.until else hits.until end returning n`, [key, seconds]);
  return r.n <= max;
}
