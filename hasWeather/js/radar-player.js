// ===== RADAR ANIMATION PLAYER =====
//
// Everything between "a radar frame exists at the WMS" and "pixels move on the
// page". It owns:
//
//   * a poll loop that reads the layer's `time` dimension and pulls only frames
//     that are actually new (the source refreshes every ~2 minutes; asking more
//     often just re-downloads the same image),
//   * a small ring buffer of decoded frames, despeckled once on arrival by
//     RadarImage so that motion estimation sees smooth reflectivity instead of
//     quantisation noise,
//   * dense optical flow between consecutive frames (RadarMotion), solved off
//     the animation path,
//   * a render loop that walks a playhead across that ring buffer and draws
//     motion-compensated in-between frames, so the radar drifts rather than
//     snapping, at a frame rate well above the 5 fps floor.
//
// Cost model, because it matters: smoothing (~60 ms) and flow solving (~20 ms)
// happen once per new frame, off the render path. The per-render cost is a
// single warp + putImageData, which is what the frame budget is sized against.

(function (global) {
  'use strict';

  // ----- tuning -------------------------------------------------------------
  const MAX_FRAMES = 6;         // ring depth: ~12 minutes of radar history
  const BOOTSTRAP_FRAMES = 4;   // frames pulled on a cold start (keeps first paint fast)
  const DWELL_MS = 2400;        // wall time the loop spends on one source frame
  const TARGET_FPS = 15;        // render budget; adapts down if warping gets expensive
  const MIN_FPS = 5;            // hard floor — never animate slower than this
  const FLOW_GRID = 128;
  const FLOW_ITERATIONS = 64;
  const FLOW_KAPPA = 0.2;       // Horn–Schunck smoothness (tuned on real pairs)
  const FLOW_BLUR = 1;          // post-solve box blur, in grid cells
  const FLOW_MAX_CELLS = 12;    // sanity bound: beyond this the estimate is noise
  const FLOW_MAX_CELLS_PER_SOURCE = 1.6; // adjacent frames more than this apart get no flow
  const FLOW_CACHE_MAX = 48;

  // Uniform zero displacement. Used when a pair has no usable flow — most
  // importantly the loop wrap-around, where the two ends of the ring are hours
  // of content apart and warping between them would be meaningless.
  const ZERO_FLOW = { gw: 1, gh: 1, u: new Float32Array([0]), v: new Float32Array([0]) };

  // ----- state --------------------------------------------------------------
  let host = null;
  let canvas = null;
  let ctx = null;
  let buffer = null;          // reusable ImageData render target
  let frames = [];            // ascending by time: { time, ms, imageData, data, w, h, intensity }
  const flowCache = new Map();

  let layer = null;
  let lat = null;
  let lon = null;
  let running = false;
  let paused = false;
  let reducedMotion = false;
  let playhead = 0;           // float, in source-frame units, measured from frames[0]
  let lastTick = 0;
  let rafId = 0;
  let pollTimer = 0;
  let flowJob = 0;
  let generation = 0;         // bump to abandon in-flight work
  let latestSeen = null;      // newest `time` we have already acted on
  let targetFps = TARGET_FPS;
  let renderCost = 0;         // EMA of the last render's cost, ms

  // ----- canvas -------------------------------------------------------------
  function ensureCanvas() {
    if (!host) host = document.getElementById('radar-background');
    if (!host) return false;
    if (canvas && canvas.isConnected) return true;

    canvas = document.createElement('canvas');
    canvas.className = 'radar-canvas';
    canvas.width = 512;
    canvas.height = 512;
    ctx = canvas.getContext('2d');
    host.appendChild(canvas);
    return true;
  }

  function resizeTarget(w, h) {
    if (canvas.width === w && canvas.height === h && buffer) return;
    canvas.width = w;
    canvas.height = h;
    buffer = ctx.createImageData(w, h);
  }

  // ----- frame intake -------------------------------------------------------
  function frameTimeMs(iso) {
    const ms = Date.parse(iso);
    return Number.isFinite(ms) ? ms : NaN;
  }

  function addFrame(time, imageData) {
    const ms = frameTimeMs(time);
    const entry = {
      time,
      ms,
      imageData,
      data: imageData.data,
      w: imageData.width,
      h: imageData.height,
      intensity: null,
    };

    const existing = frames.findIndex(f => f.time === time);
    if (existing >= 0) {
      frames[existing] = entry;
    } else {
      let at = frames.length;
      while (at > 0 && frames[at - 1].time > time) at--;
      frames.splice(at, 0, entry);
      // Trimming the tail shifts every index down by one; keep the playhead on
      // the same content so a new frame never makes the picture jump.
      while (frames.length > MAX_FRAMES) {
        frames.shift();
        playhead = Math.max(0, playhead - 1);
      }
    }

    resizeTarget(entry.w, entry.h);
    scheduleFlowSolve();
  }

  async function fetchFrame(time) {
    const gen = generation;
    try {
      const res = await window.fetchRadarImageForOverlay(lat, lon, layer, time);
      if (!res || !res.dataUrl) return false;
      if (gen !== generation || !running) return false;

      const frame = await global.RadarImage.createFrame(res.dataUrl);
      if (gen !== generation || !running) return false;

      addFrame(time, frame.imageData);
      return true;
    } catch (e) {
      console.warn('[Radar] frame failed:', time, e);
      return false;
    }
  }

  // ----- polling -----------------------------------------------------------
  function schedulePoll(delay) {
    if (pollTimer) clearTimeout(pollTimer);
    const wait = (delay == null)
      ? RADAR_SOURCE_INTERVAL_MS + Math.random() * RADAR_POLL_JITTER_MS
      : delay;
    pollTimer = setTimeout(poll, wait);
  }

  async function poll() {
    pollTimer = 0;
    if (!running) return;
    const gen = generation;

    try {
      const timeline = await global.fetchRadarTimeline(layer);
      if (gen !== generation || !running) return;

      if (timeline && timeline.latest && timeline.latest !== latestSeen) {
        latestSeen = timeline.latest;
        await ingest(timeline, gen);
      }
    } catch (e) {
      console.warn('[Radar] timeline poll failed:', e);
    }

    if (gen === generation && running) schedulePoll();
  }

  /**
   * Pull whatever the retained window offers that we do not already hold,
   * newest first so the animation has material as early as possible. A cold
   * start deliberately takes fewer frames than the ring holds: the rest arrive
   * as the source publishes them, which keeps first paint cheap.
   */
  async function ingest(timeline, gen) {
    const times = Array.isArray(timeline.times) ? timeline.times.filter(Boolean) : [];
    if (!times.length) return;

    const held = new Set(frames.map(f => f.time));
    const missing = times.slice().reverse().filter(t => !held.has(t));
    const limit = frames.length === 0 ? BOOTSTRAP_FRAMES : missing.length;

    for (const time of missing.slice(0, limit)) {
      if (gen !== generation || !running) return;
      await fetchFrame(time);
    }
  }

  // ----- motion ------------------------------------------------------------
  function flowKey(a, b) { return `${a.time}>${b.time}`; }

  function scheduleFlowSolve() {
    if (flowJob) return;
    const run = () => { flowJob = 0; solveFlows(); };
    if (typeof global.requestIdleCallback === 'function') {
      flowJob = global.requestIdleCallback(run, { timeout: 500 });
    } else {
      flowJob = setTimeout(run, 0);
    }
  }

  function solveFlows() {
    if (!running) return;
    for (let i = 0; i + 1 < frames.length; i++) {
      const a = frames[i];
      const b = frames[i + 1];
      const key = flowKey(a, b);
      if (flowCache.has(key)) continue;

      // Only neighbours in *time* get a motion estimate. The pair straddling
      // the loop wrap (newest → oldest) is half an hour apart and cross-fades.
      if (!Number.isFinite(a.ms) || !Number.isFinite(b.ms)) continue;
      const gap = Math.abs(b.ms - a.ms);
      if (gap > RADAR_SOURCE_INTERVAL_MS * FLOW_MAX_CELLS_PER_SOURCE) continue;

      if (!a.intensity) a.intensity = global.RadarMotion.intensity(a.data, a.w, a.h, FLOW_GRID);
      if (!b.intensity) b.intensity = global.RadarMotion.intensity(b.data, b.w, b.h, FLOW_GRID);

      try {
        const flow = global.RadarMotion.computeFlow(a.intensity, b.intensity, {
          grid: FLOW_GRID,
          iterations: FLOW_ITERATIONS,
          smoothingKappa: FLOW_KAPPA,
          maxDisplacement: 0.1,
        });
        global.RadarMotion.blurFlow(flow, FLOW_BLUR);

        // A huge mean displacement means the solver latched onto noise (or the
        // two frames are not what we think they are); cross-fade instead.
        let sum = 0;
        for (let i2 = 0; i2 < flow.u.length; i2++) sum += Math.hypot(flow.u[i2], flow.v[i2]);
        if (sum / flow.u.length > FLOW_MAX_CELLS) continue;

        flowCache.set(key, flow);
        if (flowCache.size > FLOW_CACHE_MAX) {
          const oldest = flowCache.keys().next().value;
          flowCache.delete(oldest);
        }
      } catch (e) {
        console.warn('[Radar] flow solve failed:', e);
      }
    }
  }

  // ----- render ------------------------------------------------------------
  function tick(now) {
    rafId = requestAnimationFrame(tick);
    if (!running) return;

    if (paused || reducedMotion) { lastTick = now; return; }
    if (!lastTick) { lastTick = now; return; }

    const dt = now - lastTick;
    const budget = 1000 / targetFps;
    if (dt < budget - 1) return; // not time to draw yet; keep accumulating

    lastTick = now;
    const count = frames.length;
    if (count > 1) {
      playhead += dt / DWELL_MS;
      while (playhead >= count) playhead -= count;
    }
    render();
    adaptFps();
  }

  function render() {
    if (!ctx || !buffer) return;
    const count = frames.length;

    if (count === 0) {
      ctx.clearRect(0, 0, canvas.width, canvas.height);
      return;
    }

    // Reduced motion, or a single frame in the ring: nothing to interpolate.
    if (count === 1 || reducedMotion) {
      ctx.putImageData(frames[count - 1].imageData, 0, 0);
      return;
    }

    const whole = Math.floor(playhead);
    const frac = playhead - whole;
    const a = frames[whole % count];
    const b = frames[(whole + 1) % count];
    const flow = flowCache.get(flowKey(a, b)) || ZERO_FLOW;

    const started = performance.now();
    global.RadarMotion.warpPair(buffer.data, a.w, a.h, a.data, b.data, flow, frac);
    ctx.putImageData(buffer, 0, 0);
    renderCost = renderCost * 0.8 + (performance.now() - started) * 0.2;
  }

  /** Keep the animation inside its budget: drop frames before we drop smoothness. */
  function adaptFps() {
    // Decide on duty cycle, not raw frame time. A 41 ms warp is perfectly fine
    // at 15 fps (62% of each second spent drawing); a fixed "over 34 ms" trigger
    // would slam the playhead to the 5 fps floor on any 1024² machine.
    const duty = renderCost * targetFps;
    if (duty > 800 && targetFps > MIN_FPS) {
      targetFps = Math.max(MIN_FPS, targetFps / 2);
      renderCost = 0;
    } else if (renderCost > 0 && duty < 200 && targetFps < 30) {
      targetFps = Math.min(30, targetFps * 1.25);
    }
  }

  function ensureLoop() {
    if (rafId) return;
    lastTick = 0;
    rafId = requestAnimationFrame(tick);
  }

  // ----- lifecycle ---------------------------------------------------------
  function start(options) {
    const nextLayer = options && options.layer;
    const nextLat = options && options.lat;
    const nextLon = options && options.lon;
    if (!nextLayer || nextLat == null || nextLon == null) { stop(); return; }
    if (!ensureCanvas()) return;

    const changed = !running
      || layer !== nextLayer
      || Math.abs(nextLat - lat) > 1e-6
      || Math.abs(nextLon - lon) > 1e-6;

    layer = nextLayer;
    lat = nextLat;
    lon = nextLon;

    if (changed) {
      generation++;
      frames = [];
      flowCache.clear();
      playhead = 0;
      latestSeen = null;
      targetFps = TARGET_FPS;
      renderCost = 0;
    }

    running = true;
    paused = document.hidden;
    ensureLoop();
    // Poll now only when we have nothing to show or have never seen a timeline;
    // otherwise the scheduled poll owns the cadence (run() fires far more often
    // than the source refreshes, and re-polling would just burn requests).
    if (frames.length === 0 || latestSeen === null) schedulePoll(0);
  }

  function stop() {
    running = false;
    generation++;
    if (rafId) { cancelAnimationFrame(rafId); rafId = 0; }
    if (pollTimer) { clearTimeout(pollTimer); pollTimer = 0; }
    if (flowJob) {
      if (typeof global.cancelIdleCallback === 'function') global.cancelIdleCallback(flowJob);
      else clearTimeout(flowJob);
      flowJob = 0;
    }
    frames = [];
    flowCache.clear();
    playhead = 0;
    latestSeen = null;
    if (ctx) ctx.clearRect(0, 0, canvas.width, canvas.height);
  }

  /** Drop everything and start over (used when the user forces a refresh). */
  function reset() {
    generation++;
    frames = [];
    flowCache.clear();
    playhead = 0;
    latestSeen = null;
    if (ctx) ctx.clearRect(0, 0, canvas.width, canvas.height);
    if (running) schedulePoll(0);
  }

  // ----- environment -------------------------------------------------------
  if (typeof global.matchMedia === 'function') {
    const mq = global.matchMedia('(prefers-reduced-motion: reduce)');
    reducedMotion = mq.matches;
    if (mq.addEventListener) {
      mq.addEventListener('change', e => { reducedMotion = e.matches; });
    }
  }

  document.addEventListener('visibilitychange', () => {
    paused = document.hidden;
    lastTick = 0; // rebase: a hidden tab must not fast-forward the loop
  });

  const RadarPlayer = {
    start,
    stop,
    reset,
    status() {
      return {
        running,
        layer,
        frames: frames.length,
        playhead: Number(playhead.toFixed(3)),
        targetFps,
        renderCostMs: Number(renderCost.toFixed(1)),
        latest: frames.length ? frames[frames.length - 1].time : null,
      };
    },
  };

  global.RadarPlayer = RadarPlayer;
  if (typeof module !== 'undefined' && module.exports) module.exports = RadarPlayer;
})(typeof window !== 'undefined' ? window : globalThis);