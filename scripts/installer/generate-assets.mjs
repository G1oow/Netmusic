#!/usr/bin/env node
// Deterministic brand-asset generator for the Netmusic NSIS installer.
// Pure Node built-ins, zero external dependencies. Re-running produces byte-identical files:
//   assets/rail-vinyl.bmp     144x144 24-bit BI_RGB bottom-up vinyl disc (2x of the 72x72 Preview A SVG, shown at 72x72 DIP)
//   assets/rail-vinyl-fN.bmp  the same disc turned by N*22.5 degrees (16 frames, f0 === rail-vinyl.bmp);
//                             the installer swaps them with STM_SETIMAGE, no runtime GDI drawing
//   assets/netmusic.ico       multi-size (16..256) 32-bit BGRA DIB icon (installer/uninstaller)
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const ASSETS = path.join(HERE, 'assets');

// Palette tokens shared with the plugin (Pal::*) and ADR 0014 section 4.3.
const HEX = {
  bg: '#0C0C0D',
  rail: '#121214',
  card: '#141416',
  active: '#1B1B1F',
  groove: '#09090A',
  line: '#2A2A2E',
  strong: '#4A4A52',
  text: '#F3F3EF',
  sub: '#A4A4A0',
  accent: '#E63B2E',
  grooveLine: '#242428',
  arc: '#3A3A40',
  arcDim: '#2E2E34',
};

function rgb(hex) {
  const n = parseInt(hex.slice(1), 16);
  return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255];
}
const C = Object.fromEntries(Object.entries(HEX).map(([k, v]) => [k, rgb(v)]));

// ---------- tiny analytic rasterizer (premultiplied float RGBA, sRGB space) ----------
function clamp01(x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
function sdCircle(x, y, cx, cy, r) { return Math.hypot(x - cx, y - cy) - r; }
function sdRoundRect(x, y, cx, cy, hw, hh, r) {
  const qx = Math.abs(x - cx) - hw + r;
  const qy = Math.abs(y - cy) - hh + r;
  const ox = Math.max(qx, 0), oy = Math.max(qy, 0);
  return Math.min(Math.max(qx, qy), 0) + Math.hypot(ox, oy) - r;
}

class Canvas {
  constructor(w, h, scale) {
    this.w = w; this.h = h; this.s = scale;
    this.W = w * scale; this.H = h * scale;
    this.px = new Float64Array(this.W * this.H * 4); // premultiplied RGBA 0..1
  }
  // fill/stroke coverage from a signed distance (distance units = pixels of the supersampled grid)
  static cov(sd) { return clamp01(0.5 - sd); }
  blend(idx, col, cov) {
    if (cov <= 0) return;
    const p = this.px;
    const r = col[0] * cov, g = col[1] * cov, b = col[2] * cov, a = cov;
    p[idx] = r + p[idx] * (1 - a);
    p[idx + 1] = g + p[idx + 1] * (1 - a);
    p[idx + 2] = b + p[idx + 2] * (1 - a);
    p[idx + 3] = a + p[idx + 3] * (1 - a);
  }
  // iterate supersampled pixels; cb(x, y) receives coordinates in *device* pixels (supersampled)
  paint(cb) {
    const { W, H } = this;
    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        const idx = (y * W + x) * 4;
        cb(x + 0.5, y + 0.5, idx, this);
      }
    }
  }
  // downsample to RGBA8 (straight alpha) top-down rows
  resolve() {
    const { w, h, s, W, px } = this;
    const out = Buffer.alloc(w * h * 4);
    for (let y = 0; y < h; y++) {
      for (let x = 0; x < w; x++) {
        let r = 0, g = 0, b = 0, a = 0;
        for (let sy = 0; sy < s; sy++) {
          for (let sx = 0; sx < s; sx++) {
            const idx = ((y * s + sy) * W + (x * s + sx)) * 4;
            r += px[idx]; g += px[idx + 1]; b += px[idx + 2]; a += px[idx + 3];
          }
        }
        const n = s * s;
        r /= n; g /= n; b /= n; a /= n;
        const o = (y * w + x) * 4;
        if (a > 1e-6) {
          out[o] = Math.round(clamp01(r / a) * 255);
          out[o + 1] = Math.round(clamp01(g / a) * 255);
          out[o + 2] = Math.round(clamp01(b / a) * 255);
          out[o + 3] = Math.round(clamp01(a) * 255);
        } else {
          out[o] = 0; out[o + 1] = 0; out[o + 2] = 0; out[o + 3] = 0;
        }
      }
    }
    return out;
  }
}

