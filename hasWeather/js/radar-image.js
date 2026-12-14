// ===== RADAR IMAGE PROCESSING =====
//
// WMS tiles come back as palettised PNGs with hard, blocky edges: each
// reflectivity bin is a flat colour region, and the "pixels" are visible
// wherever two bins meet. Stretching those to a fullscreen background makes
// the stair-stepping obvious.
//
// A plain blur would fix the speckle and destroy the picture: reflectivity is
// piecewise-constant, so the information *is* the edges, and averaging across
// them turns a rain core's boundary into mush. This module therefore never
// blends across boundaries. It does two things instead:
//
//   1. denoisePixels — an outlier-replacement majority filter. A pixel whose
//      colour is a minority in its neighbourhood is snapped to the majority
//      colour. Speckle and single-pixel dither disappear; true step edges are
//      not averaged, they are reinforced (the majority side wins outright).
//   2. antiAliasEdges — gradient-gated smoothing. Only pixels that sit on a
//      boundary are blended toward a 3×3 Gaussian, which replaces each 1-px
//      stair-step with a one-pixel graded transition. That is what "anti
//      aliased" means here: crisp, defined edges that do not catch the eye as
//      jaggies when magnified, with interiors left completely untouched.
//
// (sharpenEdges, an edge-gated unsharp mask, is implemented but off by default:
// on this dithered source it amplifies the dither into visible banding.)
//
// Order matters, and it is the reason this module runs before motion
// estimation: the dither that the majority filter removes is exactly the noise
// that would otherwise corrupt the optical-flow solver. Clean first, then
// measure motion on the cleaned field.
//
// Everything numerical here is DOM-free and exported via module.exports for
// Node-side testing; only createFrame() touches the page.

