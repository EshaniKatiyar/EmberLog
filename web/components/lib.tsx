"use client";
import { useCallback, useEffect, useRef, useState } from "react";

export type Hit = { ts: number; seq: string; level: string; service: string; line: string };
export type Stats = Record<"ms" | "segments" | "scanned" | "skip_time" | "skip_meta" | "skip_bloom" | "skip_index" | "blocks" | "bytes", number>;
export type Svc = { total: number; errors: number; eb: number[]; tb: number[] };
export type Result = { hits: Hit[]; more: boolean; from: number; to: number; hist: number[][]; matched: number; timed_out: boolean; stats: Stats; services?: Record<string, Svc> };
export type Incident = { id: string; rule: string; service: string; state: string; started_at: string; resolved_at: string | null; acked_by: string | null; rate: number; baseline: number; total: number; errors: number; window_s: number; note: string; deliveries?: { id: number; target: string; event: string; status: string; attempts: number; last_error: string | null; updated_at: string }[] };
export type Me = { email: string; role: "admin" | "viewer" | "guest"; demo: boolean };

export class ApiError extends Error { constructor(public status: number, m: string) { super(m); } }
export async function api<T = any>(path: string, body?: unknown, method = body === undefined ? "GET" : "POST", signal?: AbortSignal): Promise<T> {
  const r = await fetch(`/api/${path}`, { method, signal, headers: body === undefined ? {} : { "content-type": "application/json" }, body: body === undefined ? undefined : JSON.stringify(body) });
  const j = await r.json().catch(() => ({ error: `The server answered ${r.status}` }));
  if (r.status === 401 && !location.pathname.startsWith("/login")) location.href = "/login";
  if (!r.ok) throw new ApiError(r.status, j.error ?? "Request failed"); return j;
}
export const offline = (e: unknown) => e instanceof ApiError && e.status === 503;
/** Loads a path, and reloads it every `every` ms while the tab is visible. */
export function useApi<T>(path: string | null, every = 0) {
  const [data, setData] = useState<T>(), [error, setError] = useState<unknown>(), [n, setN] = useState(0), last = useRef<string>(undefined);
  useEffect(() => {
    if (!path) return;
    const base = path.split("?")[0]; if (last.current !== base) { setData(undefined); last.current = base; }
    const c = new AbortController(); let t: ReturnType<typeof setTimeout>;
    const go = async () => {
      let wait = every;
      if (!document.hidden) try { setData(await api<T>(path, undefined, "GET", c.signal)); setError(undefined); } catch (e) { if (c.signal.aborted) return; setError(e); if (offline(e)) wait = every || 4000; }
      if (wait) t = setTimeout(go, wait);
    };
    go(); return () => { c.abort(); clearTimeout(t); };
  }, [path, every, n]);
  return { data, error, reload: useCallback(() => setN((x) => x + 1), []) };
}
export const RANGES: Record<string, [string, number]> = { "15m": ["15 min", 9e5], "1h": ["1 hour", 36e5], "6h": ["6 hours", 216e5], "24h": ["24 hours", 864e5], "7d": ["7 days", 6048e5], "30d": ["30 days", 2592e6] };
export function Range({ value, set }: { value: string; set: (v: string) => void }) {
  return <div className="seg" role="group" aria-label="Time range">{Object.entries(RANGES).slice(0, 5).map(([k]) => <button key={k} aria-pressed={k === value} onClick={() => set(k)}>{k}</button>)}</div>;
}
const two = (n: number, w = 2) => String(n).padStart(w, "0");
export const clock = (t: number, ms = true) => { const d = new Date(t); return `${two(d.getHours())}:${two(d.getMinutes())}:${two(d.getSeconds())}${ms ? "." + two(d.getMilliseconds(), 3) : ""}`; };
export const when = (t: number | string) => new Date(t).toLocaleString(undefined, { day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
export const pct = (x: number) => `${(x * 100).toFixed(x < 0.0995 ? 1 : 0)}%`;
export const compact = (n: number) => new Intl.NumberFormat("en", { notation: n >= 10000 ? "compact" : "standard", maximumFractionDigits: 1 }).format(n);
export const size = (b: number) => (b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : b >= 1e6 ? `${(b / 1e6).toFixed(b < 1e7 ? 1 : 0)} MB` : `${(b / 1e3).toFixed(0)} KB`);
export const span = (ms: number) => { const s = Math.max(0, Math.round(ms / 1000)); return s < 90 ? `${s} s` : s < 5400 ? `${Math.round(s / 60)} min` : s < 172800 ? `${Math.round(s / 3600)} h` : `${Math.round(s / 86400)} days`; };
export const Level = ({ l }: { l: string }) => <span className={`lv ${l}`}>{l}</span>;
export const errText = (e: unknown) => (e instanceof Error ? e.message : String(e));
export function fields(line: string): Record<string, unknown> | null { try { const j = JSON.parse(line); return j && typeof j === "object" && !Array.isArray(j) ? j : null; } catch { const m = [...line.matchAll(/([^\s="]+)=("(?:[^"\\]|\\.)*"|\S*)/g)]; return m.length > 1 ? Object.fromEntries(m.map((x) => [x[1], x[2].replace(/^"|"$/g, "")])) : null; } }
export const message = (line: string) => { const f = fields(line); const m = f?.msg ?? f?.message; if (m == null) return line; const code = f?.code ?? f?.err; return code ? `${m}  ${code}` : String(m); };
export const quote = (v: string) => (/[\s",]/.test(v) ? `"${v.replace(/"/g, '\\"')}"` : v);
export const exploreUrl = (q: string, r?: string | [number, number]) => `/explore?${new URLSearchParams({ ...(q && { q }), ...(typeof r === "string" ? { r } : r ? { from: String(Math.floor(r[0])), to: String(Math.ceil(r[1])) } : {}) })}`;
