// Automatisch erzeugt von web/build_page.py – nicht direkt bearbeiten
#pragma once
#include <Arduino.h>
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="de"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>GIF-Keychain</title>
<style>
*{box-sizing:border-box}body{margin:0;font-family:system-ui,sans-serif;background:#111;color:#eee;padding:16px;max-width:520px;margin:auto}
h1{font-size:22px;margin:4px 0 2px}.sub{color:#999;font-size:13px;margin-bottom:16px}
.card{background:#1c1c1c;border-radius:14px;padding:14px;margin-bottom:14px}
button,.btn{background:#6c5ce7;color:#fff;border:0;border-radius:10px;padding:12px 14px;font-size:16px;width:100%;cursor:pointer}
button:disabled{opacity:.5}.row{display:flex;gap:8px;margin:10px 0}.row label{flex:1;background:#262626;border-radius:10px;padding:10px;text-align:center;font-size:14px}
.row input{margin-right:6px}#status{font-size:14px;color:#bbb;min-height:20px;margin-top:10px;white-space:pre-line}
#preview{display:none;margin:12px auto 0;width:120px;height:140px;border-radius:14px;background:#000}
.item{display:flex;align-items:center;gap:10px;padding:8px 0;border-bottom:1px solid #2a2a2a}.item:last-child{border:0}
.item img{width:48px;height:56px;border-radius:8px;background:#000;object-fit:cover}.item .n{flex:1;font-size:14px;word-break:break-all}
.item .s{font-size:12px;color:#888}.item button{width:auto;padding:8px 10px;font-size:13px}.del{background:#c0392b}.show{background:#2d3436}
.bar{height:6px;background:#262626;border-radius:3px;overflow:hidden;margin-top:8px}.bar div{height:100%;background:#6c5ce7;width:0}
</style></head><body>
<h1>GIF-Keychain</h1><div class="sub" id="space">…</div>
<div class="card">
<input type="file" id="file" accept="image/gif,image/*" style="display:none">
<button id="pick">GIF auswählen</button>
<div class="row"><label><input type="radio" name="mode" value="cover" checked>Füllen</label><label><input type="radio" name="mode" value="contain">Ganz zeigen</label></div>
<img id="preview" alt="">
<div class="bar"><div id="prog"></div></div>
<div id="status"></div>
</div>
<div class="card"><b>Auf dem Anhänger</b><div id="list"></div></div>
<script>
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
    for (; cut < box.c.length - 1; cut++) { acc += hist[box.c[cut]]; if (acc >= box.cnt / 2) break; }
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


// ===== Upload-Seite =====
const $ = (id) => document.getElementById(id);
const MAX_UPLOAD = 4 * 1024 * 1024;
let busy = false, freeBytes = null, names = [];
const fmt = (b) => b > 1048576 ? (b / 1048576).toFixed(1) + ' MB' : Math.round(b / 1024) + ' KB';
const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const sleep0 = () => new Promise((r) => setTimeout(r, 0));

function setStatus(t, p) { $('status').textContent = t; if (p !== undefined) $('prog').style.width = Math.round(p * 100) + '%'; }

async function refresh() {
  try {
    const j = await (await fetch('/api/list', { cache: 'no-store' })).json();
    freeBytes = j.free; names = j.files.map((f) => f.name);
    $('space').textContent = `${j.files.length} GIFs · ${fmt(j.free)} frei von ${fmt(j.total)}`;
    const L = $('list'); L.innerHTML = '';
    if (!j.files.length) L.innerHTML = '<div class="s" style="padding:8px 0">Noch keine GIFs drauf.</div>';
    for (const f of j.files) {
      const d = document.createElement('div'); d.className = 'item';
      d.innerHTML = `<img loading="lazy" src="/g/${encodeURIComponent(f.name)}"><div class="n">${esc(f.name)}${f.name === j.current ? ' ▶' : ''}<div class="s">${fmt(f.size)}</div></div>`;
      const s = document.createElement('button'); s.className = 'show'; s.textContent = 'Zeigen';
      s.onclick = () => act('show', f.name);
      const x = document.createElement('button'); x.className = 'del'; x.textContent = 'Löschen';
      x.onclick = () => { if (confirm(f.name + ' löschen?')) act('delete', f.name); };
      d.append(s, x); L.append(d);
    }
  } catch (e) { $('space').textContent = 'Keine Verbindung zum Anhänger'; }
}

async function act(a, name) {
  await fetch(`/api/${a}?name=${encodeURIComponent(name)}`, { method: 'POST' });
  setTimeout(refresh, 400);
}

function skipBlocks(u8, p) { for (;;) { const n = u8[p]; if (n === undefined) throw 0; p += 1 + n; if (n === 0) return p; } }
function countFrames(u8) {
  let p = 13, n = 0; const f = u8[10];
  if (f & 0x80) p += 3 << ((f & 7) + 1);
  try {
    while (p < u8.length) {
      const b = u8[p++];
      if (b === 0x3B) break;
      if (b === 0x21) { p++; p = skipBlocks(u8, p); }
      else if (b === 0x2C) { const lf = u8[p + 8]; p += 9; if (lf & 0x80) p += 3 << ((lf & 7) + 1); p++; p = skipBlocks(u8, p); n++; }
      else break;
    }
  } catch (e) {}
  return n;
}

async function convert(file, mode) {
  const u8 = new Uint8Array(await file.arrayBuffer());
  const dst = document.createElement('canvas'); dst.width = OUT_W; dst.height = OUT_H;
  const dctx = dst.getContext('2d', { willReadFrequently: true });
  const draw = (src, W, H) => {
    dctx.fillStyle = '#000'; dctx.fillRect(0, 0, OUT_W, OUT_H);
    const s = mode === 'cover' ? Math.max(OUT_W / W, OUT_H / H) : Math.min(OUT_W / W, OUT_H / H);
    const dw = W * s, dh = H * s;
    dctx.imageSmoothingEnabled = true; dctx.imageSmoothingQuality = 'high';
    dctx.drawImage(src, (OUT_W - dw) / 2, (OUT_H - dh) / 2, dw, dh);
    return dctx.getImageData(0, 0, OUT_W, OUT_H).data;
  };
  const out = new ByteOut(); gifStart(out, OUT_W, OUT_H);
  let n = 0;
  const isGif = u8[0] === 0x47 && u8[1] === 0x49 && u8[2] === 0x46;
  if (!isGif) {
    // Standbild (JPG/PNG/...) -> GIF mit einem Frame
    const bmp = await createImageBitmap(file);
    const q = quantize(draw(bmp, bmp.width, bmp.height));
    gifFrame(out, OUT_W, OUT_H, q.idx, q.pal, 1000); n = 1;
  } else {
    const total = Math.max(1, countFrames(u8));
    const step = Math.ceil(total / MAX_FRAMES);   // sehr lange GIFs ausdünnen
    const src = document.createElement('canvas'), sctx = src.getContext('2d');
    let i = 0;
    for (const fr of decodeGif(u8)) {
      if (fr.W * fr.H > 4096 * 4096) throw new Error('GIF ist zu riesig');
      if (i === 0) { src.width = fr.W; src.height = fr.H; }
      if (i % step === 0) {
        sctx.putImageData(new ImageData(fr.rgba, fr.W, fr.H), 0, 0);
        const q = quantize(draw(src, fr.W, fr.H));
        const d = fr.delay < 20 ? 100 : fr.delay;
        gifFrame(out, OUT_W, OUT_H, q.idx, q.pal, d * step);
        n++;
      }
      i++;
      if (i % 3 === 0) { setStatus(`Konvertiere… Frame ${i}/${total}`, 0.7 * i / total); await sleep0(); }
    }
  }
  if (!n) throw new Error('Keine Bilder im GIF gefunden');
  out.b(0x3B);
  return out.bytes();
}

function upload(bytes, name) {
  return new Promise((res, rej) => {
    const fd = new FormData();
    fd.append('file', new Blob([bytes], { type: 'image/gif' }), name);
    const x = new XMLHttpRequest();
    x.open('POST', '/api/upload');
    x.upload.onprogress = (e) => { if (e.lengthComputable) setStatus(`Lade hoch… ${Math.round(100 * e.loaded / e.total)} %`, 0.7 + 0.3 * e.loaded / e.total); };
    x.onload = () => x.status === 200 ? res() : rej(new Error(x.responseText || ('HTTP ' + x.status)));
    x.onerror = () => rej(new Error('Verbindung abgebrochen'));
    x.send(fd);
  });
}

function makeName(orig) {
  let base = orig.replace(/\.[^.]*$/, '').replace(/[^A-Za-z0-9_-]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 18) || 'gif';
  let name = base + '.gif', k = 2;
  while (names.includes(name)) name = base.slice(0, 15) + '-' + (k++) + '.gif';
  return name;
}

$('pick').onclick = () => $('file').click();
$('file').onchange = async () => {
  const f = $('file').files[0]; $('file').value = '';
  if (!f || busy) return;
  busy = true; $('pick').disabled = true; setStatus('Lese Datei…', 0);
  try {
    const mode = document.querySelector('input[name=mode]:checked').value;
    const gif = await convert(f, mode);
    $('preview').src = URL.createObjectURL(new Blob([gif], { type: 'image/gif' }));
    $('preview').style.display = 'block';
    if (gif.length > MAX_UPLOAD) throw new Error(`Auch nach dem Verkleinern noch ${fmt(gif.length)} groß (max. 4 MB). Nimm ein kürzeres GIF.`);
    if (freeBytes !== null && gif.length + 32768 > freeBytes) throw new Error(`Braucht ${fmt(gif.length)}, frei sind nur ${fmt(freeBytes)}. Lösch erst ein GIF.`);
    await upload(gif, makeName(f.name));
    setStatus(`Fertig ✓ (${fmt(gif.length)}) – läuft jetzt auf dem Anhänger`, 1);
    refresh();
  } catch (e) { setStatus('Fehler: ' + (e.message || e), 0); }
  busy = false; $('pick').disabled = false;
};
refresh();
</script></body></html>
)rawliteral";
