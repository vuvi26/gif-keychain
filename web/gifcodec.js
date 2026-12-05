// ===== GIF-Konverter (läuft im Browser des Handys) =====
// Dekodiert beliebige GIFs, skaliert auf 240x280, quantisiert pro Frame auf 256 Farben
// und kodiert ein neues, schlankes GIF, das der ESP32 direkt abspielen kann.

const OUT_W = 240, OUT_H = 280, MAX_FRAMES = 300;

function readSubBlocks(u8, pos) {
  let total = 0, p = pos;
  for (;;) {
    const n = u8[p];
    if (n === undefined) throw new Error('GIF-Datei ist beschädigt');
    p += 1 + n;
    if (n === 0) break;
    total += n;
  }
  const out = new Uint8Array(total);
  let o = 0; p = pos;
  for (;;) {
    const n = u8[p++];
    if (n === 0) break;
    out.set(u8.subarray(p, p + n), o); o += n; p += n;
  }
  return { data: out, pos: p };
}

function lzwDecode(minCode, data, pixelCount) {
  const out = new Uint8Array(pixelCount);
  if (minCode < 2 || minCode > 8) return out;
  const clear = 1 << minCode, eoi = clear + 1;
  const prefix = new Int16Array(4096), suffix = new Uint8Array(4096), stack = new Uint8Array(4097);
  for (let i = 0; i < clear; i++) { prefix[i] = -1; suffix[i] = i; }
  let size = minCode + 1, mask = (1 << size) - 1, next = eoi + 1, old = -1, first = 0;
  let bits = 0, cur = 0, dp = 0, op = 0;
  while (op < pixelCount) {
    while (bits < size) {
      if (dp >= data.length) return out;
      cur |= data[dp++] << bits; bits += 8;
    }
    const code = cur & mask; cur >>>= size; bits -= size;
    if (code === clear) { size = minCode + 1; mask = (1 << size) - 1; next = eoi + 1; old = -1; continue; }
    if (code === eoi) break;
    if (old === -1) {
      if (code >= clear) continue;
      out[op++] = code; old = code; first = code; continue;
    }
    let c = code, sp = 0;
    if (code >= next) { stack[sp++] = first; c = old; }
    while (c >= clear && sp < 4096) { stack[sp++] = suffix[c]; c = prefix[c]; }
    first = c; stack[sp++] = c;
    while (sp > 0 && op < pixelCount) out[op++] = stack[--sp];
    if (next < 4096) {
      prefix[next] = old; suffix[next] = first; next++;
      if (next > mask && size < 12) { size++; mask = (1 << size) - 1; }
    }
    old = code;
  }
  return out;
}

