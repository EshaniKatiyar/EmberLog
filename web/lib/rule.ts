import { Fail, num, str } from "./api";
export function cleanRule(b: any) {
  if (!["spike", "static"].includes(b.mode)) throw new Fail(400, "Unknown rule type.");
  const n = Math.round(num(b.n, "Windows checked", 1, 20));
  return { service: str(b.service, "Service", 100), mode: b.mode as string, threshold: b.mode === "spike" ? num(b.threshold, "Sensitivity", 1, 50) : num(b.threshold, "Error rate", 0.1, 100), window_s: Math.round(num(b.window_s, "Window", 1, 300)), n, k: Math.round(num(b.k, "Windows over the limit", 1, n)), min_count: Math.round(num(b.min_count, "Minimum lines", 1, 1e6)), cooldown_s: Math.round(num(b.cooldown_s, "Cooldown", 0, 86400)) };
}
