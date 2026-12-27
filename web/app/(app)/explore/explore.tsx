"use client";
import { Bookmark, Link2, Radio, Search, Trash2, X } from "lucide-react";
import { usePathname, useRouter, useSearchParams } from "next/navigation";
import { useCallback, useEffect, useRef, useState } from "react";
import { Volume } from "@/components/chart";
import { api, ApiError, compact, errText, type Hit, offline, RANGES, type Result, size, useApi, when } from "@/components/lib";
import { Drawer, Logs, Trace } from "@/components/logs";
import { useMe } from "@/components/shell";
import { Waking } from "@/components/waking";
const CAP = 50000;

export function Explore() {
  const sp = useSearchParams(), router = useRouter(), path = usePathname(), q = sp.get("q") ?? "", from = sp.get("from"), to = sp.get("to"), r = sp.get("r") ?? "1h", live = sp.get("live") === "1";
  const go = useCallback((n: Record<string, string | null>) => { const s = new URLSearchParams(sp); for (const [k, v] of Object.entries(n)) v === null || v === "" ? s.delete(k) : s.set(k, v); router.push(`${path}?${s}`, { scroll: false }); }, [sp, router, path]);
  const [res, setRes] = useState<Result>(), [rows, setRows] = useState<Hit[]>([]), [err, setErr] = useState<unknown>(), [busy, setBusy] = useState(false), [sel, setSel] = useState<Hit | null>(null), [trace, setTrace] = useState<string | null>(null);
  const range = from && to ? `from=${from}&to=${to}` : `last=${RANGES[r]?.[1] ?? 36e5}`, more = useRef(false), [nonce, setNonce] = useState(0);
  useEffect(() => {
    if (live) return; const c = new AbortController(); setBusy(true);
    api<Result>(`e/query?q=${encodeURIComponent(q)}&${range}&buckets=100&limit=200&scope=explore`, undefined, "GET", c.signal).then((x) => { setRes(x); setRows(x.hits); more.current = x.more; setErr(undefined); setBusy(false); }).catch((e) => { if (c.signal.aborted || (e instanceof ApiError && e.status === 409)) return; setErr(e); setBusy(false); });
    return () => c.abort();
  }, [q, range, live, nonce]);
  const loading = useRef(false), older = useCallback(async () => {
    const l = rows.at(-1); if (!more.current || loading.current || !l || !res || rows.length >= CAP) return; loading.current = true;
    try { const x = await api<Result>(`e/query?q=${encodeURIComponent(q)}&from=${res.from}&to=${res.to}&limit=500&before_ts=${l.ts}&before_seq=${l.seq}`); more.current = x.more; setRows((o) => (o.at(-1) === l ? [...o, ...x.hits] : o)); } catch (e) { setErr(e); more.current = false; } loading.current = false;
  }, [rows, res, q]);
  const tail = useTail(live, q), filter = (t: string) => { if (!q.split(/\s+/).includes(t)) go({ q: `${q} ${t}`.trim() }); };
  useEffect(() => setSel(null), [q, range, live]);
  useEffect(() => { const k = (e: KeyboardEvent) => { if (e.key === "/" && !(e.target as HTMLElement).closest("input, select, dialog")) { e.preventDefault(); document.getElementById("q")?.focus(); } if (/^[jk]$/.test(e.key) && !(e.target as HTMLElement).closest("input, select, dialog, .logs")) document.querySelector<HTMLElement>(".logs")?.focus(); }; addEventListener("keydown", k); return () => removeEventListener("keydown", k); }, []);
  if (offline(err)) return <Waking error={err} />;
  const s = res?.stats, skipped = s ? s.segments - s.scanned : 0;
  return <div className="explore"><h1 className="sr">Explore logs</h1>
    <div className="qbar"><QueryBox q={q} run={(v) => (v === q ? setNonce((n) => n + 1) : go({ q: v }))} />
      <select className="field" style={{ width: "auto", height: 44, backgroundColor: "var(--card)" }} aria-label="Time range" disabled={live} value={from ? "custom" : r} onChange={(e) => go({ r: e.target.value, from: null, to: null })}>{from && <option value="custom">{when(+from)} to {when(+to!)}</option>}{Object.entries(RANGES).map(([k, [l]]) => <option key={k} value={k}>Last {l.replace(/^1 /, "")}</option>)}</select>
      <button className={`btn ${live ? "main" : ""}`} style={{ height: 44 }} aria-pressed={live} onClick={() => go({ live: live ? null : "1" })}><Radio size={16} aria-hidden />{live ? "Stop live tail" : "Live tail"}</button><Saved search={sp} /></div>
    {!live && <>{res && !!res.matched && <div className="card" style={{ padding: "14px 16px 8px", borderRadius: 16 }}><Volume hist={res.hist} from={res.from} to={res.to} height={104} label="Matching lines over time" onBrush={(a, b) => go({ from: String(a), to: String(b), r: null })} /></div>}
      <div className="row between small muted" role="status" style={{ minHeight: 22 }}><span>{err ? <span className="err">{errText(err)}</span> : res ? <><b style={{ color: "var(--text)" }}>{res.matched.toLocaleString("en")}</b> matching lines{res.timed_out && <span className="err"> so far. The search hit its time limit, so narrow the range.</span>}</> : "Searching"}</span>{s && !err && <span title={`Skipped by time ${s.skip_time}, service or level ${s.skip_meta}, Bloom filter ${s.skip_bloom}, token index ${s.skip_index}. Read ${s.blocks} blocks of 1,024 lines.`}>scanned {s.scanned} of {s.segments} segments{skipped ? `, skipped ${skipped}` : ""}, read {size(s.bytes)}, {s.ms < 10 ? s.ms.toFixed(1) : Math.round(s.ms)} ms</span>}</div></>}
    {live && <div className="row between small muted" role="status" style={{ minHeight: 22 }}><span>{tail.err ? <span className="err">{tail.err}</span> : tail.on ? <>Live. <b style={{ color: "var(--text)" }}>{compact(tail.total)}</b> lines since you started.</> : "Connecting"}</span>{!!tail.dropped && <span className="err">{compact(tail.dropped)} lines dropped because this tab fell behind</span>}</div>}
    <div className="panes"><div className="left">
      {live ? <><Logs rows={tail.rows} sel={sel?.seq ?? null} pick={setSel} follow={tail.follow} onFollow={tail.setFollow} />{!tail.follow && <button className="resume" onClick={() => tail.setFollow(true)}>Paused. {tail.waiting ? `${compact(tail.waiting)} new lines` : "Jump to newest"}</button>}</>
        : res && !res.matched && !err ? <div className="logs"><div className="empty"><b>No lines match</b><span>{q ? "A bare word matches whole words only. Put it in quotes to match part of a word." : "Nothing was logged in this time range."}</span><div className="row">{r !== "30d" || from ? <button className="btn" onClick={() => go({ r: "30d", from: null, to: null })}>Search the last 30 days</button> : null}{q && <button className="btn" onClick={() => go({ q: null })}>Clear the search</button>}</div></div></div>
          : <Logs rows={rows} sel={sel?.seq ?? null} pick={setSel} onEnd={older} busy={busy} />}
    </div>{sel && <Drawer h={sel} close={() => setSel(null)} filter={filter} trace={setTrace} />}</div>
    {trace && <Trace id={trace} close={() => setTrace(null)} />}</div>;
}

