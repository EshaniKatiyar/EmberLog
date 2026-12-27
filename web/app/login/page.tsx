import type { Metadata } from "next";
import { redirect } from "next/navigation";
import { currentUser, DEMO } from "@/lib/auth";
import { sql } from "@/lib/db";
import { Login } from "./form";
export const dynamic = "force-dynamic";
export const metadata: Metadata = { title: "Sign in" };
export default async function Page() { if (await currentUser()) redirect("/"); return <Login fresh={!(await sql("select 1 from users where role = 'admin' limit 1")).length} demo={DEMO} key_needed={!!process.env.SETUP_KEY} />; }
