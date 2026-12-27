import { redirect } from "next/navigation";
import { Shell } from "@/components/shell";
import { currentUser, DEMO } from "@/lib/auth";
export const dynamic = "force-dynamic";
export default async function Layout({ children }: { children: React.ReactNode }) {
  const u = await currentUser(); if (!u) redirect("/login");
  return <Shell me={{ email: u.email, role: u.role, demo: DEMO }}>{children}</Shell>;
}