// ---------- vinyl disc layers (shared geometry, device-pixel space) ----------
// cx, cy: centre; R: outer radius of the record; returns layer painters in back-to-front order.
function paintVinyl(canvas, cx, cy, R, opts = {}) {
  const grooveAlpha = opts.grooves !== false;
  canvas.paint((x, y, idx, cv) => {
    // outer disc body
    cv.blend(idx, C.card, Canvas.cov(sdCircle(x, y, cx, cy, R)));
  });
  canvas.paint((x, y, idx, cv) => {
    // outer rim ring
    const d = Math.abs(sdCircle(x, y, cx, cy, R)) - Math.max(0.8, R * 0.014);
    cv.blend(idx, C.strong, Canvas.cov(d));
  });
  if (grooveAlpha) {
    const rings = [
      [0.905, 0.016, C.grooveLine],
      [0.845, 0.014, C.grooveLine],
      [0.785, 0.013, C.grooveLine],
      [0.725, 0.012, C.grooveLine],
      [0.665, 0.012, C.grooveLine],
      [0.605, 0.011, C.grooveLine],
      [0.545, 0.011, C.grooveLine],
      [0.487, 0.010, C.grooveLine],
    ];
    canvas.paint((x, y, idx, cv) => {
      let best = 0, col = null;
      for (const [rr, ww, cc] of rings) {
        const r = rr * R;
        const d = Math.abs(sdCircle(x, y, cx, cy, r)) - Math.max(0.55, ww * R);
        const c = Canvas.cov(d);
        if (c > best) { best = c; col = cc; }
      }
      if (col) cv.blend(idx, col, best);
    });
    // soft highlight arcs (upper-left, like the preview SVG)
    const arcs = [
      [0.87, 0.034, 198, 252, C.arc],
      [0.75, 0.024, 205, 240, C.arcDim],
      [0.63, 0.020, 210, 236, C.arcDim],
    ];
    canvas.paint((x, y, idx, cv) => {
      const dx = x - cx, dy = y - cy;
      let ang = Math.atan2(dy, dx) * 180 / Math.PI;
      if (ang < 0) ang += 360;
      let best = 0, col = null;
      for (const [rr, ww, a0, a1, cc] of arcs) {
        if (ang < a0 || ang > a1) continue;
        const r = rr * R;
        const d = Math.abs(sdCircle(x, y, cx, cy, r)) - Math.max(0.6, ww * R);
        // fade the arc ends slightly so it reads as a reflection, not a hard wedge
        const edge = Math.min(ang - a0, a1 - ang);
        const fade = clamp01(edge / 8);
        const c = Canvas.cov(d) * fade;
        if (c > best) { best = c; col = cc; }
      }
      if (col) cv.blend(idx, col, best);
    });
  }
  // warm paper label
  const labelR = opts.dot ? R * 0.37 : R * 0.40;
  canvas.paint((x, y, idx, cv) => {
    cv.blend(idx, C.text, Canvas.cov(sdCircle(x, y, cx, cy, labelR)));
  });
  if (opts.dot) {
    // tiny sizes: a solid vermilion centre dot survives downsampling far better than a ring
    canvas.paint((x, y, idx, cv) => {
      cv.blend(idx, C.accent, Canvas.cov(sdCircle(x, y, cx, cy, R * 0.21)));
    });
    canvas.paint((x, y, idx, cv) => {
      cv.blend(idx, C.bg, Canvas.cov(sdCircle(x, y, cx, cy, R * 0.075)));
    });
  } else {
    // signal vermilion ring
    canvas.paint((x, y, idx, cv) => {
      const d = Math.abs(sdCircle(x, y, cx, cy, R * 0.305)) - Math.max(1.0, R * 0.048);
      cv.blend(idx, C.accent, Canvas.cov(d));
    });
    // spindle hole
    canvas.paint((x, y, idx, cv) => {
      cv.blend(idx, C.bg, Canvas.cov(sdCircle(x, y, cx, cy, R * 0.085)));
    });
  }
}