function QueryBox({ q, run }: { q: string; run: (q: string) => void }) {
  const [v, setV] = useState(q), [opts, setOpts] = useState<string[]>([]), [i, setI] = useState(-1), [show, setShow] = useState(false), ref = useRef<HTMLInputElement>(null);
  useEffect(() => setV(q), [q]);
  const word = () => { const c = ref.current?.selectionStart ?? v.length; const a = v.lastIndexOf(" ", c - 1) + 1; return { a, c, w: v.slice(a, c) }; };
  useEffect(() => {
    if (!show) return; const { w } = word(), t = w.replace(/^-/, ""), k = t.indexOf(":"); if (/["/]/.test(t)) { setOpts([]); return; }
    const field = k > 0 ? t.slice(0, k) : "", pre = k > 0 ? t.slice(k + 1).split(",").pop()! : t, h = setTimeout(() => api<string[]>(`e/suggest?${new URLSearchParams({ field, prefix: field === "level" ? pre.toUpperCase() : pre })}`).then((o) => { setOpts(o.filter((x) => x !== pre).slice(0, 8)); setI(-1); }).catch(() => {}), 120);
    return () => clearTimeout(h);
  }, [v, show]);
  const take = (o: string) => { const { a, c, w } = word(), k = w.indexOf(":"), head = k > 0 ? w.slice(0, Math.max(k, w.lastIndexOf(",")) + 1) : w.startsWith("-") ? "-" : "", n = v.slice(0, a) + head + (/\s/.test(o) ? `"${o}"` : o) + (k > 0 ? " " : ":"); setV(n + v.slice(c)); setTimeout(() => ref.current?.setSelectionRange(n.length, n.length)); };
  return <form className="qbox" role="search" onSubmit={(e) => { e.preventDefault(); setShow(false); run(v.trim()); }}><Search size={17} aria-hidden />
    <input ref={ref} id="q" className="field" aria-label="Search logs" role="combobox" aria-expanded={show && !!opts.length} aria-controls="opts" aria-autocomplete="list" autoComplete="off" spellCheck={false} placeholder='service:payments level:ERROR "timed out"' value={v} onFocus={() => setShow(true)} onBlur={() => setTimeout(() => setShow(false), 120)} onChange={(e) => { setV(e.target.value); setShow(true); }}
      onKeyDown={(e) => { if (e.key === "Escape") { setShow(false); e.currentTarget.blur(); } if (!opts.length || !show) return; if (e.key === "ArrowDown") { e.preventDefault(); setI((x) => (x + 1) % opts.length); } if (e.key === "ArrowUp") { e.preventDefault(); setI((x) => (x <= 0 ? opts.length : x) - 1); } if ((e.key === "Tab" && !e.shiftKey && word().w) || (e.key === "Enter" && i >= 0)) { e.preventDefault(); take(opts[Math.max(0, i)]); } }} />
    {v && <button type="button" className="btn icon sm quiet" style={{ position: "absolute", right: 7, top: 7 }} aria-label="Clear search" onClick={() => { setV(""); run(""); }}><X size={15} /></button>}
    {show && !!opts.length && <div className="menu" id="opts" role="listbox">{opts.map((o, n) => <button type="button" key={o} role="option" aria-selected={n === i} className="mono" onMouseDown={(e) => { e.preventDefault(); take(o); }}>{o}</button>)}<p className="small muted" style={{ padding: "8px 10px 4px" }}><kbd>Tab</kbd> completes. Use <span className="mono">-term</span> to exclude and <span className="mono">/regex/</span> for patterns.</p></div>}</form>;
}
function Saved({ search }: { search: URLSearchParams }) {
  const me = useMe(), router = useRouter(), [open, setOpen] = useState(false), [name, setName] = useState(""), [msg, setMsg] = useState(""), { data, reload } = useApi<{ id: number; name: string; search: string }[]>(open ? "saved" : null), box = useRef<HTMLDivElement>(null);
  useEffect(() => { const f = (e: PointerEvent) => { if (!box.current?.contains(e.target as Node)) setOpen(false); }; addEventListener("pointerdown", f); return () => removeEventListener("pointerdown", f); }, []);
  return <><button className="btn icon" style={{ height: 44, width: 44 }} aria-label="Copy link to this view" title="Copy link to this view" onClick={() => { navigator.clipboard.writeText(location.href); setMsg("Link copied"); setTimeout(() => setMsg(""), 1600); }}><Link2 size={17} /></button>
    <div className="pop" ref={box}><button className="btn icon" style={{ height: 44, width: 44 }} aria-label="Saved searches" aria-expanded={open} title="Saved searches" onClick={() => setOpen(!open)}><Bookmark size={17} /></button>{msg && !open && <div className="menu" role="status" style={{ width: "auto", padding: "8px 14px", whiteSpace: "nowrap" }}>{msg}</div>}
      {open && <div className="menu">{data?.map((s) => <div key={s.id} className="row" style={{ flexWrap: "nowrap", gap: 2 }}><button className="grow" onClick={() => { router.push(`/explore?${s.search}`); setOpen(false); }}>{s.name}</button><button style={{ width: "auto" }} aria-label={`Delete ${s.name}`} onClick={async () => { await api("saved", { id: s.id }, "DELETE"); reload(); }}><Trash2 size={14} /></button></div>)}{data && !data.length && <p className="small muted" style={{ padding: 10 }}>No saved searches yet.</p>}
        {me.role !== "guest" ? <form className="row" style={{ padding: 6, flexWrap: "nowrap" }} onSubmit={async (e) => { e.preventDefault(); await api("saved", { name, search: search.toString() || "r=1h" }); setName(""); reload(); }}><input className="field" aria-label="Name for this search" placeholder="Name this search" value={name} onChange={(e) => setName(e.target.value)} required maxLength={80} /><button className="btn main" style={{ width: "auto", background: "var(--text)" }}>Save</button></form> : <p className="small muted" style={{ padding: 10 }}>Sign in with an account to save searches.</p>}</div>}</div></>;
}
/** Opens a socket straight to the engine with a one-time ticket. Lines are kept outside React and flushed ten times a second. */
function useTail(on: boolean, q: string) {
  const [rows, setRows] = useState<Hit[]>([]), [state, set] = useState({ on: false, err: "", dropped: 0, total: 0, waiting: 0 }), [follow, setF] = useState(true), fr = useRef(true), wait = useRef<Hit[]>([]);
  const setFollow = useCallback((v: boolean) => { fr.current = v; setF(v); if (v) { const w = wait.current; wait.current = []; setRows((r) => [...r, ...w].slice(-CAP)); set((s) => ({ ...s, waiting: 0 })); } }, []);
  useEffect(() => {
    if (!on) return; let ws: WebSocket | undefined, dead = false, retry = 500, t: ReturnType<typeof setTimeout>, total = 0; const buf: Hit[] = []; let dropped = 0; setRows([]); wait.current = []; fr.current = true; setF(true); set({ on: false, err: "", dropped: 0, total: 0, waiting: 0 });
    const open = async () => {
      try { const k = await api<{ url: string; ticket: string }>("ticket", {}); if (dead) return; ws = new WebSocket(`${k.url}?${new URLSearchParams({ ticket: k.ticket, q })}`); } catch (e) { set((s) => ({ ...s, on: false, err: errText(e) })); t = setTimeout(open, 4000); return; }
      let bad = false;
      ws.onmessage = (e) => { const m = JSON.parse(e.data); if (m.error) { bad = true; set((s) => ({ ...s, err: m.error })); return; } retry = 500; buf.push(...m.lines); dropped = m.dropped; total += m.lines.length; };
      ws.onopen = () => set((s) => ({ ...s, on: true, err: "" })); ws.onclose = () => { if (dead || bad) return; set((s) => ({ ...s, on: false, err: "Connection lost, trying again." })); t = setTimeout(open, (retry = Math.min(retry * 2, 8000))); };
    };
    open(); const flush = setInterval(() => { if (!buf.length) return; const b = buf.splice(0); if (fr.current) setRows((r) => (r.length + b.length > CAP ? [...r, ...b].slice(-CAP) : [...r, ...b])); else { wait.current.push(...b); if (wait.current.length > CAP) wait.current = wait.current.slice(-CAP); } set((s) => ({ ...s, dropped, total, waiting: wait.current.length })); }, 100);
    return () => { dead = true; clearTimeout(t); clearInterval(flush); ws?.close(); };
  }, [on, q]);
  return { rows, ...state, follow, setFollow };
}
