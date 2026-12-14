// ===== RADAR MOTION ESTIMATION & IN-BETWEEN FRAME SYNTHESIS =====
// Pure numerics, no DOM — deliberately testable from Node as well as browser.
//
// Radar frames arrive ~2 minutes apart. Showing them back to back is a
// slideshow; cross-fading them is a dissolve that ghosts. This module
// estimates how the echo field moves and renders arbitrary intermediate
// frames, so the animation travels instead of stepping:
//
//   1. intensity()      alpha-weighted reflectivity, box-downsampled to a
//                       small solver grid. The expensive part, so it is done
//                       once per frame and cached on it.
//   2. computeFlow()    Horn–Schunck dense flow for the echo motion, which
//                       is what catches rotation, shear and deformation.
//   3. blurFlow()       one box-blur pass to drop single-cell speckle from
//                       the solver output before warping.
//   4. warpPair()       motion-compensated interpolation. Both frames are
//                       sampled at the intermediate instant and blended, so
//                       t=0 reproduces A exactly and t=1 reproduces B exactly.
//
// Units: flow vectors are stored in *solver grid cells*. warpPair() converts
// them to output pixels, so callers never have to reason about resolutions.

(function (global) {
  'use strict';

  const DEFAULTS = {
    grid: 128,            // solver resolution (square)
    iterations: 32,       // Horn–Schunck sweeps
    smoothingKappa: 0.05, // regulariser as a fraction of the mean gradient
                          // energy — keeping it relative makes the solver
                          // scale-invariant (see computeFlow)
    maxDisplacement: 0.25, // clamp |flow| to a fraction of the grid
  };

  // ----- intensity -------------------------------------------------------
  /**
   * Box-downsample RGBA into a normalised "how much echo is here" field.
   * Alpha-weighted luminance, area-normalised so that sparse echo is not
   * amplified into noise-driven flow.
   */
  function intensity(data, w, h, grid) {
    const gw = Math.max(2, Math.min(grid, w));
    const gh = Math.max(2, Math.min(grid, h));
    const out = new Float32Array(gw * gh);
    const stepX = w / gw;
    const stepY = h / gh;

    for (let gy = 0; gy < gh; gy++) {
      const y0 = Math.floor(gy * stepY);
      const y1 = Math.min(h, Math.max(y0 + 1, Math.floor((gy + 1) * stepY)));
      for (let gx = 0; gx < gw; gx++) {
        const x0 = Math.floor(gx * stepX);
        const x1 = Math.min(w, Math.max(x0 + 1, Math.floor((gx + 1) * stepX)));
        let sum = 0;
        for (let y = y0; y < y1; y++) {
          const row = y * w;
          for (let x = x0; x < x1; x++) {
            const i = (row + x) * 4;
            const a = data[i + 3];
            if (a === 0) continue;
            sum += (a / 255) * (0.299 * data[i] + 0.587 * data[i + 1] + 0.114 * data[i + 2]) / 255;
          }
        }
        out[gy * gw + gx] = sum / ((x1 - x0) * (y1 - y0));
      }
    }
    return { gw, gh, data: out };
  }

  // ----- shared gradient pass --------------------------------------------
  // Central differences on the mean of the two frames, with clamped borders.
  function gradients(intensityA, intensityB) {
    const gw = intensityA.gw;
    const gh = intensityA.gh;
    const n = gw * gh;
    const it = new Float32Array(n);
    const ix = new Float32Array(n);
    const iy = new Float32Array(n);
    const avg = new Float32Array(n);

    for (let i = 0; i < n; i++) {
      it[i] = intensityB.data[i] - intensityA.data[i];
      avg[i] = 0.5 * (intensityA.data[i] + intensityB.data[i]);
    }
    for (let y = 0; y < gh; y++) {
      const yUp = y > 0 ? y - 1 : y;
      const yDn = y < gh - 1 ? y + 1 : y;
      const rowAbove = yUp * gw;
      const row = y * gw;
      const rowBelow = yDn * gw;
      for (let x = 0; x < gw; x++) {
        const xL = x > 0 ? x - 1 : x;
        const xR = x < gw - 1 ? x + 1 : x;
        const dx = (xR - xL) || 1;
        const dy = ((rowBelow - rowAbove) / gw) || 1;
        const i = row + x;
        ix[i] = (avg[row + xR] - avg[row + xL]) / dx;
        iy[i] = (avg[rowBelow + x] - avg[rowAbove + x]) / dy;
      }
    }
    return { gw, gh, n, it, ix, iy };
  }

  // ----- dense flow -------------------------------------------------------
  /**
   * Horn–Schunck dense flow.
   */
  function computeFlow(intensityA, intensityB, options) {
    const opts = Object.assign({}, DEFAULTS, options || {});
    const { gw, gh, n, it, ix, iy } = gradients(intensityA, intensityB);

    let u = new Float32Array(n);
    let v = new Float32Array(n);

    // Horn–Schunck trades data fidelity for smoothness:
    //   u = u_avg - Ix*(Ix*u_avg + Iy*v_avg + It) / (alpha^2 + Ix^2 + Iy^2)
    // Scaling the whole image by s scales the data term by s^2, so a fixed
    // alpha would either crush the flow to zero (small gradients, e.g. a
    // blurry low-contrast field) or let noise run wild (sharp gradients).
    // Deriving alpha from the mean gradient energy makes it scale-invariant.
    let gradEnergy = 0;
    for (let i = 0; i < n; i++) gradEnergy += ix[i] * ix[i] + iy[i] * iy[i];
    gradEnergy /= n;
    if (gradEnergy <= 1e-12) {
      return { gw, gh, u, v, energy: 0 }; // featureless field: nothing to track
    }
    const alpha2 = opts.smoothingKappa * gradEnergy;
    const maxDisp = opts.maxDisplacement * Math.max(gw, gh);

    // Gauss–Seidel (in-place) converges about twice as fast per sweep as the
    // Jacobi form, which matters because the global smoothness term makes HS
    // converge slowly.
    for (let iter = 0; iter < opts.iterations; iter++) {
      for (let y = 0; y < gh; y++) {
        const yUp = y > 0 ? y - 1 : y;
        const yDn = y < gh - 1 ? y + 1 : y;
        const rowUp = yUp * gw;
        const row = y * gw;
        const rowDn = yDn * gw;

        for (let x = 0; x < gw; x++) {
          const xL = x > 0 ? x - 1 : x;
          const xR = x < gw - 1 ? x + 1 : x;
          const i = row + x;

          const uAvg = (u[rowUp + x] + u[rowDn + x] + u[row + xL] + u[row + xR]) * 0.25;
          const vAvg = (v[rowUp + x] + v[rowDn + x] + v[row + xL] + v[row + xR]) * 0.25;

          const den = alpha2 + ix[i] * ix[i] + iy[i] * iy[i];
          const ip = ix[i] * uAvg + iy[i] * vAvg + it[i];
          u[i] = uAvg - (ix[i] * ip) / den;
          v[i] = vAvg - (iy[i] * ip) / den;
        }
      }
    }

    // Clamp runaway vectors (undefined regions can drift).
    let energySum = 0;
    for (let i = 0; i < n; i++) {
      const mag = Math.sqrt(u[i] * u[i] + v[i] * v[i]);
      if (mag > maxDisp) {
        const k = maxDisp / mag;
        u[i] *= k;
        v[i] *= k;
        energySum += maxDisp;
      } else {
        energySum += mag;
      }
    }

    return { gw, gh, u, v, energy: energySum / n };
  }

  /**
   * Box-blur a flow field in grid space (in place).
   *
   * Flow solved from a 2-minute radar pair is noisy at the cell level — the
   * residual is dominated by reflectivity evolution, not advection. One pass of
   * a small box removes the single-cell speckle that would otherwise read as
   * shimmering during the warp, while leaving the genuinely smooth wind field
   * untouched (a box blur is a no-op on a constant field).
   */
  function blurFlow(flow, radius) {
    const r = Math.max(0, Math.min(3, radius | 0));
    if (r === 0) return flow;

    const { gw, gh } = flow;
    const n = gw * gh;
    const su = new Float32Array(n);
    const sv = new Float32Array(n);

    for (let y = 0; y < gh; y++) {
      for (let x = 0; x < gw; x++) {
        let accU = 0, accV = 0, c = 0;
        for (let dy = -r; dy <= r; dy++) {
          const yy = y + dy;
          if (yy < 0 || yy >= gh) continue;
          for (let dx = -r; dx <= r; dx++) {
            const xx = x + dx;
            if (xx < 0 || xx >= gw) continue;
            const i = yy * gw + xx;
            accU += flow.u[i];
            accV += flow.v[i];
            c++;
          }
        }
        const j = y * gw + x;
        su[j] = accU / c;
        sv[j] = accV / c;
      }
    }

    flow.u.set(su);
    flow.v.set(sv);
    return flow;
  }

  // ----- warping ----------------------------------------------------------
  function sampleBilinear(src, w, h, x, y, out) {
    let fx = x - 0.5;
    let fy = y - 0.5;
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx > w - 1) fx = w - 1;
    if (fy > h - 1) fy = h - 1;

    const x0 = Math.floor(fx);
    const y0 = Math.floor(fy);
    const x1 = x0 + 1 < w ? x0 + 1 : x0;
    const y1 = y0 + 1 < h ? y0 + 1 : y0;
    const tx = fx - x0;
    const ty = fy - y0;

    const i00 = (y0 * w + x0) * 4;
    const i10 = (y0 * w + x1) * 4;
    const i01 = (y1 * w + x0) * 4;
    const i11 = (y1 * w + x1) * 4;

    const w00 = (1 - tx) * (1 - ty);
    const w10 = tx * (1 - ty);
    const w01 = (1 - tx) * ty;
    const w11 = tx * ty;

    out[0] = src[i00] * w00 + src[i10] * w10 + src[i01] * w01 + src[i11] * w11;
    out[1] = src[i00 + 1] * w00 + src[i10 + 1] * w10 + src[i01 + 1] * w01 + src[i11 + 1] * w11;
    out[2] = src[i00 + 2] * w00 + src[i10 + 2] * w10 + src[i01 + 2] * w01 + src[i11 + 2] * w11;
    out[3] = src[i00 + 3] * w00 + src[i10 + 3] * w10 + src[i01 + 3] * w01 + src[i11 + 3] * w11;
  }

  const _sA = [0, 0, 0, 0];
  const _sB = [0, 0, 0, 0];

  /**
   * Render the frame at `t` ∈ [0,1] between a and b.
   *
   * Both sources are sampled at the intermediate instant, which is what keeps
   * the blend from ghosting:
   *   A sampled at p - t·flow        (advanced toward its future position)
   *   B sampled at p + (1-t)·flow    (pulled back from its past position)
   * Because B(q) ≈ A(q - flow(q)), both samples describe the same echo from
   * the same instant; t=0 returns A and t=1 returns B exactly.
   *
   * Compositing happens in premultiplied space and is un-premultiplied on the
   * way out, because canvas ImageData expects straight (non-premultiplied)
   * alpha.
   */
  function warpPair(out, outW, outH, a, b, flow, t) {
    const gw = flow.gw;
    const gh = flow.gh;
    const U = flow.u;
    const V = flow.v;
    const sx = outW / gw;
    const sy = outH / gh;
    const gw1 = gw - 1;
    const gh1 = gh - 1;
    const wa = 1 - t;
    const wb = t;
    const back = 1 - t; // how far B is pulled back toward A
    const maxW = outW - 1;
    const maxH = outH - 1;
    const denX = maxW > 0 ? maxW : 1;
    const denY = maxH > 0 ? maxH : 1;
    const INV255 = 1 / 255;

    // The flow-grid lookup weights are identical on every row, so build the
    // column indices once instead of re-deriving them with Math.floor inside
    // the pixel loop (that was the single biggest cost at 1024²).
    const cx0 = new Int32Array(outW);
    const cx1 = new Int32Array(outW);
    const cwt = new Float32Array(outW);
    for (let x = 0; x < outW; x++) {
      const fx = (x / denX) * gw1;
      let x0 = fx | 0;
      if (x0 > gw1) x0 = gw1;
      cwt[x] = fx - x0;
      cx0[x] = x0;
      cx1[x] = x0 + 1 < gw ? x0 + 1 : x0;
    }

    for (let y = 0; y < outH; y++) {
      const fy = (y / denY) * gh1;
      let y0 = fy | 0;
      if (y0 > gh1) y0 = gh1;
      const ty = fy - y0;
      const y1 = y0 + 1 < gh ? y0 + 1 : y0;
      const ity = 1 - ty;
      const r0 = y0 * gw;
      const r1 = y1 * gw;
      const rowBase = y * outW * 4;
      const cy = y + 0.5;

      for (let x = 0; x < outW; x++) {
        const j0 = cx0[x];
        const j1 = cx1[x];
        const tx = cwt[x];
        const itx = 1 - tx;
        const u = (U[r0 + j0] * itx + U[r0 + j1] * tx) * ity
                + (U[r1 + j0] * itx + U[r1 + j1] * tx) * ty;
        const v = (V[r0 + j0] * itx + V[r0 + j1] * tx) * ity
                + (V[r1 + j0] * itx + V[r1 + j1] * tx) * ty;
        const dx = u * sx;
        const dy = v * sy;

        // Both bilinear samples are inlined: a helper call per sample per pixel
        // costs more than the ~30 arithmetic ops it saves at 1024².
        let fx = x - t * dx;
        let fy = y - t * dy;
        if (fx < 0) fx = 0; else if (fx > maxW) fx = maxW;
        if (fy < 0) fy = 0; else if (fy > maxH) fy = maxH;
        let x0 = fx | 0;
        let y0 = fy | 0;
        let x1 = x0 + 1 < outW ? x0 + 1 : x0;
        let y1 = y0 + 1 < outH ? y0 + 1 : y0;
        const wx = fx - x0;
        const wy = fy - y0;
        const p00 = (y0 * outW + x0) * 4;
        const p10 = (y0 * outW + x1) * 4;
        const p01 = (y1 * outW + x0) * 4;
        const p11 = (y1 * outW + x1) * 4;
        const w00 = (1 - wx) * (1 - wy);
        const w10 = wx * (1 - wy);
        const w01 = (1 - wx) * wy;
        const w11 = wx * wy;
        const ar = a[p00] * w00 + a[p10] * w10 + a[p01] * w01 + a[p11] * w11;
        const ag = a[p00 + 1] * w00 + a[p10 + 1] * w10 + a[p01 + 1] * w01 + a[p11 + 1] * w11;
        const ab = a[p00 + 2] * w00 + a[p10 + 2] * w10 + a[p01 + 2] * w01 + a[p11 + 2] * w11;
        const aa = a[p00 + 3] * w00 + a[p10 + 3] * w10 + a[p01 + 3] * w01 + a[p11 + 3] * w11;

        fx = x + back * dx;
        fy = y + back * dy;
        if (fx < 0) fx = 0; else if (fx > maxW) fx = maxW;
        if (fy < 0) fy = 0; else if (fy > maxH) fy = maxH;
        x0 = fx | 0;
        y0 = fy | 0;
        x1 = x0 + 1 < outW ? x0 + 1 : x0;
        y1 = y0 + 1 < outH ? y0 + 1 : y0;
        const qx = fx - x0;
        const qy = fy - y0;
        const q00 = (y0 * outW + x0) * 4;
        const q10 = (y0 * outW + x1) * 4;
        const q01 = (y1 * outW + x0) * 4;
        const q11 = (y1 * outW + x1) * 4;
        const v00 = (1 - qx) * (1 - qy);
        const v10 = qx * (1 - qy);
        const v01 = (1 - qx) * qy;
        const v11 = qx * qy;
        const br = b[q00] * v00 + b[q10] * v10 + b[q01] * v01 + b[q11] * v11;
        const bg = b[q00 + 1] * v00 + b[q10 + 1] * v10 + b[q01 + 1] * v01 + b[q11 + 1] * v11;
        const bb = b[q00 + 2] * v00 + b[q10 + 2] * v10 + b[q01 + 2] * v01 + b[q11 + 2] * v11;
        const ba = b[q00 + 3] * v00 + b[q10 + 3] * v10 + b[q01 + 3] * v01 + b[q11 + 3] * v11;

        const A = aa * INV255;
        const B = ba * INV255;
        const alpha = A * wa + B * wb;

        const i = rowBase + x * 4;
        if (alpha <= 0.004) {
          out[i] = 0; out[i + 1] = 0; out[i + 2] = 0; out[i + 3] = 0;
          continue;
        }
        const inv = 1 / alpha;
        out[i] = (ar * A * wa + br * B * wb) * inv;
        out[i + 1] = (ag * A * wa + bg * B * wb) * inv;
        out[i + 2] = (ab * A * wa + bb * B * wb) * inv;
        out[i + 3] = alpha * 255;
      }
    }
  }

  const RadarMotion = {
    DEFAULTS,
    intensity,
    gradients,
    computeFlow,
    blurFlow,
    warpPair,
  };

  if (typeof module !== 'undefined' && module.exports) module.exports = RadarMotion;
  global.RadarMotion = RadarMotion;
})(typeof window !== 'undefined' ? window : globalThis);