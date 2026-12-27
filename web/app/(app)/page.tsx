"use client";
import { Zap } from "lucide-react";
import Link from "next/link";
import { useMemo, useState } from "react";
import { Gauge, Legend, Spark, Volume } from "@/components/chart";
import { api, compact, errText, exploreUrl, offline, pct, RANGES, Range, span, useApi, when, type Incident, type Result } from "@/components/lib";
import { useMe } from "@/components/shell";
import { Waking } from "@/components/waking";
import { useRouter } from "next/navigation";
type Now = Record<string, { total: number; errors: number; usual: number; firing: boolean }>;

export default function Overview() {
  const me = useMe(), router = useRouter(), [r, setR] = useState("1h"), n = 90;
  const { data: vol, error } = useApi<Result>(`e/query?limit=0&buckets=${n}&by_service=1&last=${RANGES[r][1]}`, 5000);
  const { data: now } = useApi<Now>("e/services", 2500), { data: st } = useApi<any>("e/stats", 2500), { data: inc } = useApi<Incident[]>("incidents", 3000);
  const open = (inc ?? []).filter((i) => i.state !== "resolved"), bad = new Set(open.map((i) => i.service)), hot = open.some((i) => i.state === "firing");
  const names = useMemo(() => { const all = new Set([...Object.keys(vol?.services ?? {}), ...Object.keys(now ?? {})]); const e = (s: string) => (bad.has(s) ? 1e9 : 0) + (vol?.services?.[s]?.errors ?? 0); return [...all].sort((a, b) => e(b) - e(a) || a.localeCompare(b)); }, [vol, now, inc]);
  if (offline(error) && !vol) return <Waking error={error} />;
  const live = Object.values(now ?? {}).reduce((a, s) => ({ t: a.t + s.total, e: a.e + s.errors, u: a.u + s.usual * s.total }), { t: 0, e: 0, u: 0 }), rate = live.t ? live.e / live.t : 0, usual = live.t ? live.u / live.t : 0;
  const errs = names.map((s) => [s, vol?.services?.[s]?.errors ?? 0] as const).filter((x) => x[1]).sort((a, b) => b[1] - a[1]), etotal = errs.reduce((a, x) => a + x[1], 0), latest = inc?.slice().sort((a, b) => +new Date(b.started_at) - +new Date(a.started_at))[0];
  const list = [...bad], title = !vol ? "Reading logs" : !vol.matched ? "No logs in this range" : list.length === 1 ? `${list[0]} is failing` : list.length ? `${list.length} services are failing` : "Everything is healthy";
  return <>
    <div className="head"><h2 style={{ fontSize: 22 }}>Overview</h2><Range value={r} set={setR} /></div>
    <div className="overview">
      <section className={`hero ${hot ? "hot" : ""}`} aria-live="polite">
        <div className="row between" style={{ alignItems: "start", marginBottom: 22 }}>
          <div><h1>{title}</h1><p className="muted" style={{ marginTop: 8 }}>{open[0] ? <>{pct(open[0].rate)} of {open[0].service} lines are errors, usually {pct(open[0].baseline)}. Started {span(Date.now() - +new Date(open[0].started_at))} ago.</> : vol?.matched ? `${compact(vol.matched)} lines from ${names.length} services in the last ${RANGES[r][0].replace(/^1 /, "")}.` : vol ? <>Send some with an ingest token. <Link href={me.role === "admin" ? "/settings" : "/engine"} style={{ textDecoration: "underline" }}>See how</Link></> : "One moment."}</p></div>
          <div className="row">{open[0] && <Link className="btn" href={`/incidents/${open[0].id}`}>Open incident</Link>}{st?.demo && me.demo && <Fault names={names} busy={hot} />}</div>
        </div>
        {vol ? <Volume hist={vol.hist} from={vol.from} to={vol.to} height={330} label="Log volume and errors" onBrush={(a, b) => router.push(exploreUrl("", [a, b]))} bands={(inc ?? []).map((i) => ({ from: +new Date(i.started_at) - 15000, to: i.resolved_at ? +new Date(i.resolved_at) : vol.to }))} /> : <div style={{ height: 330 }} />}
        <div className="row between" style={{ marginTop: 10 }}><Legend /><span className="small muted">Drag across the chart to open those logs</span></div>
      </section>
      <section className="stats" aria-label="Right now">
        <Stat label="Error rate, last minute" value={now ? pct(rate) : "–"} sub={`usually ${pct(usual)}`} />
        <Stat label="Lines per second" value={st ? compact(Math.round(st.lines_per_s)) : "–"} sub={st?.dropped ? `${compact(st.dropped)} dropped in live tail` : "none dropped"} />
        <Stat label="Open incidents" value={inc ? String(open.length) : "–"} sub={`${inc?.length ?? 0} on record`} />
        <Stat label="Slowest search, last hour" value={st ? (st.slowest_ms < 10 ? st.slowest_ms.toFixed(1) : Math.round(st.slowest_ms).toLocaleString("en")) : "–"} unit="ms" sub={st ? `over ${compact(st.stored_lines)} lines` : ""} />
      </section>
      {!!names.length && <section className="card strip" style={{ "--n": names.length <= 8 ? names.length : Math.ceil(Math.min(12, names.length) / 2) } as React.CSSProperties} aria-label="Services, worst first">{names.slice(0, 12).map((s) => { const v = vol?.services?.[s]; return <Link key={s} href={exploreUrl(`service:${s} level:ERROR,FATAL`, r)} className={`svc ${bad.has(s) ? "bad" : ""}`}><span className="name">{s}</span><Spark v={v?.eb ?? []} color={bad.has(s) ? "var(--ink)" : v?.errors ? "var(--ember-soft)" : "var(--faint)"} /><span className="small muted">{bad.has(s) ? "failing" : v?.errors ? `${compact(v.errors)} errors, ${pct(v.errors / v.total)}` : "no errors"}</span></Link>; })}</section>}
      <section className="card third"><h2>Where the errors are</h2><div className="bars">{errs.slice(0, 5).map(([s, e], i) => <Link key={s} href={exploreUrl(`service:${s} level:ERROR,FATAL`, r)} className={i ? "dim" : ""}><span style={{ overflow: "hidden", textOverflow: "ellipsis" }}>{s}</span><i style={{ width: `${(e / errs[0][1]) * 100}%` }} /><span className="mono small" style={{ textAlign: "right" }}>{pct(e / etotal)}</span></Link>)}{!errs.length && <p className="muted">No errors in this range.</p>}</div></section>
      <section className="card third"><h2>Services healthy</h2>{names.length ? <Gauge total={names.length} bad={bad.size} /> : <p className="muted" style={{ marginTop: 16 }}>No services seen yet.</p>}<p className="small muted" style={{ textAlign: "center", marginTop: 6 }}>Healthy means no open incident</p></section>
      <Latest i={latest} />
    </div></>;
}
const Stat = ({ label, value, unit, sub }: { label: string; value: string; unit?: string; sub: string }) => <div className="card stat"><span className="small muted">{label}</span><b>{value}{unit && <small>{unit}</small>}</b><span className="small muted">{sub}</span></div>;
function Latest({ i }: { i?: Incident }) {
  const { data } = useApi<{ patterns: { pattern: string; new: boolean }[] }>(i ? `e/patterns?q=${encodeURIComponent(`service:${i.service}`)}&from=${+new Date(i.started_at) - 15000}&to=${i.resolved_at ? +new Date(i.resolved_at) : +new Date(i.started_at) + 6e5}` : null);
  return <section className="card third" style={{ display: "flex", flexDirection: "column", gap: 10 }}><div className="row between"><h2>Latest incident</h2>{i && <span className={`pill ${i.state}`}>{i.state}</span>}</div>
    {i ? <><p><b style={{ fontWeight: 600 }}>{i.service}</b> reached {pct(i.rate)} errors at {when(i.started_at)}{i.resolved_at && `, for ${span(+new Date(i.resolved_at) - +new Date(i.started_at))}`}.</p>{data?.patterns[0] && <pre className="code">{data.patterns[0].pattern}</pre>}<Link className="btn sm" style={{ marginTop: "auto", alignSelf: "start" }} href={`/incidents/${i.id}`}>What happened</Link></> : <p className="muted">Nothing has gone wrong yet. When an alert rule fires, it shows up here.</p>}</section>;
}
function Fault({ names, busy }: { names: string[]; busy: boolean }) {
  const list = names.filter((n) => n !== "gateway").sort(), [s, setS] = useState("payments"), [msg, setMsg] = useState("");
  return <div style={{ position: "relative" }}><div className="row" style={{ flexWrap: "nowrap" }}><select className="field" aria-label="Service to break" value={s} onChange={(e) => setS(e.target.value)}>{(list.length ? list : ["payments"]).map((x) => <option key={x}>{x}</option>)}</select>
    <button className="btn main" disabled={busy || msg.startsWith("Broken")} onClick={async () => { try { await api("fault", { service: s }); setMsg(`Broken for 45 s. The alert needs about 15 s.`); setTimeout(() => setMsg(""), 45000); } catch (e) { setMsg(errText(e)); } }}><Zap size={16} aria-hidden />Break it</button></div><p className="small muted" role="status" style={{ position: "absolute", right: 0, top: "100%", marginTop: 5, whiteSpace: "nowrap" }}>{!busy && msg}</p></div>;
}
