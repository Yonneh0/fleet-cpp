// board-graphs.js — the fleet activity trackers for the status page (fleet-cpp).
//
// The design law (AGENTS.md §2) puts the inference and memory graphs and activity
// monitors on this page and nothing else on them: no content, no detail, no
// controls. This module draws exactly that from the ONE document the daemon
// already answers — GET /api/board — and invents no door. Each host's serves[]
// becomes an inference tracker; the memoryd host's memory slot becomes a memory
// tracker. Everything is painted with the end-of-era vocabulary common.js already
// exposes (UI.chip -> .machine-chips / .chip / .cr), so no new layout or style is
// introduced. Loaded after common.js inside fleetAuth.ready (index.html), so the
// wrapped fetch carries the validated credential and window.ols is defined.
(function () {
  const UI = window.ols;
  if (!UI || typeof UI.chip !== "function") return; // chrome not up: draw nothing

  const CONTAINER = "board-activity";
  const POLL_MS = 5000; // the collector re-scans every interval_s; 5 s reads fresh

  // A number the payload actually carries, else null. JSON null, absent, or a
  // string are all "no reading", never a zero to paint over a hole.
  function num(v) {
    return typeof v === "number" && isFinite(v) ? v : null;
  }

  // ---- inference tracker: one chip per serve row -------------------------
  // The readings are the serve's own: request count and the decode p50 the
  // collector computes over the requests[] window. The gauge is gpu_util_pct,
  // the one figure already on a 0..100 scale.
  function inferenceChip(host, serve) {
    const name = host.name || host.id || "?";
    const lines = [name + " · " + (host.state || "?")];
    if (serve && serve.ok) {
      const req = num(serve.requests);
      if (req !== null) lines.push(req + " req");
      const perf = serve.perf && serve.perf.decode_tok_s;
      const tok = perf ? num(perf.p50) : null;
      if (tok !== null) lines.push(tok.toFixed(1) + " tok/s");
    } else {
      lines.push("serve down");
    }
    let kind = "err";
    if (serve && serve.ok) kind = host.stale ? "warn" : "ok";
    return { text: lines.join("\n"), kind: kind, fill: serve ? num(serve.gpu_util_pct) : null };
  }

  // ---- memory tracker: the memoryd slot on the one host that carries it --
  // Only the memoryd box publishes a memory object (collector.hpp), so this
  // chip appears exactly there. Queue depth over its max is the gauge.
  function memoryChip(mem) {
    const lines = ["memoryd · " + (mem.ok ? "ok" : mem.code || "down")];
    const depth = num(mem.queue_depth);
    if (depth !== null) {
      const max = num(mem.queue_max);
      lines.push(max !== null ? "queue " + depth + "/" + max : "queue " + depth);
    }
    const fuel = num(mem.t0);
    if (fuel !== null) lines.push("fuel t0 " + fuel);
    let fill = 0;
    const d = num(mem.queue_depth);
    const m = num(mem.queue_max);
    if (d !== null && m !== null && m > 0) fill = Math.round((d / m) * 100);
    return { text: lines.join("\n"), kind: mem.ok ? "ok" : "err", fill: fill };
  }

  function addChip(box, spec) {
    const node = document.createElement("span");
    box.appendChild(node);
    UI.chip(node, spec.text, spec.kind, undefined, spec.fill);
  }

  function render(board) {
    const box = document.getElementById(CONTAINER);
    if (!box) return;
    box.textContent = ""; // rebuild each tick: a stale chip must not outlive its host
    const hosts = Array.isArray(board.hosts) ? board.hosts : [];
    for (const host of hosts) {
      if (!host || typeof host !== "object") continue;
      const serves = Array.isArray(host.serves) ? host.serves : [];
      for (const serve of serves) {
        if (serve && typeof serve === "object") addChip(box, inferenceChip(host, serve));
      }
      const mem = host.memory;
      if (mem && typeof mem === "object") addChip(box, memoryChip(mem));
    }
  }

  let busy = false;
  async function tick() {
    if (busy) return; // a slow answer waits rather than stacking fetches
    busy = true;
    let board = null;
    try {
      const res = await fetch("/api/board");
      if (res.ok) board = await res.json();
    } catch (e) {
      /* the trackers keep the last truth they were given */
    } finally {
      busy = false;
    }
    if (!board || typeof board !== "object" || !Array.isArray(board.hosts)) return;
    render(board);
  }

  tick();
  setInterval(tick, POLL_MS);
})();