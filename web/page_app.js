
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

async function processFile(f, origName) {
  if (!f || busy) return;
  busy = true; $('pick').disabled = true; setStatus('Lese Datei…', 0);
  try {
    const mode = document.querySelector('input[name=mode]:checked').value;
    const gif = await convert(f, mode);
    $('preview').src = URL.createObjectURL(new Blob([gif], { type: 'image/gif' }));
    $('preview').style.display = 'block';
    if (gif.length > MAX_UPLOAD) throw new Error(`Auch nach dem Verkleinern noch ${fmt(gif.length)} groß (max. 4 MB). Nimm ein kürzeres GIF.`);
    if (freeBytes !== null && gif.length + 32768 > freeBytes) throw new Error(`Braucht ${fmt(gif.length)}, frei sind nur ${fmt(freeBytes)}. Lösch erst ein GIF.`);
    await upload(gif, makeName(origName));
    setStatus(`Fertig ✓ (${fmt(gif.length)}) – läuft jetzt auf dem Anhänger`, 1);
    refresh();
  } catch (e) { setStatus('Fehler: ' + (e.message || e), 0); }
  busy = false; $('pick').disabled = false;
}

$('pick').onclick = () => $('file').click();
$('file').onchange = () => {
  const f = $('file').files[0]; $('file').value = '';
  if (f) processFile(f, f.name);
};

// ===== WLAN =====
let cfg = { mode: 'ap', ssid: '', ip: '', host: 'keychain.local', giphy: '' };
const post = (url, data) => fetch(url, { method: 'POST', body: new URLSearchParams(data || {}) });

async function loadCfg() {
  try { cfg = await (await fetch('/api/wifi', { cache: 'no-store' })).json(); } catch (e) { return; }
  $('wstate').textContent = cfg.mode === 'sta'
    ? `Verbunden mit „${cfg.ssid}“.\nErreichbar unter http://${cfg.host} oder http://${cfg.ip}`
    : cfg.ssid
      ? `„${cfg.ssid}“ ist gespeichert, war beim Start aber nicht erreichbar. Gerade läuft das eigene WLAN „GIF-Keychain“.`
      : 'Gerade läuft das eigene WLAN „GIF-Keychain“. Trag dein Heim-WLAN ein, dann klappt auch die GIF-Suche.';
  if (cfg.ssid && !$('wssid').value) $('wssid').value = cfg.ssid;
  $('wforget').style.display = cfg.ssid ? 'block' : 'none';
  renderGiphy();
}

$('wscan').onclick = async () => {
  const b = $('wscan'); b.disabled = true; b.textContent = '…';
  $('wmsg').textContent = 'Suche WLANs in der Nähe…';
  try {
    for (let k = 0; k < 25; k++) {
      const j = await (await fetch('/api/scan', { cache: 'no-store' })).json();
      if (j.list) {
        const L = $('wlist'); L.innerHTML = '';
        for (const s of j.list) {
          const c = document.createElement('button'); c.type = 'button'; c.textContent = s;
          c.onclick = () => { $('wssid').value = s; $('wpass').focus(); };
          L.append(c);
        }
        $('wmsg').textContent = j.list.length ? 'Tipp dein WLAN an:' : 'Keine WLANs gefunden.';
        break;
      }
      await new Promise((r) => setTimeout(r, 700));
    }
  } catch (e) { $('wmsg').textContent = 'Suche fehlgeschlagen.'; }
  b.disabled = false; b.textContent = 'Suchen';
};

$('wform').onsubmit = async (e) => {
  e.preventDefault();
  const ssid = $('wssid').value.trim();
  if (!ssid) return;
  try {
    const r = await post('/api/wifi', { ssid, pass: $('wpass').value });
    if (!r.ok) { $('wmsg').textContent = 'Fehler: ' + (await r.text()); return; }
  } catch (e) { $('wmsg').textContent = 'Keine Verbindung zum Anhänger.'; return; }
  $('wpass').value = '';
  $('wmsg').textContent = `Gespeichert ✓ Der Anhänger verbindet sich jetzt mit „${ssid}“.\n\n` +
    `1. Verbinde dein Handy wieder mit „${ssid}“.\n` +
    `2. Öffne http://${cfg.host || 'keychain.local'}. Klappt das nicht, nimm die IP-Adresse, die auf dem Anhänger steht.\n\n` +
    'Falls die Verbindung nicht klappt (z. B. Passwort falsch), macht der Anhänger nach ein paar Sekunden wieder sein eigenes WLAN „GIF-Keychain“ auf.';
};

$('wforget').onclick = async () => {
  if (!confirm('Gespeichertes WLAN vergessen?')) return;
  try { await post('/api/forget'); } catch (e) {}
  $('wssid').value = '';
  $('wmsg').textContent = cfg.mode === 'sta'
    ? 'Vergessen. Der Anhänger macht jetzt wieder sein eigenes WLAN „GIF-Keychain“ auf.'
    : 'Vergessen.';
  setTimeout(loadCfg, 800);
};

