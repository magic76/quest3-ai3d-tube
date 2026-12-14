package com.magic76.ai3dtube.ui

internal val REMOTE_PAGE = """
<!doctype html>
<html lang="zh-Hant">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Quest 3 · 遙控器</title>
<style>
:root{color-scheme:dark;font:16px system-ui,sans-serif;background:#10131a;color:#eef1f7}
*{box-sizing:border-box}body{margin:auto;max-width:620px;padding:20px 16px 40px}
h1{font-size:1.65rem;margin:0 0 6px}h2{font-size:1rem;margin:0 0 14px}
p{margin:8px 0;color:#adb9cb;overflow-wrap:anywhere}section{background:#1b202b;border:1px solid #343e51;border-radius:14px;padding:16px;margin:16px 0}
form,.row{display:flex;gap:8px;align-items:center}input,button{font:inherit;border-radius:9px;min-height:44px}
input:not([type=range]){width:100%;min-width:0;padding:10px;background:#10131a;color:#fff;border:1px solid #5a6881}
button{padding:9px 14px;border:0;background:#80b5ff;color:#10213a;font-weight:650;cursor:pointer}
button:disabled,input:disabled{opacity:.45;cursor:not-allowed}button.secondary{background:#343e51;color:#fff}
label{display:block;margin:14px 0 5px}input[type=range]{width:100%;accent-color:#80b5ff}
output{float:right;font-variant-numeric:tabular-nums}.result{width:100%;display:flex;align-items:center;gap:12px;text-align:left;margin:8px 0;background:#293244;color:#fff}
.result img{width:100px;aspect-ratio:16/9;object-fit:cover;border-radius:6px}.result span{min-width:0;overflow-wrap:anywhere}
small{color:#adb9cb}#message{min-height:1.5em;white-space:pre-wrap} [hidden]{display:none!important}
</style>
</head>
<body>
<header><h1>Quest 3 遙控器</h1><p id="connection">尚未配對</p></header>
<section id="pairing">
<h2>連接你的頭戴裝置</h2><p>在 Quest 上取得一次性配對碼。只在可信任的私人 Wi-Fi 使用。</p>
<form id="pairForm"><input id="code" type="password" placeholder="一次性配對碼" aria-label="一次性配對碼" autocomplete="off" required><button>配對</button></form>
</section>
<main id="controls" hidden>
<section><h2>播放影片</h2>
<form id="urlForm"><input id="videoUrl" type="url" placeholder="貼上 YouTube 或影片網址" aria-label="影片網址" required><button>播放</button></form>
<label for="query">搜尋 YouTube</label>
<form id="searchForm"><input id="query" type="search" maxlength="200" placeholder="影片名稱或關鍵字" required><button id="searchButton">搜尋</button></form>
<div id="results"></div>
<h2 style="margin-top:16px">相關推薦 / 最近播放</h2>
<div id="recommended"></div>
</section>
<section><h2>目前播放</h2><p id="currentUrl"></p>
<button id="togglePlay">播放／暫停</button>
<label for="seek">播放進度 <output id="time">—</output></label>
<input type="range" id="seek" min="0" max="0" value="0" step="1" disabled>
</section>
<section><h2>3D 影院</h2><button id="toggle3d">切換 2D／3D</button>
<label for="strength">3D 強度 <output id="strengthValue"></output></label>
<input type="range" id="strength" min="0" max="0.08" step="0.001">
<label for="dist">巨幕距離 <output id="distValue"></output></label>
<input type="range" id="dist" min="1" max="10" step="0.1">
<label for="width">巨幕寬度 <output id="widthValue"></output></label>
<input type="range" id="width" min="1" max="8" step="0.1">
</section>
<button id="disconnect" class="secondary">中斷手機連線</button>
</main>
<p id="message" role="status" aria-live="polite"></p>
<script>
'use strict';
const el = id => document.getElementById(id);
let token = '', openLan = false, state = null, busy = false, refreshing = false, searching = false;
try { token = sessionStorage.getItem('questRemoteSession') || ''; } catch (_) {}
function remember(value) {
  token = value;
  try { if (value) sessionStorage.setItem('questRemoteSession', value); else sessionStorage.removeItem('questRemoteSession'); } catch (_) {}
  const ready = !!value || openLan;
  el('pairing').hidden = ready;
  el('controls').hidden = !ready;
  el('disconnect').hidden = openLan;
  el('connection').textContent = openLan ? '已連線（區網直連）' : (value ? '已配對' : '尚未配對');
}
function message(text) { el('message').textContent = text; }
async function api(path, method = 'GET', extra = {}) {
  const headers = Object.assign({}, extra);
  if (token) headers.Authorization = 'Bearer ' + token;
  const response = await fetch(path, {method, headers, cache:'no-store', credentials:'omit', redirect:'error'});
  const data = await response.json();
  if (response.status === 401 && path !== '/pair') remember('');
  if (!response.ok || !data.ok) throw new Error(data.error || '操作失敗');
  return data;
}
function params(values) { return '?' + new URLSearchParams(values).toString(); }
function clock(ms) {
  if (ms == null) return '—';
  const seconds = Math.floor(ms / 1000);
  return Math.floor(seconds / 60) + ':' + String(seconds % 60).padStart(2,'0');
}
const editing = new Set();
function setSlider(id, value, label) {
  if (editing.has(id)) return;
  el(id).value = value;
  el(id + 'Value').textContent = label;
}
function render(s) {
  state = s;
  el('currentUrl').textContent = s.url;
  el('query').disabled = !s.canSearch; el('searchButton').disabled = searching || !s.canSearch;
  el('togglePlay').disabled = !s.canPlayPause;
  el('togglePlay').textContent = s.isPlaying ? '暫停' : '播放';
  el('toggle3d').textContent = s.mode3d ? '3D 已開啟 · 切換 2D' : '2D 已開啟 · 切換 3D';
  el('seek').disabled = !s.canSeek || !s.durationMs;
  if (!editing.has('seek')) {
    el('seek').max = s.durationMs || 0;
    el('seek').value = s.positionMs || 0;
    el('time').textContent = clock(s.positionMs) + ' / ' + clock(s.durationMs);
  }
  setSlider('strength', s.depthStrength, Number(s.depthStrength).toFixed(3));
  setSlider('dist', s.screenDistanceMeters, Number(s.screenDistanceMeters).toFixed(1) + ' m');
  setSlider('width', s.screenWidthMeters, Number(s.screenWidthMeters).toFixed(1) + ' m');
  el('dist').disabled = el('width').disabled = !s.canScreen;
}
async function refresh() {
  if ((!token && !openLan) || busy || refreshing) return;
  refreshing = true;
  const session = token;
  try { const s = await api('/status'); if ((openLan || session === token) && !busy) render(s); }
  catch (e) { message(e.message); }
  finally { refreshing = false; }
}
async function loadRecommended() {
  if (!token && !openLan) return;
  try {
    const data = await api('/recommended');
    const box = el('recommended');
    box.replaceChildren();
    for (const item of data.results || []) {
      const b = document.createElement('button'); b.type = 'button'; b.className = 'result';
      if (item.thumbnailUrl && /^https:\/\//i.test(item.thumbnailUrl)) {
        const img = document.createElement('img'); img.src = item.thumbnailUrl; img.alt = ''; img.loading = 'lazy'; img.referrerPolicy = 'no-referrer'; b.append(img);
      }
      const title = document.createElement('span');
      title.textContent = item.title + (item.durationSec == null ? '' : ' · ' + clock(item.durationSec * 1000));
      b.append(title); b.onclick = () => play(item.url); box.append(b);
    }
  } catch (_) {}
}
async function command(path, notice = '') {
  if ((!token && !openLan) || busy) return;
  busy = true;
  try {
    const result = await api(path, 'POST');
    if ('mode3d' in result) render(result);
    message(notice);
    if (path.startsWith('/play?')) setTimeout(loadRecommended, 2500);
  } catch (e) { message(e.message); }
  finally { busy = false; await refresh(); }
}
el('pairForm').addEventListener('submit', async e => {
  e.preventDefault();
  const code = el('code').value.trim(); el('code').value = '';
  try {
    const result = await api('/pair', 'POST', {'X-Pairing-Code':code});
    remember(result.token); message(''); await refresh();
  } catch (e) { message(e.message); }
});
el('disconnect').onclick = async () => {
  try { await api('/unpair', 'POST'); remember(''); state = null; el('results').replaceChildren(); message('在 Quest 上重新產生配對碼即可再次連線。'); }
  catch (e) { message(e.message); }
};
function play(url) { return command('/play' + params({url}), '已送出播放請求，等待 Quest 解析影片。'); }
el('urlForm').onsubmit = e => { e.preventDefault(); play(el('videoUrl').value.trim()); };
el('searchForm').onsubmit = async e => {
  e.preventDefault();
  const q = el('query').value.trim();
  if (!q || el('searchButton').disabled) return;
  searching = true; el('searchButton').disabled = true;
  el('results').replaceChildren(); message('搜尋中…');
  const session = token;
  try {
    const data = await api('/search' + params({q}));
    if (token !== session) return;
    for (const item of data.results) {
      const b = document.createElement('button'); b.type = 'button'; b.className = 'result';
      if (item.thumbnailUrl && /^https:\/\//i.test(item.thumbnailUrl)) {
        const img = document.createElement('img'); img.src = item.thumbnailUrl; img.alt = ''; img.loading = 'lazy'; img.referrerPolicy = 'no-referrer'; b.append(img);
      }
      const title = document.createElement('span');
      title.textContent = item.title + (item.durationSec == null ? '' : ' · ' + clock(item.durationSec * 1000));
      b.append(title); b.onclick = () => play(item.url); el('results').append(b);
    }
    message(data.results.length ? '' : '找不到影片');
  } catch (e) { message(e.message); }
  finally { searching = false; el('searchButton').disabled = !state?.canSearch; }
};
el('togglePlay').onclick = () => command('/play-pause');
el('toggle3d').onclick = () => { if (state) command('/3d' + params({enabled:state.mode3d ? 0 : 1})); };
for (const id of ['seek','strength','dist','width']) {
  const slider = el(id);
  slider.addEventListener('input', () => {
    editing.add(id);
    if (id === 'seek') el('time').textContent = clock(Number(slider.value)) + ' / ' + clock(state?.durationMs);
    else el(id+'Value').textContent = slider.value + (id === 'strength' ? '' : ' m');
  });
  slider.addEventListener('change', () => {
    editing.delete(id);
    const path = id === 'seek' ? '/seek' + params({ms:slider.value}) :
      id === 'strength' ? '/3d' + params({strength:slider.value}) : '/screen' + params({[id]:slider.value});
    command(path);
  });
  slider.addEventListener('pointercancel', () => { editing.delete(id); refresh(); });
}
(async () => {
  if (!token) {
    try {
      const s = await api('/status');
      openLan = true;
      remember('');
      render(s);
      loadRecommended();
    } catch (_) {
      remember('');
    }
  } else {
    remember(token);
    await refresh();
    loadRecommended();
  }
  setInterval(refresh, 1000);
  setInterval(loadRecommended, 8000);
})();
</script>
</body>
</html>
""".trimIndent()
