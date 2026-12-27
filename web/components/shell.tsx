"use client";
import { Activity, BellRing, Command, LayoutDashboard, LogOut, Search, Settings, Siren } from "lucide-react";
import Link from "next/link";
import { usePathname, useRouter } from "next/navigation";
import { createContext, useContext, useEffect, useMemo, useRef, useState } from "react";
import { api, type Incident, type Me, useApi } from "./lib";

const MeCtx = createContext<Me>({ email: "", role: "guest", demo: false });
export const useMe = () => useContext(MeCtx);
const NAV = [["/", "Overview", LayoutDashboard, "o"], ["/explore", "Explore", Search, "e"], ["/incidents", "Incidents", Siren, "i"], ["/rules", "Alert rules", BellRing, "r"], ["/engine", "Engine", Activity, "n"], ["/settings", "Settings", Settings, "s"]] as const;

export const Mark = () => <svg width={26} height={26} viewBox="0 0 32 32" aria-hidden><rect width="32" height="32" rx="9" fill="#FF4D1C" /><path d="M7 11h9M7 16h5M7 21h12" stroke="#160703" strokeWidth="3" strokeLinecap="round" /><circle cx="23" cy="13.5" r="3.5" fill="#160703" /></svg>;

export function Shell({ me, children }: { me: Me; children: React.ReactNode }) {
  const path = usePathname(), router = useRouter(), [open, setOpen] = useState(false), nav = NAV.filter(([h]) => h !== "/settings" || me.role === "admin");
  const { data } = useApi<Incident[]>("incidents?state=firing", 5000);
  useEffect(() => {
    let g = 0;
    const key = (e: KeyboardEvent) => {
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "k") { e.preventDefault(); setOpen((o) => !o); return; }
      const t = e.target as HTMLElement; if (e.metaKey || e.ctrlKey || e.altKey || t.closest("input, select, textarea, dialog")) return;
      if (e.key === "g") { g = Date.now(); return; }
      const to = nav.find((n) => n[3] === e.key); if (to && Date.now() - g < 1200) { g = 0; e.preventDefault(); router.push(to[0]); return; }
      if (e.key === "/" && path !== "/explore") { e.preventDefault(); router.push("/explore"); }
      if (e.key === "?") setOpen(true);
    };
    addEventListener("keydown", key); return () => removeEventListener("keydown", key);
  }, [router, path, me.role]);
  return (
    <MeCtx.Provider value={me}>
      <a className="sr" href="#main">Skip to content</a>
      <div className="shell">
        <nav className="rail" aria-label="Main">
          <Link href="/" className="brand"><Mark />Emberlog</Link>
          {nav.map(([href, label, Icon]) => <Link key={href} href={href} className="nav" aria-current={(href === "/" ? path === "/" : path.startsWith(href)) ? "page" : undefined}><Icon size={18} aria-hidden />{label}{href === "/incidents" && !!data?.length && <span className="count" aria-label={`${data.length} firing`}>{data.length}</span>}</Link>)}
          <div className="foot">
            <button className="btn" onClick={() => setOpen(true)}><Command size={15} aria-hidden /><span className="grow" style={{ textAlign: "left" }}>Commands</span><kbd>⌘K</kbd></button>
            <div className="row between small muted" style={{ paddingLeft: 10, flexWrap: "nowrap" }}><span style={{ overflow: "hidden", textOverflow: "ellipsis" }} title={me.email}>{me.email}</span>
              <button className="btn icon sm quiet" aria-label="Sign out" title="Sign out" onClick={async () => { await api("auth", { action: "logout" }); location.href = "/login"; }}><LogOut size={15} /></button></div>
          </div>
        </nav>
        <main id="main">{children}</main>
      </div>
      {open && <Palette close={() => setOpen(false)} nav={nav} />}
    </MeCtx.Provider>
  );
}
function Palette({ close, nav }: { close: () => void; nav: readonly (typeof NAV)[number][] }) {
  const ref = useRef<HTMLDialogElement>(null), router = useRouter(), [q, setQ] = useState(""), [i, setI] = useState(0), { data: saved } = useApi<{ id: number; name: string; search: string }[]>("saved");
  useEffect(() => { ref.current?.showModal(); }, []);
  const items = useMemo(() => {
    const go = (h: string) => () => router.push(h);
    const all: [string, string, () => void][] = [...nav.map(([h, l, , k]) => [`Go to ${l}`, `g ${k}`, go(h)] as [string, string, () => void]), ["Show errors from the last hour", "", go("/explore?q=level%3AERROR&r=1h")], ["Start live tail", "", go("/explore?live=1")], ...(saved ?? []).map((s) => [s.name, "saved search", go(`/explore?${s.search}`)] as [string, string, () => void])];
    const f = all.filter(([l]) => l.toLowerCase().includes(q.toLowerCase())); return q.trim() ? [...f, [`Search logs for ${q}`, "↵", go(`/explore?q=${encodeURIComponent(q)}`)] as [string, string, () => void]] : f;
  }, [q, saved, nav, router]);
  const run = (n: number) => { items[n]?.[2](); close(); };
  return <dialog ref={ref} onClose={close} onClick={(e) => { if (e.target === ref.current) close(); }} aria-label="Command palette">
    <input autoFocus className="field big" placeholder="Type a command or a search" aria-label="Command" value={q} onChange={(e) => { setQ(e.target.value); setI(0); }} onKeyDown={(e) => { if (e.key === "ArrowDown") { e.preventDefault(); setI((x) => Math.min(items.length - 1, x + 1)); } if (e.key === "ArrowUp") { e.preventDefault(); setI((x) => Math.max(0, x - 1)); } if (e.key === "Enter") run(i); }} />
    <div className="menu" role="listbox">{items.map(([l, k], n) => <button key={l + n} role="option" aria-selected={n === i} onMouseEnter={() => setI(n)} onClick={() => run(n)}><span className="grow">{l}</span>{k && <kbd>{k}</kbd>}</button>)}</div>
    <p className="small muted" style={{ padding: "10px 20px 14px", borderTop: "1px solid var(--line)" }}><kbd>/</kbd> search · <kbd>j</kbd> <kbd>k</kbd> move in the log · <kbd>Enter</kbd> open a line · <kbd>Esc</kbd> close</p>
  </dialog>;
}
