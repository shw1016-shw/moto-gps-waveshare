// Node 18.15 (SCF runtime) lacks AbortSignal.any (added in Node 20.3).
// This shim provides the same semantics: abort when ANY input signal aborts.
export function anySignal(signals) {
  if (typeof AbortSignal.any === "function") return AbortSignal.any(signals);
  const live = signals.filter(Boolean);
  if (live.length === 0) return undefined;
  if (live.length === 1) return live[0];
  const alreadyAborted = live.find((s) => s.aborted);
  if (alreadyAborted) return alreadyAborted;
  const controller = new AbortController();
  const onAbort = () => {
    for (const s of live) s.removeEventListener("abort", onAbort);
    controller.abort(live.find((s) => s.aborted)?.reason);
  };
  for (const s of live) s.addEventListener("abort", onAbort, { once: true });
  return controller.signal;
}
