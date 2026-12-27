"use client";
import { useState } from "react";
import { Recording } from "@/components/waking";
import { api, errText } from "@/components/lib";
import { Mark } from "@/components/shell";
export function Login({ fresh, demo, key_needed }: { fresh: boolean; demo: boolean; key_needed: boolean }) {
  const [setup, setSetup] = useState(fresh && !demo), [err, setErr] = useState(""), [busy, setBusy] = useState(false);
  const go = async (b: object) => { setBusy(true); setErr(""); try { await api("auth", b); location.href = "/"; } catch (e) { setErr(errText(e)); setBusy(false); } };
  return <div className="login">
    <div className="poster"><div className="row" style={{ fontWeight: 650, fontSize: 19 }}><svg width="28" height="28" viewBox="0 0 32 32" aria-hidden><rect width="32" height="32" rx="9" fill="#160703" /><path d="M7 11h9M7 16h5M7 21h12" stroke="#FF4D1C" strokeWidth="3" strokeLinecap="round" /><circle cx="23" cy="13.5" r="3.5" fill="#FF4D1C" /></svg>Emberlog</div><h1>Find the line that broke it.</h1><Recording /></div>
    <form onSubmit={(e) => { e.preventDefault(); const f = new FormData(e.currentTarget); go({ action: setup ? "setup" : "login", ...Object.fromEntries(f) }); }}>
      <Mark /><h2 style={{ fontSize: 24 }}>{setup ? "Create the admin account" : "Sign in"}</h2>
      {demo && !setup && <><button type="button" className="btn main" style={{ justifyContent: "center", minHeight: 46 }} disabled={busy} onClick={() => go({ action: "demo" })}>Open the demo</button><p className="small muted">No account needed. You can search, watch and break a service, but not change settings.</p></>}
      <label className="f">Email<input className="field" name="email" type="email" autoComplete="username" required /></label>
      <label className="f">Password{setup && ", at least 10 characters"}<input className="field" name="password" type="password" autoComplete={setup ? "new-password" : "current-password"} minLength={setup ? 10 : 1} required /></label>
      {setup && key_needed && <label className="f">Setup key, from the server settings<input className="field" name="setup_key" type="password" required /></label>}
      <p className="err" role="alert">{err}</p>
      <button className={`btn ${demo && !setup ? "" : "main"}`} style={{ justifyContent: "center", minHeight: 46 }} disabled={busy}>{setup ? "Create account" : "Sign in"}</button>
      {fresh && demo && <button type="button" className="btn quiet" onClick={() => setSetup(!setup)}>{setup ? "Back to sign in" : "Set up the admin account"}</button>}
    </form></div>;
}
