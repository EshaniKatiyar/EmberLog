"use client";
import { useVirtualizer } from "@tanstack/react-virtual";
import { Minus, Plus, Waypoints, X } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { api, clock, errText, fields, type Hit, Level, message, quote, type Result, when } from "./lib";

/** Virtualised log rows: only what is on screen is in the DOM. */
export function Logs({ rows, sel, pick, onEnd, follow, onFollow, busy }: { rows: Hit[]; sel: string | null; pick: (h: Hit | null) => void; onEnd?: () => void; follow?: boolean; onFollow?: (v: boolean) => void; busy?: boolean }) {
  const box = useRef<HTMLDivElement>(null), v = useVirtualizer({ count: rows.length, getScrollElement: () => box.current, estimateSize: () => 27, overscan: 16, getItemKey: (i) => rows[i].seq });
  const items = v.getVirtualItems(), end = items.at(-1)?.index ?? 0, prev = useRef(0);
  useEffect(() => { if (onEnd && rows.length && end > rows.length - 40) onEnd(); }, [end, rows.length, onEnd]);
  useEffect(() => { if (follow && rows.length) v.scrollToIndex(rows.length - 1, { align: "end" }); }, [follow, rows, v]);
  const key = (e: React.KeyboardEvent) => {
    const i = rows.findIndex((r) => r.seq === sel), to = { j: i + 1, ArrowDown: i + 1, k: i - 1, ArrowUp: i - 1, PageDown: i + 20, PageUp: i - 20, Home: 0, End: rows.length - 1 }[e.key];
    if (e.key === "Escape") return pick(null);
    if (to === undefined || e.metaKey || e.ctrlKey) return; e.preventDefault(); const n = Math.min(rows.length - 1, Math.max(0, to)); if (rows[n]) { pick(rows[n]); v.scrollToIndex(n); }
  };
  return <div ref={box} className="logs" tabIndex={0} role="listbox" aria-label="Log lines" aria-busy={busy} aria-activedescendant={sel ? `l${sel}` : undefined} onKeyDown={key}
    onScroll={(e) => { const t = e.currentTarget, up = t.scrollTop < prev.current - 2; prev.current = t.scrollTop; if (onFollow) { if (up && follow) onFollow(false); else if (!follow && !up && t.scrollHeight - t.scrollTop - t.clientHeight < 8) onFollow(true); } }}>
    <div style={{ height: v.getTotalSize(), position: "relative" }}>{items.map((it) => { const h = rows[it.index]; return <div key={it.key} id={`l${h.seq}`} role="option" aria-selected={h.seq === sel} className="line" style={{ transform: `translateY(${it.start}px)` }} onClick={() => pick(h.seq === sel ? null : h)}><span className="t">{clock(h.ts)}</span><Level l={h.level} /><span className="s">{h.service}</span><span>{message(h.line)}</span></div>; })}</div>
  </div>;
}
export function Drawer({ h, close, filter, trace }: { h: Hit; close: () => void; filter?: (term: string) => void; trace?: (id: string) => void }) {
  const f = fields(h.line), id = f && (f.trace_id ?? f.traceId ?? f.trace), [copied, setCopied] = useState(false);
  return <aside className="card drawer" aria-label="Log line details"><div className="row between" style={{ marginBottom: 12 }}><Level l={h.level} /><div className="row" style={{ gap: 4 }}><button className="btn sm" onClick={() => { navigator.clipboard.writeText(h.line); setCopied(true); setTimeout(() => setCopied(false), 1500); }}>{copied ? "Copied" : "Copy"}</button><button className="btn icon sm quiet" aria-label="Close details" onClick={close}><X size={16} /></button></div></div>
    <p style={{ fontSize: 16, overflowWrap: "anywhere", marginBottom: 6 }}>{message(h.line)}</p><p className="small muted" style={{ marginBottom: 14 }}>{when(h.ts)}, {clock(h.ts)}</p>
    {id && trace ? <button className="btn" style={{ marginBottom: 14 }} onClick={() => trace(String(id))}><Waypoints size={16} aria-hidden />Follow this request</button> : null}
    {f ? <div>{Object.entries(f).map(([k, v]) => { const s = typeof v === "object" ? JSON.stringify(v, null, 2) : String(v), ok = filter && typeof v !== "object" && !["ts", "time", "timestamp", "msg", "message"].includes(k) && s; return <div key={k} className="kv"><span className="k">{k}</span><span className="v">{s}</span><span style={{ display: "flex", gap: 2 }}>{ok && <><button className="btn icon sm quiet" style={{ width: 24, minHeight: 24 }} aria-label={`Only ${k} ${s}`} title="Show only this" onClick={() => filter(`${k}:${quote(s)}`)}><Plus size={14} /></button><button className="btn icon sm quiet" style={{ width: 24, minHeight: 24 }} aria-label={`Hide ${k} ${s}`} title="Hide this" onClick={() => filter(`-${k}:${quote(s)}`)}><Minus size={14} /></button></>}</span></div>; })}</div> : <pre className="code">{h.line}</pre>}
  </aside>;
}
/** Every line of one request, across services, in time order. */
export function Trace({ id, close }: { id: string; close: () => void }) {
  const ref = useRef<HTMLDialogElement>(null), [r, setR] = useState<Hit[]>(), [err, setErr] = useState("");
  useEffect(() => { ref.current?.showModal(); api<Result>(`e/query?${new URLSearchParams({ q: `trace_id:${quote(id)}`, from: "0", limit: "500" })}`).then((x) => setR(x.hits.reverse())).catch((e) => setErr(errText(e))); }, [id]);
  const t0 = r?.[0]?.ts ?? 0, w = Math.max(1, (r?.at(-1)?.ts ?? 0) - t0);
  return <dialog ref={ref} onClose={close} onClick={(e) => { if (e.target === ref.current) close(); }} style={{ width: "min(860px, calc(100vw - 32px))", marginTop: "7vh" }} aria-label="Request trace"><div style={{ padding: 22, maxHeight: "80vh", overflow: "auto" }}>
    <div className="row between"><div><h2 style={{ fontSize: 20 }}>One request, start to finish</h2><p className="mono small muted">{id}{r && `, ${r.length} lines in ${w} ms`}</p></div><button className="btn icon quiet" aria-label="Close trace" onClick={close}><X size={18} /></button></div>
    <p className="err">{err}</p><div style={{ marginTop: 14 }}>{r?.map((h) => <div key={h.seq} className={`trace ${/ERROR|FATAL/.test(h.level) ? "bad" : ""}`}><span className="muted">+{h.ts - t0} ms</span><Level l={h.level} /><div><b style={{ fontWeight: 600 }}>{h.service}</b> <span>{message(h.line)}</span><i style={{ marginLeft: `${((h.ts - t0) / w) * 92}%`, width: "8%" }} /></div></div>)}{r && !r.length && <p className="muted">These lines are no longer stored.</p>}</div></div></dialog>;
}