// Generator: liefert für jeden Frame das fertig zusammengesetzte RGBA-Bild
function* decodeGif(u8) {
  if (u8.length < 13 || u8[0] !== 0x47 || u8[1] !== 0x49 || u8[2] !== 0x46) throw new Error('Das ist keine GIF-Datei');
  let p = 6;
  const W = u8[p] | (u8[p + 1] << 8), H = u8[p + 2] | (u8[p + 3] << 8), f = u8[p + 4];
  p += 7;
  if (!W || !H) throw new Error('GIF hat keine gültige Größe');
  let gct = null;
  if (f & 0x80) { const n = 3 << ((f & 7) + 1); gct = u8.subarray(p, p + n); p += n; }
  const canvas = new Uint8ClampedArray(W * H * 4);
  let saved = null;
  let gce = { delay: 100, trans: -1, disp: 0 };
  while (p < u8.length) {
    const b = u8[p++];
    if (b === 0x3B) break;
    if (b === 0x21) {
      const label = u8[p++];
      if (label === 0xF9 && u8[p] >= 4) {
        const pf = u8[p + 1];
        gce = { disp: (pf >> 2) & 7, trans: (pf & 1) ? u8[p + 4] : -1, delay: (u8[p + 2] | (u8[p + 3] << 8)) * 10 };
      }
      p = readSubBlocks(u8, p).pos;
      continue;
    }
    if (b !== 0x2C) break;
    const x = u8[p] | (u8[p + 1] << 8), y = u8[p + 2] | (u8[p + 3] << 8);
    const w = u8[p + 4] | (u8[p + 5] << 8), h = u8[p + 6] | (u8[p + 7] << 8), lf = u8[p + 8];
    p += 9;
    let ct = gct;
    if (lf & 0x80) { const n = 3 << ((lf & 7) + 1); ct = u8.subarray(p, p + n); p += n; }
    const minCode = u8[p++];
    const r = readSubBlocks(u8, p); p = r.pos;
    if (!ct || !w || !h) { gce = { delay: 100, trans: -1, disp: 0 }; continue; }
    const idx = lzwDecode(minCode, r.data, w * h);
    if (gce.disp === 3) saved = canvas.slice();
    let order = null;
    if (lf & 0x40) {
      order = [];
      for (const [s, st] of [[0, 8], [4, 8], [2, 4], [1, 2]]) for (let rr = s; rr < h; rr += st) order.push(rr);
    }
    const ctLen = ct.length / 3;
    for (let i = 0; i < h; i++) {
      const cy = y + (order ? order[i] : i);
      if (cy >= H) continue;
      for (let j = 0; j < w; j++) {
        const cx = x + j;
        if (cx >= W) break;
        const ci = idx[i * w + j];
        if (ci === gce.trans || ci >= ctLen) continue;
        const o = (cy * W + cx) * 4;
        canvas[o] = ct[ci * 3]; canvas[o + 1] = ct[ci * 3 + 1]; canvas[o + 2] = ct[ci * 3 + 2]; canvas[o + 3] = 255;
      }
    }
    yield { rgba: canvas, W, H, delay: gce.delay };
    if (gce.disp === 2) {
      for (let i = y; i < Math.min(H, y + h); i++) canvas.fill(0, (i * W + x) * 4, (i * W + Math.min(W, x + w)) * 4);
    } else if (gce.disp === 3 && saved) {
      canvas.set(saved);
    }
    gce = { delay: 100, trans: -1, disp: 0 };
  }
}

// Median-Cut auf 15-Bit-Farben -> max. 256 Farben
function quantize(rgba) {
  const hist = new Uint32Array(32768);
  const n = rgba.length >> 2;
  const keys = new Uint16Array(n);
  for (let i = 0, j = 0; j < n; i += 4, j++) {
    const k = ((rgba[i] >> 3) << 10) | ((rgba[i + 1] >> 3) << 5) | (rgba[i + 2] >> 3);
    keys[j] = k; hist[k]++;
  }
  const cols = [];
  for (let k = 0; k < 32768; k++) if (hist[k]) cols.push(k);
  const mkBox = (c) => {
    let mn0 = 31, mn1 = 31, mn2 = 31, mx0 = 0, mx1 = 0, mx2 = 0, cnt = 0;
    for (const k of c) {
      const a = k >> 10, b = (k >> 5) & 31, d = k & 31;
      if (a < mn0) mn0 = a; if (a > mx0) mx0 = a;
      if (b < mn1) mn1 = b; if (b > mx1) mx1 = b;
      if (d < mn2) mn2 = d; if (d > mx2) mx2 = d;
      cnt += hist[k];
    }
    const rg = [mx0 - mn0, mx1 - mn1, mx2 - mn2];
    const axis = rg[0] >= rg[1] && rg[0] >= rg[2] ? 0 : (rg[1] >= rg[2] ? 1 : 2);
    return { c, axis, prio: c.length > 1 ? (rg[axis] + 1) * Math.sqrt(cnt) : -1, cnt };
  };
  const boxes = [mkBox(cols)];
  while (boxes.length < 256) {
    let bi = -1, bp = -1;
    for (let i = 0; i < boxes.length; i++) if (boxes[i].prio > bp) { bp = boxes[i].prio; bi = i; }
    if (bi < 0 || bp < 0) break;
    const box = boxes[bi];
    const sh = box.axis === 0 ? 10 : box.axis === 1 ? 5 : 0;
    box.c.sort((a, b) => ((a >> sh) & 31) - ((b >> sh) & 31));
    let acc = 0, cut = 0;
    // höchstens bis length-2, sonst bleibt die rechte Hälfte leer (Bug: führte zu sehr wenigen Farben)
    for (; cut < box.c.length - 2; cut++) { acc += hist[box.c[cut]]; if (acc >= box.cnt / 2) break; }
    boxes.splice(bi, 1, mkBox(box.c.slice(0, cut + 1)), mkBox(box.c.slice(cut + 1)));
  }
  const pal = new Uint8Array(768), lut = new Uint8Array(32768);
  boxes.forEach((box, bi) => {
    let r = 0, g = 0, b = 0, t = 0;
    for (const k of box.c) {
      const h = hist[k];
      r += ((k >> 10) << 3 | (k >> 12)) * h;
      g += (((k >> 5) & 31) << 3 | ((k >> 7) & 7)) * h;
      b += ((k & 31) << 3 | ((k >> 2) & 7)) * h;
      t += h; lut[k] = bi;
    }
    pal[bi * 3] = Math.round(r / t); pal[bi * 3 + 1] = Math.round(g / t); pal[bi * 3 + 2] = Math.round(b / t);
  });
  const idx = new Uint8Array(n);
  for (let j = 0; j < n; j++) idx[j] = lut[keys[j]];
  return { idx, pal };
}