// ---------- rail-vinyl.bmp : 144x144 24-bit BI_RGB bottom-up (exact Preview A 72x72 SVG geometry) ----------
function sdArcButt(x, y, cx, cy, r, a0, a1, ex0, ey0, ex1, ey1) {
  let ang = Math.atan2(y - cy, x - cx);
  if (ang < a0) ang += Math.PI * 2;
  if (ang >= a0 && ang <= a1) return Math.abs(Math.hypot(x - cx, y - cy) - r);
  return Math.min(Math.hypot(x - ex0, y - ey0), Math.hypot(x - ex1, y - ey1));
}

function buildRailBmp(angleRad = 0) {
  const W = 144, H = 144, S = 4;
  const k = (W / 72) * S; // device px per SVG unit (8 at 144px, S=4)
  const cv = new Canvas(W, H, S);
  cv.paint((x, y, idx, c) => c.blend(idx, C.rail, 1)); // opaque rail background #121214
  // Rotation about the disc centre (36,36 SVG units): every supersampled sample is
  // mapped back into unrotated disc space before the signed-distance shapes are
  // evaluated, so each frame stays analytically antialiased and angle 0 reproduces
  // the unrotated artwork bit for bit.
  const cx = 36 * k, cy = 36 * k;
  const cos = Math.cos(angleRad), sin = Math.sin(angleRad);
  const U = (x, y) => {
    const dx = x - cx, dy = y - cy;
    return [36 + (dx * cos + dy * sin) / k, 36 + (-dx * sin + dy * cos) / k];
  };
  // <circle cx="36" cy="36" r="33" fill="#141416" stroke="#4A4A52" stroke-width="1"/>
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    c.blend(idx, C.card, Canvas.cov(sdCircle(u, v, 36, 36, 33) * k));
  });
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    const d = Math.abs(sdCircle(u, v, 36, 36, 33)) * k - 0.5 * k;
    c.blend(idx, C.strong, Canvas.cov(d));
  });
  // grooves r=28 / 24 / 20 stroke #242428 stroke-width 1
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    let best = 0;
    for (const r of [28, 24, 20]) {
      const d = Math.abs(sdCircle(u, v, 36, 36, r)) * k - 0.5 * k;
      const cov = Canvas.cov(d);
      if (cov > best) best = cov;
    }
    c.blend(idx, C.grooveLine, best);
  });
  // <path d="M 15 26 A 24 24 0 0 1 26 15" fill="none" stroke="#3A3A40" stroke-width="2"/>
  // exact SVG endpoint->center conversion (r=24, large-arc=0, sweep=1)
  const acx = 36.554834, acy = 36.554834, a0 = -2.686636, a1 = -2.025956;
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    const d = sdArcButt(u, v, acx, acy, 24, a0, a1, 15, 26, 26, 15) * k - 1.0 * k;
    c.blend(idx, C.arc, Canvas.cov(d));
  });
  // <circle cx="36" cy="36" r="13" fill="#F3F3EF"/>
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    c.blend(idx, C.text, Canvas.cov(sdCircle(u, v, 36, 36, 13) * k));
  });
  // <circle cx="36" cy="36" r="10.5" fill="none" stroke="#E63B2E" stroke-width="1.5"/>
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    const d = Math.abs(sdCircle(u, v, 36, 36, 10.5)) * k - 0.75 * k;
    c.blend(idx, C.accent, Canvas.cov(d));
  });
  // <circle cx="36" cy="36" r="2.5" fill="#0C0C0D"/>
  cv.paint((x, y, idx, c) => {
    const [u, v] = U(x, y);
    c.blend(idx, C.bg, Canvas.cov(sdCircle(u, v, 36, 36, 2.5) * k));
  });
  const rgba = cv.resolve();

  const stride = (W * 3 + 3) & ~3; // 432 for 144px
  const pixels = Buffer.alloc(stride * H);
  for (let y = 0; y < H; y++) {
    const srcRow = (H - 1 - y) * W * 4; // BMP is bottom-up
    const dstRow = y * stride;
    for (let x = 0; x < W; x++) {
      pixels[dstRow + x * 3] = rgba[srcRow + x * 4 + 2]; // B
      pixels[dstRow + x * 3 + 1] = rgba[srcRow + x * 4 + 1]; // G
      pixels[dstRow + x * 3 + 2] = rgba[srcRow + x * 4]; // R
    }
  }
  const file = Buffer.alloc(54 + pixels.length);
  file.write('BM', 0, 'ascii');
  file.writeUInt32LE(54 + pixels.length, 2);
  file.writeUInt32LE(0, 6);
  file.writeUInt32LE(54, 10);
  file.writeUInt32LE(40, 14);
  file.writeInt32LE(W, 18);
  file.writeInt32LE(H, 22);
  file.writeUInt16LE(1, 26);
  file.writeUInt16LE(24, 28);
  file.writeUInt32LE(0, 30); // BI_RGB
  file.writeUInt32LE(pixels.length, 34);
  file.writeInt32LE(2835, 38);
  file.writeInt32LE(2835, 42);
  file.writeUInt32LE(0, 46);
  file.writeUInt32LE(0, 50);
  pixels.copy(file, 54);
  return file;
}