(function (global) {
  'use strict';

  // Tuning for the edge-preserving pipeline, swept against real CONUS tiles.
  // `denoise` must stay a plurality test (minVotes > half the window) or it
  // starts eating thin features; `antiAlias.threshold/span` set the gradient
  // band in which the smoothing is allowed to act — too low and interior dither
  // gets smoothed, too high and stair-steps survive.
  const DEFAULTS = {
    denoise: {
      radius: 1,   // 3×3 window; 5×5 starts rounding off cell corners
      minVotes: 5, // majority of 9 — the centre is only overridden on a clear win
    },
    antiAlias: {
      threshold: 10, // gradient below this is interior, not a boundary
      span: 46,      // gradient range over which the AA weight ramps 0 → 1
      strength: 0.8, // never fully replace: keep some of the original step
    },
    // Off by default. On this dithered palettised source an unsharp mask
    // amplifies the dither into visible banding; edge definition now comes
    // from rendering at RADAR_RENDER_SIZE plus the gradient-gated AA above,
    // which anti-aliases boundaries without smearing interiors.
    sharpen: null,
  };

  // Fully-opaque fallback: key out the WMS background so the layer stays
  // transparent. Only used when a response arrives without real alpha
  // (TRANSPARENT=TRUE is requested, but a proxy or CDN can strip it).
  const WHITE_KEY = { lo: 232, hi: 250, chroma: 16 };

  function clamp(v, lo, hi) {
    return v < lo ? lo : v > hi ? hi : v;
  }

  // ----- background keying -----------------------------------------------
  /**
   * Soft-key near-white pixels to transparent and un-blend their colour, so
   * the tile can sit over any map. Pixels that are white *and* desaturated
   * are background; anything with real chroma is kept, which is what stops
   * pale-but-genuine echo from being punched out (the old implementation
   * hard-keyed on exact white and ate light rain).
   */
  function keyWhiteBackground(data) {
    let hasAlpha = false;
    for (let i = 3; i < data.length; i += 4) {
      if (data[i] < 255) { hasAlpha = true; break; }
    }
    if (hasAlpha) return false;

    const { lo, hi, chroma } = WHITE_KEY;
    const span = hi - lo;
    for (let i = 0; i < data.length; i += 4) {
      const r = data[i], g = data[i + 1], b = data[i + 2];
      const mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
      const mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
      if (mx - mn > chroma) continue;           // colourful ⇒ keep opaque
      if (mn >= hi) {                            // pure background
        data[i] = data[i + 1] = data[i + 2] = 0;
        data[i + 3] = 0;
        continue;
      }
      if (mn <= lo) continue;                    // solid echo ⇒ keep
      // Partially keyed: estimate coverage from whiteness and un-premultiply.
      const a = (hi - mn) / span;
      const inv = 1 / a;
      data[i] = clamp((r - (1 - a) * 255) * inv, 0, 255);
      data[i + 1] = clamp((g - (1 - a) * 255) * inv, 0, 255);
      data[i + 2] = clamp((b - (1 - a) * 255) * inv, 0, 255);
      data[i + 3] = a * 255;
    }
    return true;
  }

  // ----- speckle removal --------------------------------------------------
  function packPixel(data, i) {
    return (((data[i] << 24) | (data[i + 1] << 16) | (data[i + 2] << 8) | data[i + 3]) >>> 0);
  }

  /**
   * Outlier-replacement majority filter, in place.
   *
   * Every distinct colour in the tile is mapped to a dense index once, then each
   * pixel is overruled only when the plurality colour in its neighbourhood wins
   * by a clear margin. Isolated speckle and single-pixel dither disappear; a
   * genuine step edge is untouched, because on one side of it the majority *is*
   * that side's colour. Nothing is averaged, so nothing bleeds across a
   * boundary — which is exactly what a bilateral/box filter does and why it
   * reads as blur.
   */
  function denoisePixels(data, w, h, options) {
    const opts = Object.assign({}, DEFAULTS.denoise, options || {});
    const radius = Math.max(1, Math.min(2, opts.radius | 0));
    const minVotes = Math.max(2, opts.minVotes | 0);

    // Pass 1: colour → dense id. Radar tiles are palettised, so this is a small
    // table (a few hundred entries) and the tally below stays O(1) per tap.
    const index = new Map();
    const colors = [];
    const ids = new Int32Array((w * h));
    for (let p = 0, i = 0; i < data.length; i += 4, p++) {
      const key = packPixel(data, i);
      let id = index.get(key);
      if (id === undefined) { id = colors.length; index.set(key, id); colors.push(key); }
      ids[p] = id;
    }
    if (colors.length < 2) return data; // uniform tile: nothing to clean

    const counts = new Int32Array(colors.length);
    const touched = new Int32Array((2 * radius + 1) * (2 * radius + 1));

    for (let y = 0; y < h; y++) {
      for (let x = 0; x < w; x++) {
        const p = y * w + x;
        const centre = ids[p];
        let n = 0;
        for (let dy = -radius; dy <= radius; dy++) {
          const yy = y + dy < 0 ? 0 : (y + dy >= h ? h - 1 : y + dy);
          const row = yy * w;
          for (let dx = -radius; dx <= radius; dx++) {
            const xx = x + dx < 0 ? 0 : (x + dx >= w ? w - 1 : x + dx);
            const id = ids[row + xx];
            if (counts[id]++ === 0) touched[n++] = id;
          }
        }
        let winner = centre;
        let best = counts[centre];
        for (let t = 0; t < n; t++) {
          const id = touched[t];
          if (counts[id] > best) { best = counts[id]; winner = id; }
        }
        if (winner !== centre && best >= minVotes) {
          const key = colors[winner];
          const i = p * 4;
          data[i] = (key >>> 24) & 255;
          data[i + 1] = (key >>> 16) & 255;
          data[i + 2] = (key >>> 8) & 255;
          data[i + 3] = key & 255;
        }
        for (let t = 0; t < n; t++) counts[touched[t]] = 0;
      }
    }
    return data;
  }

  // ----- anti-aliasing ----------------------------------------------------
  /**
   * Boundary-localised anti-aliasing.
   *
   * A palettised tile meets itself in hard 1-px stair-steps; magnified, those
   * read as jaggies. Smoothing the whole tile would fix the jaggies and ruin
   * the picture, so the smoothing is *gated by local gradient*: only pixels
   * that sit on a boundary are blended toward a 3×3 Gaussian, and only partly
   * (strength < 1), which replaces each stair-step with a one-pixel graded
   * transition. Flat interiors have gradient ≈ 0 and are never touched, so
   * nothing bleeds and no region loses its colour.
   */
  function antiAliasEdges(data, w, h, options) {
    const opts = Object.assign({}, DEFAULTS.antiAlias, options || {});
    const t0 = opts.threshold;
    const span = Math.max(1, opts.span);
    const strength = Math.max(0, Math.min(1, opts.strength));
    if (strength === 0) return data;

    // Gradient and blend in one sweep. The 3×3 blur is evaluated *only* for
    // pixels that actually sit on a boundary; interiors copy straight through.
    // Evaluating it everywhere cost ~36 extra loads per pixel over the whole
    // tile, which dominated the frame-ingest cost at 1024².
    const out = new Uint8ClampedArray(data.length);
    for (let y = 0; y < h; y++) {
      const up = (y > 0 ? y - 1 : 0) * w;
      const dn = (y < h - 1 ? y + 1 : h - 1) * w;
      const yc = y * w;
      for (let x = 0; x < w; x++) {
        const lf = yc + (x > 0 ? x - 1 : 0);
        const rt = yc + (x < w - 1 ? x + 1 : w - 1);
        const i = (yc + x) * 4;
        let m = 0;
        for (let c = 0; c < 4; c++) {
          const v = data[i + c];
          let d = v - data[lf * 4 + c]; if (d < 0) d = -d; if (d > m) m = d;
          d = v - data[rt * 4 + c]; if (d < 0) d = -d; if (d > m) m = d;
          d = v - data[(up + x) * 4 + c]; if (d < 0) d = -d; if (d > m) m = d;
          d = v - data[(dn + x) * 4 + c]; if (d < 0) d = -d; if (d > m) m = d;
        }
        let t = (m - t0) / span;
        if (t <= 0) {
          out[i] = data[i]; out[i + 1] = data[i + 1]; out[i + 2] = data[i + 2]; out[i + 3] = data[i + 3];
          continue;
        }
        if (t > 1) t = 1;
        t *= strength;
        const xp = x > 0 ? x - 1 : 0;
        const xm = x < w - 1 ? x + 1 : w - 1;
        for (let c = 0; c < 4; c++) {
          const s =
            data[(up + xp) * 4 + c] + data[(up + x) * 4 + c] * 2 + data[(up + xm) * 4 + c] +
            data[(yc + xp) * 4 + c] * 2 + data[i + c] * 4 + data[(yc + xm) * 4 + c] * 2 +
            data[(dn + xp) * 4 + c] + data[(dn + x) * 4 + c] * 2 + data[(dn + xm) * 4 + c];
          out[i + c] = data[i + c] + (s / 16 - data[i + c]) * t;
        }
      }
    }
    return out;
  }

  // ----- edge definition --------------------------------------------------
  /**
   * Edge-gated unsharp mask.
   *
   * A box blur gives "the surroundings"; the difference against the pixel is
   * the local detail. That detail is added back scaled by a soft gate
   * |d|/(|d|+gate), so flat areas (d≈0) are left completely alone — no noise
   * amplification — while real boundaries get their contrast pushed up and read
   * as defined steps instead of soft ramps.
   */
  function sharpenEdges(data, w, h, options) {
    const opts = Object.assign({}, DEFAULTS.sharpen, options || {});
    const radius = Math.max(1, Math.min(3, opts.radius | 0));
    const amount = opts.amount;
    const gate = Math.max(1, opts.gate);
    const inv = 1 / (2 * radius + 1);

    const surround = new Float32Array(data.length);
    const scratch = new Float32Array(data.length);

    // Separable box blur, one channel at a time, with a sliding-window sum.
    for (let c = 0; c < 4; c++) {
      for (let y = 0; y < h; y++) {
        const row = y * w;
        let acc = 0;
        for (let k = -radius; k <= radius; k++) {
          acc += data[row + (k < 0 ? 0 : (k >= w ? w - 1 : k))*4 + c];
        }
        for (let x = 0; x < w; x++) {
          scratch[(row + x) * 4 + c] = acc * inv;
          const back = x - radius < 0 ? 0 : x - radius;
          const fore = x + radius + 1 >= w ? w - 1 : x + radius + 1;
          acc += data[row + fore * 4 + c] - data[row + back * 4 + c];
        }
      }
      for (let x = 0; x < w; x++) {
        let acc = 0;
        for (let k = -radius; k <= radius; k++) {
          acc += scratch[(k < 0 ? 0 : (k >= h ? h - 1 : k)) * w * 4 + x * 4 + c];
        }
        for (let y = 0; y < h; y++) {
          surround[(y * w + x) * 4 + c] = acc * inv;
          const back = y - radius < 0 ? 0 : y - radius;
          const fore = y + radius + 1 >= h ? h - 1 : y + radius + 1;
          acc += scratch[(fore * w + x) * 4 + c] - scratch[(back * w + x) * 4 + c];
        }
      }
    }

    const out = new Uint8ClampedArray(data.length);
    const cap = opts.cap;
    for (let i = 0; i < data.length; i += 4) {
      // Detail is measured on luminance and applied evenly to R,G,B, so a
      // boundary gets crisper without shifting hue — per-channel unsharp turns
      // blue echo edges purple. Alpha is gated separately: the coverage edge is
      // what the map behind shows through, and it must not chase the colour edge.
      const lr = 0.299 * data[i] + 0.587 * data[i + 1] + 0.114 * data[i + 2];
      const ls = 0.299 * surround[i] + 0.587 * surround[i + 1] + 0.114 * surround[i + 2];
      const d = lr - ls;
      const ad = d < 0 ? -d : d;
      let boost = amount * d * (ad / (ad + gate));
      if (boost > cap) boost = cap; else if (boost < -cap) boost = -cap;
      out[i] = data[i] + boost;
      out[i + 1] = data[i + 1] + boost;
      out[i + 2] = data[i + 2] + boost;

      const da = data[i + 3] - surround[i + 3];
      const aa = da < 0 ? -da : da;
      let ab = 0.85 * da * (aa / (aa + gate));
      if (ab > cap) ab = cap; else if (ab < -cap) ab = -cap;
      out[i + 3] = data[i + 3] + ab;
    }
    return out;
  }

  /** Key → denoise → sharpen, in one call. Returns a new buffer. */
  function processPixels(data, w, h, options) {
    const opts = Object.assign({}, DEFAULTS, options || {});
    const out = new Uint8ClampedArray(data);
    keyWhiteBackground(out);
    if (opts.denoise !== false && opts.denoise !== null) {
      denoisePixels(out, w, h, typeof opts.denoise === 'object' ? opts.denoise : {});
    }
    if (opts.antiAlias !== false && opts.antiAlias !== null) {
      out.set(antiAliasEdges(out, w, h, typeof opts.antiAlias === 'object' ? opts.antiAlias : {}));
    }
    if (opts.sharpen !== false && opts.sharpen !== null) {
      out.set(sharpenEdges(out, w, h, typeof opts.sharpen === 'object' ? opts.sharpen : {}));
    }
    return out;
  }

  // ----- DOM side ---------------------------------------------------------
  function loadImage(source) {
    return new Promise((resolve, reject) => {
      if (typeof source === 'string') {
        const img = new Image();
        img.decoding = 'async';
        img.onload = () => resolve(img);
        img.onerror = () => reject(new Error('radar image failed to decode'));
        img.src = source;
        return;
      }
      if (source && typeof source.width === 'number' && source.naturalWidth !== undefined) {
        resolve(source);
        return;
      }
      reject(new Error('unsupported radar image source'));
    });
  }

  /**
   * Decode → key → denoise → sharpen, returning the processed ImageData. The
   * caller owns painting it (the player puts it straight onto its canvas and
   * keeps the pixels for warping, so a second canvas here would cost memory).
   */
  async function createFrame(source, options) {
    const img = await loadImage(source);
    const w = img.naturalWidth || img.width;
    const h = img.naturalHeight || img.height;
    if (!w || !h) throw new Error('radar image has no dimensions');

    const scratch = document.createElement('canvas');
    scratch.width = w;
    scratch.height = h;
    const sctx = scratch.getContext('2d', { willReadFrequently: true });
    sctx.drawImage(img, 0, 0);

    const imageData = sctx.getImageData(0, 0, w, h);
    imageData.data.set(processPixels(imageData.data, w, h, options));
    return { imageData, width: w, height: h };
  }

  const RadarImage = {
    DEFAULTS,
    WHITE_KEY,
    keyWhiteBackground,
    denoisePixels,
    antiAliasEdges,
    sharpenEdges,
    processPixels,
    createFrame,
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = RadarImage;
  global.RadarImage = RadarImage;
})(typeof window !== 'undefined' ? window : globalThis);