class ByteOut {
  constructor() { this.buf = new Uint8Array(1 << 20); this.n = 0; }
  ensure(k) {
    if (this.n + k > this.buf.length) {
      const nb = new Uint8Array(Math.max(this.buf.length * 2, this.n + k));
      nb.set(this.buf.subarray(0, this.n)); this.buf = nb;
    }
  }
  b(v) { this.ensure(1); this.buf[this.n++] = v; }
  w(v) { this.b(v & 255); this.b((v >> 8) & 255); }
  arr(a) { this.ensure(a.length); this.buf.set(a, this.n); this.n += a.length; }
  str(s) { for (let i = 0; i < s.length; i++) this.b(s.charCodeAt(i)); }
  bytes() { return this.buf.slice(0, this.n); }
}

function lzwEncode(minCode, idx, out) {
  out.b(minCode);
  const clear = 1 << minCode, eoi = clear + 1;
  let size = minCode + 1, next = eoi + 1, dict = new Map();
  let cur = 0, bits = 0, bn = 0;
  const blk = new Uint8Array(255);
  const emit = (c) => {
    cur |= c << bits; bits += size;
    while (bits >= 8) {
      blk[bn++] = cur & 255; cur >>>= 8; bits -= 8;
      if (bn === 255) { out.b(255); out.arr(blk); bn = 0; }
    }
  };
  emit(clear);
  let code = idx[0];
  for (let i = 1; i < idx.length; i++) {
    const k = idx[i], key = (code << 8) | k, v = dict.get(key);
    if (v !== undefined) { code = v; continue; }
    emit(code);
    if (next === 4096) { emit(clear); dict = new Map(); next = eoi + 1; size = minCode + 1; }
    else { if (next >= (1 << size)) size++; dict.set(key, next++); }
    code = k;
  }
  emit(code); emit(eoi);
  if (bits > 0) { blk[bn++] = cur & 255; if (bn === 255) { out.b(255); out.arr(blk); bn = 0; } }
  if (bn > 0) { out.b(bn); out.arr(blk.subarray(0, bn)); }
  out.b(0);
}

function gifStart(out, W, H) {
  out.str('GIF89a'); out.w(W); out.w(H); out.b(0); out.b(0); out.b(0);
  out.b(0x21); out.b(0xFF); out.b(11); out.str('NETSCAPE2.0'); out.b(3); out.b(1); out.w(0); out.b(0);
}

function gifFrame(out, W, H, idx, pal, delayMs) {
  out.b(0x21); out.b(0xF9); out.b(4); out.b(0x04); out.w(Math.max(2, Math.round(delayMs / 10))); out.b(0); out.b(0);
  out.b(0x2C); out.w(0); out.w(0); out.w(W); out.w(H); out.b(0x87);
  out.arr(pal);
  lzwEncode(8, idx, out);
}

if (typeof module !== 'undefined') module.exports = { decodeGif, quantize, lzwEncode, lzwDecode, ByteOut, gifStart, gifFrame, OUT_W, OUT_H, MAX_FRAMES };
