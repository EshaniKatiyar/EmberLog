"use client";
import { useEffect, useState } from "react";
import { Spark } from "@/components/chart";
import { compact, offline, size, span, useApi, when } from "@/components/lib";
import { Waking } from "@/components/waking";
export default function Page() {
  const { data: s, error } = useApi<any>("e/stats", 2000), [h, setH] = useState<number[]>([]);
  useEffect(() => { if (s) setH((x) => [...x, s.lines_per_s].slice(-60)); }, [s]);
  if (offline(error)) return <Waking error={error} />; if (!s) return null;
  const cell = (l: string, v: string, sub: string) => <div className="card stat" key={l}><span className="small muted">{l}</span><b>{v}</b><span className="small muted">{sub}</span></div>;
  return <><div className="head"><h1>Engine</h1><span className="muted">Up for {span(s.uptime_s * 1000)}</span></div>{s.write_error && <p className="note err" style={{ marginBottom: 14 }}>The engine could not write to its disk. Free some space, then restart it.</p>}
    <div className="stack"><section className="hero"><p className="muted">Receiving</p><h1>{compact(Math.round(s.lines_per_s))} lines per second</h1><p className="muted" style={{ margin: "6px 0 16px" }}>{size(s.bytes_per_s)} per second, {compact(s.received)} lines since it started</p><Spark v={h} h={90} color="var(--text)" /></section>
      <div className="cells">{[
        cell("Private memory", size(s.private_kb * 1000), "What the engine itself uses"), cell("Mapped files in memory", size(s.mapped_kb * 1000), "Log pages the system can drop any time"), cell("Segments", String(s.segments), `${size(s.disk_bytes)} on disk, ${compact(s.stored_lines)} lines`), cell("Logs go back", s.oldest ? span(Date.now() - s.oldest) : "–", s.oldest ? `to ${when(s.oldest)}` : "Nothing stored yet"),
        cell("Live tails open", String(s.tails), `${compact(s.dropped)} lines dropped for slow tabs`), cell("Waiting to be stored", size(s.queued_bytes), `${compact(s.rejected)} requests told to retry`), cell("Could not parse", compact(s.unparsed), "Kept as raw text, still searchable"), cell("Slowest search", `${s.slowest_ms.toFixed(s.slowest_ms < 10 ? 1 : 0)} ms`, "In the last hour")]}</div></div></>;
}