const RAIL_FRAME_COUNT = 16;

// 16 frames, 22.5 degrees apart, so one lap through the table is a full turn.
function buildRailFrames() {
  const frames = [];
  for (let i = 0; i < RAIL_FRAME_COUNT; i++) {
    frames.push(buildRailBmp((i * 2 * Math.PI) / RAIL_FRAME_COUNT));
  }
  return frames;
}

// count 24-bit pixels that differ by more than a rounding step (per channel)
function diffPixels(a, b) {
  let n = 0;
  for (let o = 54; o + 2 < a.length; o += 3) {
    if (Math.abs(a[o] - b[o]) > 8 || Math.abs(a[o + 1] - b[o + 1]) > 8 || Math.abs(a[o + 2] - b[o + 2]) > 8) n++;
  }
  return n;
}

function verifyRailFrames(frames, base) {
  assert(frames.length === RAIL_FRAME_COUNT, 'rail frame count ' + frames.length);
  assert(frames[0].equals(base), 'rail frame 0 identical to rail-vinyl.bmp');
  const hashes = frames.map(sha256);
  assert(new Set(hashes).size === RAIL_FRAME_COUNT, 'rail frame hashes are unique');
  let minAdj = Infinity;
  const adj = [];
  for (let i = 0; i < frames.length; i++) {
    verifyBmp(frames[i]);
    const d = diffPixels(frames[i], frames[(i + 1) % frames.length]);
    adj.push(d);
    if (d < minAdj) minAdj = d;
  }
  // the highlight arc is the only asymmetric detail; every 22.5 degree step has to
  // move a clearly measurable number of pixels or the turn would be invisible.
  assert(minAdj >= 60, 'adjacent rail frames differ by ' + minAdj + ' px (min 60)');
  // half a turn must carry the arc to the opposite side of the disc, so the two
  // frames must differ at least as much as a single 22.5 degree step does
  const opposite = diffPixels(frames[0], frames[RAIL_FRAME_COUNT / 2]);
  assert(opposite >= minAdj, 'opposite rail frames differ by ' + opposite + ' px (min adjacent ' + minAdj + ')');
  return { minAdj, adj, opposite, hashes };
}

// ---------- netmusic.ico : multi-size 32-bit BGRA DIB frames ----------
const ICO_SIZES = [16, 24, 32, 48, 64, 128, 256];

function buildIconFrame(size) {
  const S = size >= 128 ? 2 : 4;
  const cv = new Canvas(size, size, S);
  const D = size * S; // device extent
  const u = (v) => v * D; // normalized -> device
  // rounded charcoal tile
  const margin = 0.045 * D;
  const hw = D / 2 - margin;
  const rad = D * 0.215;
  cv.paint((x, y, idx, c) => {
    c.blend(idx, C.card, Canvas.cov(sdRoundRect(x, y, D / 2, D / 2, hw, hw, rad)));
  });
  // 1px-ish border stroke (thicker relative at tiny sizes so the tile stays readable)
  const bw = Math.max(S * 0.55, D * 0.032);
  cv.paint((x, y, idx, c) => {
    const d = Math.abs(sdRoundRect(x, y, D / 2, D / 2, hw, hw, rad)) - bw / 2;
    c.blend(idx, C.strong, Canvas.cov(d));
  });
  // vinyl record
  const R = D * 0.355;
  paintVinyl(cv, D / 2, D / 2, R, { grooves: size >= 32, dot: size <= 24 });
  return cv.resolve();
}

