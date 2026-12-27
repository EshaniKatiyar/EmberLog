import "@fontsource-variable/hanken-grotesk";
import "@fontsource-variable/jetbrains-mono";
import "./globals.css";
import type { Metadata, Viewport } from "next";
export const metadata: Metadata = { title: { default: "Emberlog", template: "%s · Emberlog" }, description: "Self-hosted log search and error-spike alerts" };
export const viewport: Viewport = { themeColor: "#0b0b0c", viewportFit: "cover" };
export default function Root({ children }: { children: React.ReactNode }) { return <html lang="en"><body>{children}</body></html>; }
