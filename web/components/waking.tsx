"use client";
import { useEffect, useState } from "react";
import rec from "@/lib/recording.json";
import { Volume } from "./chart";
import { api, offline } from "./lib";
/** Replays bucket counts recorded from the demo generator (see scripts/record.mjs). */
export function Recording() {
  const [p, setP] = useState(1);
  useEffect(() => { if (matchMedia("(prefers-reduced-motion: reduce)").matches) return; let s = performance.now(), f = 0; const go = (t: number) => { const e = (t - s) / 6000; if (e > 1.5) s = t; setP(Math.min(1, e)); f = requestAnimationFrame(go); }; f = requestAnimationFrame(go); return () => cancelAnimationFrame(f); }, []);
  const to = 1767250800000, from = to - rec.ms, k = rec.ms / rec.hist.length;
  return <div><Volume hist={rec.hist} from={from} to={to} height={210} reveal={p} label="A recorded incident" bands={p >= rec.band[1] / rec.hist.length ? [{ from: from + rec.band[0] * k, to: from + rec.band[1] * k }] : []} /><p className="small" style={{ marginTop: 8, opacity: 0.85 }}>Recorded demo incident: the payments service times out for four minutes.</p></div>;
}
/** Shown while the engine is unreachable, for example while a free host wakes it up. */
export function Waking({ error }: { error: unknown }) {
  const [s, setS] = useState(0);
  useEffect(() => { const t = setInterval(() => setS((x) => x + 1), 1000); return () => clearInterval(t); }, []);
  useEffect(() => { if (offline(error) && s && s % 4 === 0) api("e/stats").then(() => location.reload()).catch(() => {}); }, [s, error]);
  return <div className="hero" style={{ maxWidth: 860, margin: "6vh auto" }}><h1>The engine is starting</h1><p className="muted" style={{ margin: "10px 0 22px", maxWidth: "56ch" }} role="status">On a free host it sleeps when nobody is watching, and takes about a minute to wake. This page continues by itself. Waited {s} s.</p><Recording /></div>;
}