function buildIco() {
  const frames = ICO_SIZES.map((sz) => ({ size: sz, rgba: buildIconFrame(sz) }));
  const header = Buffer.alloc(6);
  header.writeUInt16LE(0, 0);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(frames.length, 4);
  const entries = [];
  const blobs = [];
  let offset = 6 + 16 * frames.length;
  for (const f of frames) {
    const sz = f.size;
    const xorSize = sz * sz * 4;
    const andStride = (((sz + 31) >> 5) << 2);
    const andSize = andStride * sz;
    const dib = Buffer.alloc(40 + xorSize + andSize);
    dib.writeUInt32LE(40, 0);
    dib.writeInt32LE(sz, 4);
    dib.writeInt32LE(sz * 2, 8); // XOR + AND mask heights
    dib.writeUInt16LE(1, 12);
    dib.writeUInt16LE(32, 14);
    dib.writeUInt32LE(0, 16); // BI_RGB (uncompressed)
    dib.writeUInt32LE(xorSize + andSize, 20);
    dib.writeInt32LE(0, 24);
    dib.writeInt32LE(0, 28);
    dib.writeUInt32LE(0, 32);
    dib.writeUInt32LE(0, 36);
    // XOR bitmap, bottom-up BGRA
    for (let y = 0; y < sz; y++) {
      const srcRow = (sz - 1 - y) * sz * 4;
      const dstRow = 40 + y * sz * 4;
      for (let x = 0; x < sz; x++) {
        dib[dstRow + x * 4] = f.rgba[srcRow + x * 4 + 2]; // B
        dib[dstRow + x * 4 + 1] = f.rgba[srcRow + x * 4 + 1]; // G
        dib[dstRow + x * 4 + 2] = f.rgba[srcRow + x * 4]; // R
        dib[dstRow + x * 4 + 3] = f.rgba[srcRow + x * 4 + 3]; // A
      }
    }
    // AND mask stays all zeroes (alpha channel carries transparency)
    const e = Buffer.alloc(16);
    e.writeUInt8(sz >= 256 ? 0 : sz, 0);
    e.writeUInt8(sz >= 256 ? 0 : sz, 1);
    e.writeUInt8(0, 2);
    e.writeUInt8(0, 3);
    e.writeUInt16LE(1, 4);
    e.writeUInt16LE(32, 6);
    e.writeUInt32LE(dib.length, 8);
    e.writeUInt32LE(offset, 12);
    entries.push(e);
    blobs.push(dib);
    offset += dib.length;
  }
  return Buffer.concat([header, ...entries, ...blobs]);
}

// ---------- self verification ----------
function assert(cond, msg) {
  if (!cond) throw new Error('asset verification failed: ' + msg);
}

function verifyBmp(buf) {
  assert(buf.length === 54 + 432 * 144, 'rail-vinyl.bmp size ' + buf.length);
  assert(buf.toString('ascii', 0, 2) === 'BM', 'BMP magic');
  assert(buf.readUInt32LE(10) === 54, 'BMP pixel offset');
  assert(buf.readUInt32LE(14) === 40, 'BMP header size');
  assert(buf.readInt32LE(18) === 144 && buf.readInt32LE(22) === 144, 'BMP dimensions');
  assert(buf.readUInt16LE(28) === 24, 'BMP bit depth');
  assert(buf.readUInt32LE(30) === 0, 'BMP BI_RGB');
  let nonZero = 0, accent = 0, bg = 0;
  for (let i = 54; i + 2 < buf.length; i += 3) {
    const b = buf[i], g = buf[i + 1], r = buf[i + 2];
    if (r || g || b) nonZero++;
    if (Math.abs(r - 0x12) <= 1 && Math.abs(g - 0x12) <= 1 && Math.abs(b - 0x14) <= 1) bg++;
    if (Math.abs(r - 0xE6) <= 6 && Math.abs(g - 0x3B) <= 6 && Math.abs(b - 0x2E) <= 6) accent++;
  }
  const total = 144 * 144;
  assert(nonZero === total, 'BMP has non-zero pixels everywhere');
  assert(bg > total * 0.25, 'BMP rail background coverage ' + bg);
  assert(accent > 120, 'BMP vermilion accent pixels ' + accent);
  return { bytes: buf.length, bg, accent };
}

