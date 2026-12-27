import { createHmac, randomBytes } from "node:crypto";
import { route, secret } from "@/lib/api";
/** A one-time, 60-second pass that lets this browser open a live tail directly on the engine. */
export const POST = route("guest", async () => {
  const t = `${Date.now() + 60000}.${randomBytes(12).toString("hex")}`;
  return { url: (process.env.ENGINE_PUBLIC_URL ?? "http://localhost:7700").replace(/^http/, "ws") + "/tail", ticket: `${t}.${createHmac("sha256", secret()).update(`tail.${t}`).digest("hex")}` };
});
