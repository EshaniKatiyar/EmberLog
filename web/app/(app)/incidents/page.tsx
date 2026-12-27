"use client";
import Link from "next/link";
import { useState } from "react";
import { errText, type Incident, pct, span, useApi, when } from "@/components/lib";
const TABS = [["", "All"], ["firing", "Firing"], ["acknowledged", "Acknowledged"], ["resolved", "Resolved"]] as const;
export default function Page() {
  const [s, setS] = useState(""), { data, error } = useApi<Incident[]>(`incidents${s && `?state=${s}`}`, 4000);
  return <><div className="head"><h1>Incidents</h1><div className="seg" role="group" aria-label="State">{TABS.map(([k, l]) => <button key={k} aria-pressed={s === k} onClick={() => setS(k)}>{l}</button>)}</div></div>
    <div className="card scroll" style={{ padding: "6px 20px" }}>{error ? <p className="err" style={{ padding: 14 }}>{errText(error)}</p> : data && !data.length ? <div className="empty"><b>{s ? `Nothing ${s}` : "No incidents yet"}</b><span>Alert rules watch every service. When one fires, it lands here.</span></div> : <table><thead><tr><th>State</th><th>Service</th><th>Error rate</th><th>Started</th><th>Lasted</th><th>Rule</th></tr></thead><tbody>{data?.map((i) => <tr key={i.id}><td><span className={`pill ${i.state}`}>{i.state}</span></td><td><Link href={`/incidents/${i.id}`} style={{ fontWeight: 600, textDecoration: "underline", textUnderlineOffset: 3, textDecorationColor: "var(--faint)" }}>{i.service}</Link></td><td className="mono">{pct(i.rate)} <span className="muted">usually {pct(i.baseline)}</span></td><td>{when(i.started_at)}</td><td>{i.resolved_at ? span(+new Date(i.resolved_at) - +new Date(i.started_at)) : `${span(Date.now() - +new Date(i.started_at))} so far`}</td><td className="muted">{i.rule}</td></tr>)}</tbody></table>}</div></>;
}