function verifyIco(buf) {
  assert(buf.readUInt16LE(0) === 0 && buf.readUInt16LE(2) === 1, 'ICO header');
  const count = buf.readUInt16LE(4);
  assert(count === ICO_SIZES.length, 'ICO frame count ' + count);
  const seen = [];
  for (let i = 0; i < count; i++) {
    const e = 6 + i * 16;
    const w = buf.readUInt8(e) || 256;
    const h = buf.readUInt8(e + 1) || 256;
    const bpp = buf.readUInt16LE(e + 6);
    const bytes = buf.readUInt32LE(e + 8);
    const off = buf.readUInt32LE(e + 12);
    assert(w === h && ICO_SIZES.includes(w), 'ICO frame dims ' + w + 'x' + h);
    assert(bpp === 32, 'ICO frame bpp ' + bpp);
    assert(off + bytes <= buf.length, 'ICO frame in range');
    assert(buf.readUInt32LE(off) === 40, 'DIB header size');
    assert(buf.readInt32LE(off + 4) === w, 'DIB width');
    assert(buf.readInt32LE(off + 8) === w * 2, 'DIB height (XOR+AND)');
    assert(buf.readUInt16LE(off + 14) === 32, 'DIB bitcount');
    assert(buf.readUInt32LE(off + 16) === 0, 'DIB BI_RGB');
    const xorSize = w * w * 4;
    const andSize = (((w + 31) >> 5) << 2) * w;
    assert(bytes === 40 + xorSize + andSize, 'DIB frame bytes ' + bytes);
    // AND mask must be all zeroes
    for (let k = 0; k < andSize; k++) assert(buf[off + 40 + xorSize + k] === 0, 'AND mask zero');
    let opaque = 0, accent = 0, zeroAlpha = 0;
    for (let p = 0; p < w * w; p++) {
      const o = off + 40 + p * 4;
      const a = buf[o + 3];
      if (a === 0) { zeroAlpha++; continue; }
      opaque++;
      const b = buf[o], g = buf[o + 1], r = buf[o + 2];
      if (r - Math.max(g, b) >= 55 && r >= 150) accent++;
    }
    assert(opaque > w * w * 0.3, `ICO ${w}px opaque coverage ${opaque}/${w * w}`);
    assert(zeroAlpha > 0, `ICO ${w}px has transparent corners`);
    assert(accent >= (w <= 16 ? 1 : 4), `ICO ${w}px accent pixels ${accent}`);
    seen.push(w);
  }
  assert(JSON.stringify(seen) === JSON.stringify(ICO_SIZES), 'ICO sizes ' + seen.join(','));
  return { bytes: buf.length, sizes: seen };
}

function sha256(buf) { return crypto.createHash('sha256').update(buf).digest('hex'); }

function main() {
  fs.mkdirSync(ASSETS, { recursive: true });
  const bmp = buildRailBmp();
  const frames = buildRailFrames();
  const ico = buildIco();
  const bmpInfo = verifyBmp(bmp);
  const frameInfo = verifyRailFrames(frames, bmp);
  const icoInfo = verifyIco(ico);
  const bmpPath = path.join(ASSETS, 'rail-vinyl.bmp');
  const icoPath = path.join(ASSETS, 'netmusic.ico');
  fs.writeFileSync(bmpPath, bmp);
  fs.writeFileSync(icoPath, ico);
  // read back from disk to prove the written bytes match what was verified
  assert(sha256(fs.readFileSync(bmpPath)) === sha256(bmp), 'rail-vinyl.bmp disk hash');
  assert(sha256(fs.readFileSync(icoPath)) === sha256(ico), 'netmusic.ico disk hash');
  for (let i = 0; i < frames.length; i++) {
    const framePath = path.join(ASSETS, `rail-vinyl-f${i}.bmp`);
    fs.writeFileSync(framePath, frames[i]);
    assert(sha256(fs.readFileSync(framePath)) === sha256(frames[i]), `rail-vinyl-f${i}.bmp disk hash`);
  }
  console.log(`rail-vinyl.bmp  ${bmpInfo.bytes} bytes  sha256=${sha256(bmp)}  bg=${bmpInfo.bg} accent=${bmpInfo.accent}`);
  console.log(`rail frames     ${frames.length} x ${frames[0].length} bytes  22.5deg  f0==rail-vinyl.bmp  minAdjacentDiff=${frameInfo.minAdj}px  adj=[${frameInfo.adj.join(',')}]`);
  console.log(`netmusic.ico    ${icoInfo.bytes} bytes  sha256=${sha256(ico)}  sizes=${icoInfo.sizes.join(',')}`);
}

main();
