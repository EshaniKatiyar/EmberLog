"use client";
import { useEffect, useId, useRef, useState } from "react";
import { clock, compact, when } from "./lib";

type Props = { hist: number[][]; from: number; to: number; height?: number; bands?: { from: number; to: number }[]; onBrush?: (from: number, to: number) => void; label: string; errorsOnly?: boolean; reveal?: number };
/** Lines per bucket as bars, errors as a line with its own scale. Drag to zoom when onBrush is given. */
export function Volume({ hist, from, to, height = 200, bands = [], onBrush, label, reveal = 1 }: Props) {
  const box = useRef<HTMLDivElement>(null), [w, setW] = useState(0), [at, setAt] = useState<number | null>(null), [drag, setDrag] = useState<[number, number] | null>(null), id = useId();
  useEffect(() => { const o = new ResizeObserver((e) => setW(Math.max(200, e[0].contentRect.width))); if (box.current) o.observe(box.current); return () => o.disconnect(); }, [!w]);
  const n = hist.length || 1, H = height, base = H - 20, step = w / n, sum = (b: number[]) => b.reduce((a, c) => a + c, 0), err = (b: number[]) => b[4] + b[5];
  const top = Math.max(1, ...hist.map(sum)), etop = Math.max(4, ...hist.map(err)) * 1.08, x = (t: number) => ((t - from) / (to - from)) * w, days = to - from > 864e5;
  const tick = (t: number) => (days ? when(t) : clock(t, to - from < 9e5)).replace(/^(\d\d:\d\d):00$/, "$1").replace(/^(\d\d:\d\d):\d\d$/, to - from < 9e5 ? "$&" : "$1");
  const pos = (e: React.PointerEvent) => Math.min(w, Math.max(0, e.clientX - e.currentTarget.getBoundingClientRect().left)), shown = Math.ceil(n * reveal);
  const pts = hist.slice(0, shown).map((b, i) => `${(i + 0.5) * step},${base - (err(b) / etop) * (base - 14)}`), h = at === null ? null : hist[at], total = hist.reduce((a, b) => a + sum(b), 0), errors = hist.reduce((a, b) => a + err(b), 0);
  const ticks = w < 480 ? 3 : 6;
  if (!w) return <div ref={box} style={{ height: H }} />; // measured first, so times are only ever drawn in the reader's own time zone
  return (
    <div ref={box} style={{ position: "relative" }}>
      <svg width={w} height={H} role="img" aria-label={`${label}. ${compact(total)} lines, ${compact(errors)} errors.`} style={{ display: "block", touchAction: "pan-y", cursor: onBrush ? "crosshair" : undefined }}
        onPointerMove={(e) => { const p = pos(e); setAt(Math.min(n - 1, Math.floor(p / step))); setDrag((d) => d && [d[0], p]); }} onPointerLeave={() => { setAt(null); }}
        onPointerDown={(e) => { if (onBrush && e.button === 0) { e.currentTarget.setPointerCapture(e.pointerId); const p = pos(e); setDrag([p, p]); } }}
        onPointerUp={() => { if (drag && onBrush && Math.abs(drag[1] - drag[0]) > 5) { const [a, b] = [Math.min(...drag), Math.max(...drag)].map((p) => from + (p / w) * (to - from)); onBrush(Math.floor(a), Math.ceil(b)); } setDrag(null); }}>
        <clipPath id={id}><rect width={w} height={base} /></clipPath>
        <g clipPath={`url(#${id})`}>
          {bands.map((b, i) => <rect key={i} x={x(b.from)} width={Math.max(3, x(b.to) - x(b.from))} y={0} height={base} fill="var(--band)" />)}
          {hist.slice(0, shown).map((b, i) => { const t = (sum(b) / top) * (base - 14), wn = (b[3] / top) * (base - 14), bw = Math.max(1, step - (step > 5 ? 2 : 0.5)); return <g key={i} opacity={at === null || at === i ? 1 : 0.7}><rect x={i * step} width={bw} y={base - t} height={t} rx={Math.min(2, bw / 3)} fill="var(--bar, #55555a)" /><rect x={i * step} width={bw} y={base - wn} height={wn} fill="var(--barWarn, var(--amber))" /></g>; })}
          {pts.length > 1 && <polyline points={pts.join(" ")} fill="none" stroke="var(--err, var(--ember))" strokeWidth={2.5} strokeLinejoin="round" strokeLinecap="round" />}
          {drag && <rect x={Math.min(...drag)} width={Math.abs(drag[1] - drag[0])} y={0} height={base} fill="rgb(255 255 255 / .16)" />}
        </g>
        {Array.from({ length: ticks }, (_, i) => { const f = (i + 0.02) / (ticks - 0.96); return <text key={i} x={Math.min(w, f * w)} y={H - 4} fontSize={12} fill="var(--axis, var(--muted))" textAnchor={i === 0 ? "start" : i === ticks - 1 ? "end" : "middle"} style={{ fontVariantNumeric: "tabular-nums" }}>{tick(from + f * (to - from))}</text>; })}
      </svg>
      {h && !drag && <div className="mono" style={{ position: "absolute", pointerEvents: "none", top: 0, left: Math.min(w - 172, Math.max(0, (at! + 0.5) * step - 86)), width: 172, background: "#0b0b0c", color: "#f1f1ef", borderRadius: 12, padding: "9px 12px", fontSize: 12, zIndex: 2 }}>
        <div style={{ color: "#a4a4a6" }}>{tick(from + at! * ((to - from) / n))}</div><div className="row between"><span>lines</span><span>{sum(h).toLocaleString("en")}</span></div><div className="row between"><span>warnings</span><span>{h[3]}</span></div><div className="row between" style={{ color: "#ff7a54" }}><span>errors</span><span>{err(h)}</span></div>
      </div>}
    </div>
  );
}
export const Legend = () => <div className="row small muted" style={{ gap: 16 }}>{[["var(--bar)", "All lines", 10], ["var(--barWarn)", "Warnings", 10], ["var(--err)", "Errors, own scale", 3]].map(([c, t, h]) => <span key={t as string} className="row" style={{ gap: 7 }}><i style={{ width: 12, height: h as number, background: c as string, borderRadius: 2 }} />{t}</span>)}</div>;
export function Spark({ v, h = 26, color = "var(--ember)" }: { v: number[]; h?: number; color?: string }) {
  const m = Math.max(3, ...v), n = v.length; if (n < 2) return <svg height={h} aria-hidden />;
  return <svg viewBox={`0 0 100 ${h}`} preserveAspectRatio="none" width="100%" height={h} aria-hidden><polyline points={v.map((x, i) => `${(i / (n - 1)) * 100},${h - 2 - (x / m) * (h - 5)}`).join(" ")} fill="none" stroke={color} strokeWidth={1.75} vectorEffect="non-scaling-stroke" strokeLinejoin="round" /></svg>;
}
/** One segment per service. The number is a plain count, not a score. */
export function Gauge({ total, bad }: { total: number; bad: number }) {
  const R = 74, C = 90, gap = total > 1 ? 4 : 0, sweep = 180 / Math.max(1, total);
  const p = (a: number) => { const r = ((180 - a) * Math.PI) / 180; return `${C + R * Math.cos(r)} ${C - R * Math.sin(r)}`; };
  return <svg viewBox="0 0 180 104" width="100%" style={{ maxWidth: 260, display: "block", margin: "6px auto 0" }} role="img" aria-label={`${total - bad} of ${total} services healthy`}>
    {Array.from({ length: total }, (_, i) => <path key={i} d={`M ${p(i * sweep + gap / 2)} A ${R} ${R} 0 0 1 ${p((i + 1) * sweep - gap / 2)}`} fill="none" strokeWidth={18} stroke={i < total - bad ? "var(--green)" : "var(--ember)"} />)}
    <text x={C} y={86} textAnchor="middle" fontSize={34} fontWeight={560} fill="var(--text)" letterSpacing={-1}>{total - bad}<tspan fontSize={16} fill="var(--muted)" letterSpacing={0}> of {total}</tspan></text>
  </svg>;
}