// ===== GIF-Suche (GIPHY) =====
let gq = '', gOff = 0, gBusy = false;

function renderGiphy() {
  const B = $('gbody');
  if (cfg.mode !== 'sta') {
    B.innerHTML = '<div class="s">Geht nur, wenn der Anhänger in deinem Heim-WLAN ist (siehe „WLAN“ unten). Im eigenen WLAN des Anhängers hat dein Handy kein Internet.</div>';
    return;
  }
  if (!cfg.giphy) {
    B.innerHTML = '<div class="s">Einmalig einen kostenlosen GIPHY-API-Key eintragen:\n' +
      '1. Auf <a href="https://developers.giphy.com/dashboard/" target="_blank" rel="noopener">developers.giphy.com</a> anmelden\n' +
      '2. „Create an API Key“ → „API“ wählen\n3. Key kopieren und hier einfügen</div>' +
      '<input class="in" id="gkey" placeholder="API-Key" autocomplete="off" autocapitalize="off"><button id="gsave">Key speichern</button><div class="s" id="gkmsg"></div>';
    $('gsave').onclick = saveKey;
    return;
  }
  if ($('gq')) return;
  B.innerHTML = '<form id="gform" class="row2"><input class="in" id="gq" placeholder="z. B. katze, party, anime" enterkeyhint="search" autocomplete="off">' +
    '<button class="sm">Suchen</button></form><div class="grid" id="ggrid"></div>' +
    '<button id="gmore" class="show" style="display:none;margin-top:8px">Mehr laden</button>' +
    '<div class="pg">Powered by GIPHY · <a href="#" id="gkeychg" style="color:#777">Key ändern</a></div>';
  $('gform').onsubmit = (e) => { e.preventDefault(); gq = $('gq').value.trim(); $('gq').blur(); gSearch(false); };
  $('gmore').onclick = () => gSearch(true);
  $('gkeychg').onclick = (e) => { e.preventDefault(); cfg.giphy = ''; renderGiphy(); };
  gSearch(false);   // zeigt am Anfang die Trends
}

async function saveKey() {
  const k = $('gkey').value.trim();
  if (!k) return;
  try {
    const r = await post('/api/giphy', { key: k });
    if (!r.ok) { $('gkmsg').textContent = 'Fehler: ' + (await r.text()); return; }
  } catch (e) { $('gkmsg').textContent = 'Keine Verbindung zum Anhänger.'; return; }
  cfg.giphy = k; $('gbody').innerHTML = ''; renderGiphy();
}

async function gSearch(more) {
  if (gBusy) return;
  gBusy = true;
  const G = $('ggrid');
  if (!more) { gOff = 0; G.innerHTML = ''; }
  const ep = gq ? 'search' : 'trending';
  const u = `https://api.giphy.com/v1/gifs/${ep}?api_key=${encodeURIComponent(cfg.giphy)}` +
    (gq ? `&q=${encodeURIComponent(gq)}&lang=de` : '') + `&limit=24&offset=${gOff}&rating=pg-13`;
  try {
    const r = await fetch(u);
    if (r.status === 401 || r.status === 403) throw new Error('API-Key ungültig. Tipp unten auf „Key ändern“.');
    if (r.status === 429) throw new Error('Zu viele Suchen, warte kurz.');
    const j = await r.json();
    for (const g of j.data || []) {
      const im = g.images || {};
      const th = (im.fixed_width_small && (im.fixed_width_small.webp || im.fixed_width_small.url)) || (im.preview_gif && im.preview_gif.url);
      const src = (im.downsized_medium && im.downsized_medium.url) || (im.original && im.original.url);
      if (!th || !src) continue;
      const img = document.createElement('img');
      img.loading = 'lazy'; img.src = th; img.alt = g.title || '';
      img.onclick = () => pickGiphy(src, g.title || 'giphy');
      G.append(img);
    }
    gOff += (j.data || []).length;
    if (!gOff) G.innerHTML = '<div class="s">Nichts gefunden.</div>';
    $('gmore').style.display = j.pagination && gOff < j.pagination.total_count ? 'block' : 'none';
  } catch (e) {
    G.insertAdjacentHTML('beforeend', `<div class="s">Fehler: ${esc(e.message || 'Keine Internetverbindung')}</div>`);
  }
  gBusy = false;
}

async function pickGiphy(url, title) {
  if (busy) return;
  $('status').scrollIntoView({ behavior: 'smooth', block: 'center' });
  setStatus('Lade GIF von GIPHY…', 0);
  let blob;
  try {
    const r = await fetch(url);
    if (!r.ok) throw 0;
    blob = await r.blob();
  } catch (e) { setStatus('Fehler: GIF konnte nicht geladen werden', 0); return; }
  const name = title.replace(/\s+GIF\b.*$/i, '').trim() || 'giphy';
  await processFile(blob, name + '.gif');
}

refresh();
loadCfg();
