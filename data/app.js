'use strict';
// Shared script for all dashboard pages (selected by <body data-page>).
const $ = (s) => document.querySelector(s);
const page = document.body.dataset.page;

// ---------- helpers ----------
const fmtBytes = (b) => b >= 1048576 ? (b / 1048576).toFixed(2) + ' MB'
                      : b >= 1024 ? (b / 1024).toFixed(1) + ' KB' : b + ' B';
const fmtMs = (us) => (us / 1000).toFixed(us < 10000 ? 2 : 1) + ' ms';
const fmtUptime = (s) => {
  const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600),
        m = Math.floor(s % 3600 / 60), sec = s % 60;
  return (d ? d + 'd ' : '') + [h, m, sec].map((v) => String(v).padStart(2, '0')).join(':');
};
function toast(msg) {
  const t = $('#toast'); if (!t) return;
  t.textContent = msg; t.classList.add('show');
  clearTimeout(toast.t); toast.t = setTimeout(() => t.classList.remove('show'), 3500);
}
async function post(url, body) {
  // X-Guru marks the request as coming from our own pages (see web_server.cpp).
  const r = await fetch(url, { method: 'POST', headers: { 'X-Guru': '1' }, body });
  const j = await r.json().catch(() => ({}));
  if (!r.ok || j.ok === false) throw new Error(j.error || r.status + ' ' + r.statusText);
  return j;
}
function fillKv(sel, rows) {
  const dl = $(sel); if (!dl) return;
  dl.replaceChildren(...rows.flatMap(([k, v]) => {
    const dt = document.createElement('dt'), dd = document.createElement('dd');
    dt.textContent = k; dd.textContent = v; return [dt, dd];
  }));
}
// Two-tap confirm for destructive buttons (no confirm() dialogs).
function armed(btn, label) {
  if (btn.classList.contains('armed')) return true;
  const orig = btn.textContent;
  btn.classList.add('armed'); btn.textContent = label || 'Tap again to confirm';
  setTimeout(() => { btn.classList.remove('armed'); btn.textContent = orig; }, 4000);
  return false;
}
function icon(cls) { const i = document.createElement('span'); i.className = 'ico ' + cls; i.setAttribute('aria-hidden', 'true'); return i; }
const bars = (rssi) => rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
function sigEl(rssi) {
  const s = document.createElement('span'); s.className = 'sig';
  for (let i = 1; i <= 4; i++) { const b = document.createElement('i'); if (i <= bars(rssi)) b.className = 'on'; s.append(b); }
  return s;
}

// ---------- theme (Light / Dark / System, stored per device) ----------
// The stored choice is applied before first paint by the inline script in each page's <head>.
const darkMq = matchMedia('(prefers-color-scheme: dark)');
const getTheme = () => { try { return localStorage.getItem('theme') || 'system'; } catch (_) { return 'system'; } };
function syncThemeColor() {
  // Browser bar matches the page background (design guide: theme-color = bg).
  const bg = getComputedStyle(document.documentElement).getPropertyValue('--bg').trim();
  document.querySelectorAll('meta[name=theme-color]').forEach((m) => { m.removeAttribute('media'); m.content = bg; });
}
function applyTheme(t) {
  try { t === 'system' ? localStorage.removeItem('theme') : localStorage.setItem('theme', t); } catch (_) {}
  if (t === 'light' || t === 'dark') document.documentElement.dataset.theme = t;
  else delete document.documentElement.dataset.theme;
  syncThemeColor();
  dispatchEvent(new Event('themechange'));
}
syncThemeColor();
darkMq.addEventListener('change', () => { syncThemeColor(); dispatchEvent(new Event('themechange')); });

// ---------- live status (all pages) ----------
let last = null;
function render(s) {
  last = s;
  const c = $('#conn');
  c.className = 'pill ' + (s.connected ? 'on' : s.apMode ? 'ap' : 'off');
  c.textContent = s.connected ? 'online' : s.apMode ? 'setup' : 'offline';
  renderPage[page]?.(s);
}
const renderPage = {
  home(s) {
    $('#hostname').textContent = s.hostname + '.local';
    $('#ipaddr').textContent = s.ip;
    $('#wifiSub').textContent = s.connected ? `${s.ssid} · ${s.rssi} dBm` : s.apMode ? 'Setup hotspot active' : 'Not connected';
    $('#fwSub').textContent = 'Firmware v' + s.fw;
    fillKv('#info', [
      ['Uptime', fmtUptime(s.uptime)],
      ['Free memory', fmtBytes(s.heapFree)],
      ['Signal', s.connected ? s.rssi + ' dBm' : '–'],
      ['Storage', `${fmtBytes(s.fsUsed)} / ${fmtBytes(s.fsTotal)}`],
      ['Chip', `${s.chip} rev ${s.chipRev}`],
      // CPU load is estimated from idle time (src/cpu_load.h); control tick is measured.
      ['CPU load (est.)', (s.cpuLoad || []).map((p, i) => `Core ${i}: ${p == null ? '–' : (+p).toFixed(0) + ' %'}`).join(' · ') || '–'],
      ['Control tick', s.ctrlTick ? `${fmtMs(s.ctrlTick.avgUs)} avg · ${fmtMs(s.ctrlTick.maxUs)} max` : '–'],
      ['Control tick worst', s.ctrlTick ? `${fmtMs(s.ctrlTick.peakUs)} of ${s.ctrlTick.periodMs} ms at ${fmtUptime(s.ctrlTick.peakAtS)}` : '–'],
    ]);
  },
  wifi(s) {
    fillKv('#wifiInfo', [
      ['Status', s.connected ? 'Connected' : s.apMode ? 'Setup hotspot' : 'Disconnected'],
      ['Network', s.ssid || '–'],
      ['Signal', s.connected ? s.rssi + ' dBm' : '–'],
      ['IP address', s.ip],
      ['MAC', s.mac],
    ]);
  },
  update(s) {
    fillKv('#fwInfo', [
      ['Firmware', 'v' + s.fw],
      ['Built', s.build],
      ['Running from', s.partition],
      ['Firmware size', fmtBytes(s.sketchSize)],
      ['Max firmware', fmtBytes(s.sketchFree)],
      ['Web files', `${fmtBytes(s.fsUsed)} / ${fmtBytes(s.fsTotal)}`],
    ]);
  },
};

// ---------- machine (live, pushed every 0.5 s) ----------
let profNames = ['Flat', 'Profile 1', 'Profile 2', 'Profile 3'];  // from /api/profiles (home page)
const STATE_LABEL = { IDLE: 'Idle', BREWING: 'Brewing', STEAM: 'Steam', HOT_WATER: 'Hot water',
                      FAULT: 'Fault', INHIBITED: 'Paused', TEST: 'Test' };
let onMachine = null;   // per-page machine handler (output test page, Settings PID terms)
function renderMachine(m) {
  onMachine?.(m);
  if (page !== 'home') return;
  graph.push(m);
  const st = $('#mState');
  st.textContent = STATE_LABEL[m.state] || m.state;
  st.className = 'state ' + m.state.toLowerCase();

  // Banner under the header: error for a fault, warning otherwise; always icon + title + text.
  let title = '', body = '', bad = false;
  if (m.fault) { title = 'Machine fault'; body = m.fault + ' — power-cycle the machine to clear.'; bad = true; }
  else if (m.inhibit) { title = 'Paused'; body = 'Heater and pump paused: ' + m.inhibit + '.'; }
  else if (m.state === 'TEST') { title = 'Output test running'; body = 'Heater, pump, valve and lights are under manual control from the Output test page.'; }
  else if (m.pumpTimedOut) { title = 'Pump stopped'; body = 'Run-time limit reached. Turn the Coffee switch off to reset.'; }
  else if (m.waitSwitchCycle) { title = 'Coffee switch already on'; body = 'Turn it off and on again to start the pump.'; }
  const a = $('#mAlert');
  a.hidden = !title;
  a.classList.toggle('bad', bad);
  a.querySelector('.ico').className = 'ico ' + (bad ? 'ico-error' : 'ico-warn');
  $('#mAlertT').textContent = title; $('#mAlertB').textContent = body;
  st.prepend(...(m.state === 'FAULT' ? [icon('ico-error sm')] : m.state === 'INHIBITED' || m.state === 'TEST' ? [icon('ico-warn sm')] : []));

  // "Ready" (boiler at temperature) is a real machine state: success color + icon + label.
  const ready = m.coffeeLight || m.steamLight;
  // Coffee mode: temp / setpoint are the water at the portafilter (thermocouple
  // minus the brew temp offset). Steam / hot water: the thermocouple itself.
  $('#mTempL').textContent = +m.tempOffset ? 'Brew water' : 'Boiler';
  $('#mTemp').textContent = m.temp == null ? '–' : (+m.temp).toFixed(1) + '°';
  const set = $('#mSet');
  set.classList.toggle('ok', !!ready);
  set.replaceChildren(...(ready ? [icon('ico-ok sm'), 'Ready · ' + (+m.setpoint).toFixed(1) + '°']
                                : ['target ' + (+m.setpoint).toFixed(1) + '°']));
  $('#mPress').textContent = m.pressure == null ? '–' : (+m.pressure).toFixed(1);
  $('#mPressT').textContent = m.pressureTarget ? 'target ' + (+m.pressureTarget).toFixed(1) + ' bar' : 'bar';
  $('#mShot').textContent = m.shotMs ? (m.shotMs / 1000).toFixed(1) : '–';

  const on = (b) => b ? 'On' : 'Off';
  fillKv('#mInfo', [
    ['Thermocouple', (m.boilerTemp == null ? '–' : (+m.boilerTemp).toFixed(1) + '°')
                     + ` · target ${(+m.boilerSetpoint).toFixed(1)}°`],
    ['Heater', `${(+m.heaterDuty).toFixed(0)} %`],
    ['Pump', `${m.pump} %`],
    ['Valve', m.valve ? 'Open' : 'Closed'],
    ['Switches', `Coffee ${on(m.coffeeSw)} · Steam ${on(m.steamSw)}`],
    ['Mains', `${(+m.mainsHz).toFixed(1)} Hz`],
    ['Profile', (profNames[m.profile] || '–') + (m.profileSteps ? ` · step ${m.profileStep} of ${m.profileSteps}` : '')],
  ]);
}

// ---------- machine graph (home page, Machine card) ----------
// Scrolls right to left: the right edge is "now". Left axis °C (fixed, from the
// graphTempMinC / graphTempMaxC settings), right axis bar (fixed, from the
// graphPressMinBar / graphPressMaxBar settings). Both axes are split into DIVS
// steps, so the gridlines are shared.
const graph = (() => {
  if (page !== 'home') return { push() {} };
  const cv = $('#mGraph'), ctx = cv.getContext('2d');
  const KEEP_S = 600, GAP_S = 4, DIVS = 6;
  let windowS = 60, tMin = 10, tMax = 160, pMin = 0, pMax = 12, pressAlways = true, data = [], colors = {}, w = 0, h = 0, dpr = 1, lastDraw = 0;

  const css = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
  const readColors = () => {
    colors = { temp: css('--chart-temp'), press: css('--chart-pressure'), grid: css('--border'), text: css('--text-secondary') };
  };
  readColors();
  addEventListener('themechange', readColors);

  // Setting canvas.width/height clears it, so only do it on a real size change, then redraw.
  const resize = () => {
    const nd = window.devicePixelRatio || 1, nw = cv.clientWidth, nh = cv.clientHeight;
    if (nd === dpr && nw === w && nh === h) return;
    dpr = nd; w = nw; h = nh;
    cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr);
    draw();
  };
  new ResizeObserver(resize).observe(cv);
  resize();

  fetch('/api/settings').then((r) => r.json())
    .then((j) => {
      const v = j.values;
      windowS = +v.graphWindowS || 60;
      if (+v.graphTempMaxC > +v.graphTempMinC) { tMin = +v.graphTempMinC; tMax = +v.graphTempMaxC; }
      if (+v.graphPressMaxBar > +v.graphPressMinBar) { pMin = +v.graphPressMinBar; pMax = +v.graphPressMaxBar; }
      pressAlways = v.graphPressAlways == null || +v.graphPressAlways >= 0.5;
      draw();
    }).catch(() => {});

  function push(m) {
    const t = performance.now() / 1000;
    data.push({
      t,
      temp: m.temp == null ? null : +m.temp,
      set: +m.setpoint,
      press: m.pressure == null ? null : +m.pressure,
      pset: m.pressureTarget ? +m.pressureTarget : null,   // only while brewing
      pressBrew: m.pressure != null && m.pressureTarget ? +m.pressure : null,  // pressure, only while brewing
    });
    while (data.length && data[0].t < t - KEEP_S) data.shift();
  }

  function draw() {
    const now = performance.now() / 1000, t0 = now - windowS;
    const L = 36, R = 28, T = 8, B = 18, pw = w - L - R, ph = h - T - B;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    if (pw <= 0 || ph <= 0) return;

    const ta = { lo: tMin, st: (tMax - tMin) / DIVS };
    const X = (t) => L + (t - t0) / windowS * pw;
    const YT = (v) => T + ph - (v - ta.lo) / (ta.st * DIVS) * ph;
    const YP = (v) => T + ph - (v - pMin) / (pMax - pMin) * ph;

    // horizontal grid + axis labels (°C left, bar right)
    ctx.font = '500 12px Inter, system-ui, sans-serif';
    ctx.lineWidth = 1;
    ctx.textBaseline = 'middle';
    for (let i = 0; i <= DIVS; i++) {
      const y = Math.round(T + ph - i / DIVS * ph) + 0.5;
      ctx.strokeStyle = colors.grid;
      ctx.beginPath(); ctx.moveTo(L, y); ctx.lineTo(L + pw, y); ctx.stroke();
      ctx.fillStyle = colors.temp; ctx.textAlign = 'right';
      ctx.fillText(+(ta.lo + i * ta.st).toFixed(1), L - 5, y);
      ctx.fillStyle = colors.press; ctx.textAlign = 'left';
      ctx.fillText(+(pMin + i * (pMax - pMin) / DIVS).toFixed(1), L + pw + 5, y);
    }
    // vertical time grid, labelled in seconds ago
    // at most 6 divisions, and labels at least 44 px apart so they never collide on narrow phones
    const step = [5, 10, 15, 20, 30, 60, 120].find((s) => windowS / s <= 6 && pw * s / windowS >= 44) || 120;
    ctx.fillStyle = colors.text; ctx.textAlign = 'center'; ctx.textBaseline = 'top';
    for (let s = 0; s <= windowS; s += step) {
      const x = Math.round(L + pw - s / windowS * pw) + 0.5;
      ctx.strokeStyle = colors.grid;
      ctx.beginPath(); ctx.moveTo(x, T); ctx.lineTo(x, T + ph); ctx.stroke();
      ctx.fillText(s ? `-${s}s` : 'now', Math.min(Math.max(x, L + 12), L + pw - 12), T + ph + 4);
    }

    // series, clipped to the plot area; gaps where data is missing
    ctx.save();
    ctx.beginPath(); ctx.rect(L, T, pw, ph); ctx.clip();
    const line = (key, Y, color, dash) => {
      ctx.strokeStyle = color; ctx.lineWidth = 2; ctx.setLineDash(dash); ctx.lineJoin = 'round';
      ctx.beginPath();
      let pen = false, prevT = -Infinity;
      for (const d of data) {
        const v = d[key];
        if (v == null || d.t - prevT > GAP_S) pen = false;
        prevT = d.t;
        if (v == null || d.t < t0 - GAP_S) continue;
        const x = X(d.t), y = Y(v);
        pen ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
        pen = true;
      }
      ctx.stroke();
    };
    line('set', YT, colors.temp, [6, 4]);
    line('pset', YP, colors.press, [6, 4]);
    line('temp', YT, colors.temp, []);
    line(pressAlways ? 'press' : 'pressBrew', YP, colors.press, []);
    ctx.restore();
    ctx.setLineDash([]);
  }

  // Redraw ~30 fps for smooth scrolling (requestAnimationFrame pauses in background tabs).
  const frame = (ts) => {
    if (ts - lastDraw >= 33) { lastDraw = ts; draw(); }
    requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
  return { push };
})();

let pollTimer;
const pollOnce = () => {
  fetch('/api/status').then((r) => r.json()).then(render).catch(() => {});
  if (page === 'home' || page === 'test' || page === 'settings') fetch('/api/machine').then((r) => r.json()).then(renderMachine).catch(() => {});
};
function connectWs() {
  const ws = new WebSocket(`ws://${location.host}/ws`);
  ws.onmessage = (e) => {
    try {
      const j = JSON.parse(e.data);
      j.type === 'machine' ? renderMachine(j) : render(j);
    } catch (_) {}
  };
  ws.onopen = () => clearInterval(pollTimer);
  ws.onclose = () => {
    $('#conn').className = 'pill off'; $('#conn').textContent = 'offline';
    clearInterval(pollTimer);   // poll while the socket is retrying
    pollTimer = setInterval(pollOnce, 3000);
    setTimeout(connectWs, 3000);
  };
}
connectWs();

// ---------- Wi-Fi page ----------
if (page === 'wifi') {
  const scanBtn = $('#scanBtn');
  async function scan() {
    scanBtn.disabled = true; scanBtn.textContent = 'Scanning…';
    let list = [];
    for (let i = 0; i < 10 && !list.length; i++) {   // scan runs async on the device
      list = await fetch('/api/wifi/scan').then((r) => r.json()).catch(() => []);
      if (!list.length) await new Promise((r) => setTimeout(r, 1000));
    }
    showNetworks(list);
    scanBtn.disabled = false; scanBtn.textContent = 'Scan';
  }
  function showNetworks(list) {
    const best = new Map();
    for (const n of list) if (n.ssid && (!best.has(n.ssid) || best.get(n.ssid).rssi < n.rssi)) best.set(n.ssid, n);
    const ul = $('#networks'); ul.replaceChildren();
    if (!best.size) { ul.innerHTML = '<li class="muted">No networks found</li>'; return; }
    for (const n of [...best.values()].sort((a, b) => b.rssi - a.rssi)) {
      const li = document.createElement('li'); li.className = 'net';
      const name = document.createElement('span'); name.className = 'name'; name.textContent = n.ssid;
      const lock = document.createElement('span'); lock.className = 'lock'; lock.textContent = n.secure ? '🔒' : '';
      li.append(name, lock, sigEl(n.rssi));
      li.onclick = () => {
        $('#ssidIn').value = n.ssid;
        $('#wifiForm').scrollIntoView({ behavior: 'smooth', block: 'center' });
        $('#passIn').focus({ preventScroll: true });
      };
      ul.append(li);
    }
  }
  scanBtn.onclick = scan;
  scan();

  $('#showPass').onchange = (e) => { $('#passIn').type = e.target.checked ? 'text' : 'password'; };
  $('#wifiForm').onsubmit = async (e) => {
    e.preventDefault();
    try {
      await post('/api/wifi', new URLSearchParams(new FormData(e.target)));
      toast('Saved. Rebooting – reconnect your phone to that network.');
    } catch (err) { toast('Error: ' + err.message); }
  };
  $('#forgetBtn').onclick = async (e) => {
    if (!armed(e.target)) return;
    try { await post('/api/wifi/forget'); toast('Forgotten. Rebooting into setup hotspot…'); }
    catch (err) { toast('Error: ' + err.message); }
  };
}

// ---------- Update page ----------
if (page === 'update') {
  const form = $('#otaForm'), fileLbl = $('#fileName').parentElement;
  const hints = {
    firmware: 'From .pio/build/esp32-serial/firmware.bin',
    fs: 'From .pio/build/esp32-serial/littlefs.bin (pio run -t buildfs)',
  };
  const setHint = () => { $('#hint').textContent = hints[form.elements.target.value]; };
  form.querySelectorAll('[name=target]').forEach((r) => r.onchange = setHint);
  setHint();
  form.file.onchange = () => {
    const f = form.file.files[0];
    $('#fileName').textContent = f ? `${f.name} (${fmtBytes(f.size)})` : 'Choose .bin file…';
    fileLbl.classList.toggle('has', !!f);
  };

  form.onsubmit = (e) => {
    e.preventDefault();
    const file = form.file.files[0]; if (!file) return;
    if (form.elements.target.value === 'firmware' && last && file.size > last.sketchFree) {
      $('#otaMsg').textContent = `File too large (${fmtBytes(file.size)} > ${fmtBytes(last.sketchFree)})`;
      return;
    }
    const btn = form.querySelector('button'), bar = $('#otaBar'), msg = $('#otaMsg');
    const fd = new FormData(); fd.append('file', file, file.name);
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/update?target=' + form.elements.target.value);
    xhr.setRequestHeader('X-Guru', '1');
    xhr.upload.onprogress = (ev) => {
      if (!ev.lengthComputable) return;
      const p = Math.round(100 * ev.loaded / ev.total);
      bar.style.width = p + '%';
      msg.textContent = p < 100 ? `Uploading… ${p}%` : 'Writing to flash…';
    };
    xhr.onload = () => {
      let j = {}; try { j = JSON.parse(xhr.responseText); } catch (_) {}
      if (xhr.status === 200 && j.ok) {
        msg.textContent = 'Update successful – rebooting…';
        setTimeout(() => location.href = '/', 8000);
      } else {
        msg.textContent = 'Update failed: ' + (j.error || xhr.status + ' ' + xhr.statusText);
        btn.disabled = false;
      }
    };
    xhr.onerror = () => { msg.textContent = 'Upload error – connection lost'; btn.disabled = false; };
    btn.disabled = true; bar.style.width = '0';
    xhr.send(fd);
  };

  $('#rebootBtn').onclick = async (e) => {
    if (!armed(e.target)) return;
    try { await post('/api/reboot'); toast('Rebooting…'); setTimeout(() => location.href = '/', 6000); }
    catch (err) { toast('Error: ' + err.message); }
  };
}

// ---------- Dashboard: IO tile subtitle ----------
if (page === 'home') {
  // Pressure profile picker: saved on the device, locked while a shot is brewing.
  const seg = $('#profSeg'), note = $('#profNote');
  let selected = 0, busy = false;
  const check = (i) => { const r = seg.querySelector(`input[value="${i}"]`); if (r) r.checked = true; };
  const showProfiles = (j) => {
    profNames = ['Flat', ...j.profiles.map((p) => p.name)];
    seg.querySelectorAll('span').forEach((s, i) => { s.textContent = profNames[i]; s.title = profNames[i]; });
    selected = j.selected;
    check(selected);
  };
  fetch('/api/profiles').then((r) => r.json()).then(showProfiles).catch(() => {});
  seg.onchange = async (e) => {
    const v = +e.target.value;
    busy = true;
    try {
      showProfiles(await post('/api/profiles', new URLSearchParams({ action: 'select', selected: v })));
      toast(`${profNames[v]} selected`);
    } catch (err) { check(selected); toast('Error: ' + err.message); }
    busy = false;
  };
  onMachine = (m) => {
    const brewing = m.state === 'BREWING';
    seg.querySelectorAll('input').forEach((i) => { i.disabled = brewing; });
    note.hidden = !brewing;  // explains the disabled buttons
    // follow a change made on another device (not mid-shot: m.profile is then the running one)
    if (!brewing && !busy && m.profile != null && m.profile !== selected) { selected = m.profile; check(selected); }
  };

  fetch('/api/io').then((r) => r.json()).then((j) => {
    const used = j.pins.filter((p) => p.type !== 'Unused').length;
    $('#ioSub').textContent = `${used} of ${j.pins.length} pins in use`;
  }).catch(() => {});
}

// ---------- IO Status page ----------
if (page === 'io') {
  const ul = $('#pins');
  const open = new Set();          // GPIOs whose notes are expanded
  const adcUl = $('#adc'), adcHead = $('#adcHead');
  let pins = [], adc = [], filter = 'all';
  const matches = (p, f) => f === 'all' || (f === 'used' ? p.type !== 'Unused' : p.type === f);

  const el = (tag, cls, text) => {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text != null) e.textContent = text;
    return e;
  };

  function stateEl(p) {
    const st = el('div', 'st');
    if (p.mv != null) {
      const v = el('div', 'av', (p.mv / 1000).toFixed(2) + ' V');
      if (p.raw != null) v.append(el('small', null, 'raw ' + p.raw));
      st.append(v);
    } else if (p.level != null) {
      st.append(el('span', 'lv ' + (p.level ? 'hi' : 'lo'), p.level ? 'HIGH' : 'LOW'));
    } else {
      st.append(el('span', 'lv na', '–'));
    }
    return st;
  }

  // ADS1115 input: used inputs show engineering units with the raw reading
  // underneath; unused inputs show only the raw reading (pin voltage + code).
  function adcStateEl(a) {
    const st = el('div', 'st');
    if (a.raw == null) { st.append(el('span', 'lv na', '–')); return st; }
    const v = (a.mv / 1000).toFixed(3) + ' V';
    if (a.value != null) {
      const av = el('div', 'av', a.value.toFixed(2) + ' ' + a.unit);
      av.append(el('small', null, `${v} · raw ${a.raw}`));
      st.append(av);
    } else {
      const av = el('div', 'av', v);
      av.append(el('small', null, 'raw ' + a.raw));
      st.append(av);
    }
    return st;
  }

  // One list row. key: open/closed memory; label + num: the left badge.
  function rowEl(p, key, label, num, metaItems, state, macro) {
    const li = el('li'); if (open.has(key)) li.classList.add('open');
    const row = el('div', 'pin' + (p.type === 'Unused' ? ' unused' : ''));
    const gp = el('div', 'gp'); gp.append(el('small', null, label), document.createTextNode(num));
    const pn = el('div', 'pn');
    pn.append(el('div', 'nm', p.name));
    const meta = el('div', 'meta');
    meta.append(el('span', 'ty ' + p.type, p.type === 'Communications' ? 'Comms' : p.type));
    metaItems.forEach((t) => meta.append(el('span', null, t)));
    if (p.note) { const n = el('span', 'pnote'); n.append(icon('ico-warn sm'), p.note); meta.append(n); }
    pn.append(meta);
    row.append(gp, pn, state);
    const notes = el('div', 'pnotes');
    notes.append(el('div', null, p.notes || 'No notes'));
    const mc = el('div'); mc.append(macro[0], el('code', null, macro[1])); notes.append(mc);
    li.append(row, notes);
    row.onclick = () => { open.has(key) ? open.delete(key) : open.add(key); li.classList.toggle('open'); };
    return li;
  }

  function draw() {
    document.querySelectorAll('#filters .chip').forEach((c) => {
      c.querySelector('b').textContent = pins.filter((p) => matches(p, c.dataset.f)).length
        + adc.filter((a) => matches(a, c.dataset.f)).length;
    });
    const shown = pins.filter((p) => matches(p, filter));
    const shownAdc = adc.filter((a) => matches(a, filter));
    ul.replaceChildren(...(shown.length ? shown.map((p) => rowEl(p, p.gpio, 'GPIO', p.gpio,
      [p.mode].concat(p.pull ? ['pull-' + p.pull] : []), stateEl(p), ['Macro: ', p.macro]))
      : [el('li', 'muted', 'No pins in this group')]));
    adcHead.hidden = adcUl.hidden = !shownAdc.length;
    adcUl.replaceChildren(...shownAdc.map((a) => rowEl(a, 'a' + a.ch, 'AIN', a.ch,
      [a.used ? 'In use' : 'Not used'], adcStateEl(a), ['Input: ', 'ADS1115 AIN' + a.ch])));
  }

  document.querySelectorAll('#filters .chip').forEach((c) => c.onclick = () => {
    document.querySelectorAll('#filters .chip').forEach((x) => x.classList.toggle('active', x === c));
    filter = c.dataset.f; draw();
  });

  let timer;
  async function poll() {
    clearTimeout(timer);
    try {
      const j = await fetch('/api/io').then((r) => r.json());
      pins = j.pins;
      adc = (j.adc || []).map((a) => ({ ...a, type: a.used ? 'Analog' : 'Unused' }));
      draw();
    } catch (_) { /* keep last values; connection pill shows offline */ }
    if (!document.hidden) timer = setTimeout(poll, 1000);
  }
  document.addEventListener('visibilitychange', () => { if (!document.hidden) poll(); });
  poll();
}

// ---------- Output test page (admin; manual control of the loads) ----------
// The page owns a session from /api/test start, re-sends the full command every
// second as the keep-alive (the machine ends the test after 5 s of silence),
// and resets to "all off" whenever the test ends for any reason.
if (page === 'test') {
  const outs = ['heater', 'pump', 'valve', 'coffeeLight', 'steamLight'];
  const pctInp = $('#pumpPct');
  let session = 0, timer = null, endMsg = '';
  const radios = (n) => document.querySelectorAll(`input[name=${n}]`);
  const segVal = (n) => document.querySelector(`input[name=${n}]:checked`).value;
  const pct = () => { const v = Math.round(+pctInp.value); return Number.isFinite(v) ? Math.min(100, Math.max(0, v)) : 100; };
  function body(action) {
    const b = new URLSearchParams({ action });
    if (action === 'update') {
      b.set('session', session);
      outs.forEach((n) => b.set(n, segVal(n)));
      b.set('pumpPct', pct());
    }
    return b;
  }
  function setControls(on) {
    outs.forEach((n) => radios(n).forEach((i) => { i.disabled = !on; }));
    pctInp.disabled = !on;
    $('#startBtn').hidden = on; $('#stopBtn').hidden = !on;
  }
  function ended(msg) {
    clearInterval(timer); timer = null; session = 0;
    outs.forEach((n) => { radios(n)[0].checked = true; });   // first option = Off / Closed
    setControls(false);
    endMsg = msg || '';
  }
  async function send() {
    if (!session) return;
    try { await post('/api/test', body('update')); } catch (e) { ended(e.message); }
  }
  $('#startBtn').onclick = async () => {
    try {
      const j = await post('/api/test', body('start'));
      ended(); session = j.session; setControls(true);
      await send();
      timer = setInterval(send, 1000);
    } catch (e) { endMsg = e.message; toast(e.message); }
  };
  $('#stopBtn').onclick = () => { ended(); post('/api/test', body('stop')).catch((e) => toast(e.message)); };
  outs.forEach((n) => radios(n).forEach((i) => { i.onchange = send; }));
  pctInp.onchange = () => { pctInp.value = pct(); send(); };
  // Leaving the page stops the test now rather than after the 5 s timeout.
  addEventListener('pagehide', () => {
    if (session) fetch('/api/test', { method: 'POST', keepalive: true, headers: { 'X-Guru': '1' }, body: body('stop') });
  });
  setControls(false);

  const onOff = (b) => b ? 'On' : 'Off';
  function live(id, text, warn) {
    const el = $(id);
    el.className = warn ? 'warn' : '';
    el.replaceChildren(...(warn ? [icon('ico-warn sm'), text] : ['Now ' + text]));
  }
  onMachine = (m) => {
    const st = $('#tState');
    st.textContent = STATE_LABEL[m.state] || m.state;
    st.className = 'state ' + m.state.toLowerCase();
    if (m.state === 'FAULT') st.prepend(icon('ico-error sm'));
    else if (m.state === 'TEST' || m.state === 'INHIBITED') st.prepend(icon('ico-warn sm'));

    // Banner: fault (error) > test running (warning) > why this page's test ended (warning).
    let title = '', text = '', bad = false;
    if (m.fault) { title = 'Machine fault'; text = m.fault + ' — power-cycle the machine to clear.'; bad = true; }
    else if (m.state === 'TEST') { title = 'Output test running'; text = 'Outputs follow the controls below.'; }
    else if (endMsg && endMsg !== 'Stopped') { title = 'Test ended'; text = endMsg + '.'; }
    const a = $('#tAlert');
    a.hidden = !title; a.classList.toggle('bad', bad);
    a.querySelector('.ico').className = 'ico ' + (bad ? 'ico-error' : 'ico-warn');
    $('#tAlertT').textContent = title; $('#tAlertB').textContent = text;

    // Live output states (what the machine is actually driving).
    const test = m.state === 'TEST';
    if (test && m.testHeaterCapped && segVal('heater') === '1')
      live('#aHeater', m.boilerTemp == null ? 'Held off: no temperature reading' : 'Held off above 150 °C', true);
    else live('#aHeater', onOff(m.heater));
    if (test && m.testPumpTimedOut) live('#aPump', 'Stopped after 120 s: switch it off and on', true);
    else live('#aPump', m.pump ? m.pump + ' %' : 'Off');
    live('#aValve', m.valve ? 'Open' : 'Closed');
    live('#aCoffeeLight', onOff(m.coffeeLight));
    live('#aSteamLight', onOff(m.steamLight));

    fillKv('#tInputs', [
      ['Coffee switch', onOff(m.coffeeSw)],
      ['Steam switch', onOff(m.steamSw)],
      ['Thermocouple', m.boilerTemp == null ? 'No reading' : (+m.boilerTemp).toFixed(1) + ' °C'],
      ['Pressure', m.pressure == null ? 'Out of range' : (+m.pressure).toFixed(2) + ' bar'],
      ['Mains (zero-cross)', (+m.mainsHz).toFixed(1) + ' Hz'],
    ]);
  };
}

// ---------- Settings page ----------
if (page === 'settings') {
  const form = $('#setForm');
  let saved = null;  // values last loaded from / saved to the machine (what Export writes)
  function fill(j) {
    saved = j.values;
    for (const [k, v] of Object.entries(j.values)) {
      const inp = form.elements[k]; if (!inp) continue;
      if (inp.type === 'checkbox') { inp.checked = v >= 0.5; continue; }  // stored as 0 / 1
      inp.value = +v.toFixed(3);
      const [lo, hi] = j.limits[k] || [];
      if (lo != null) { inp.min = lo; inp.max = hi; }
      inp.title = `Default ${j.defaults[k]}` + (lo != null ? ` · range ${lo}–${hi}` : '');
    }
  }
  fetch('/api/settings').then((r) => r.json()).then(fill).catch(() => toast('Could not load settings'));

  form.onsubmit = async (e) => {
    e.preventDefault();
    const body = new URLSearchParams(new FormData(form));
    for (const c of form.querySelectorAll('input[type=checkbox][name]')) body.set(c.name, c.checked ? '1' : '0');
    try { fill(await post('/api/settings', body)); toast('Saved'); }
    catch (err) { toast('Error: ' + err.message); }
  };
  $('#resetBtn').onclick = async (e) => {
    if (!armed(e.target)) return;
    try { fill(await post('/api/settings/reset')); toast('Defaults restored'); }
    catch (err) { toast('Error: ' + err.message); }
  };

  // Import / export: a JSON file {"app","type","version","settings":{key: number}} of the
  // form's settings. Export writes the saved values; Import only fills the form (Save applies,
  // and the firmware validates as usual). Keys that aren't form fields are ignored.
  $('#exportBtn').onclick = () => {
    if (!saved) { toast('Settings not loaded yet'); return; }
    const settings = {};
    for (const [k, v] of Object.entries(saved)) if (form.elements[k]) settings[k] = +(+v).toPrecision(6);
    const file = { app: 'Gaggia Guru', type: 'settings', version: 1, exported: new Date().toISOString(), settings };
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([JSON.stringify(file, null, 2) + '\n'], { type: 'application/json' }));
    a.download = `gaggia-guru-settings-${new Date().toISOString().slice(0, 10)}.json`;
    document.body.append(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  };
  const importFile = $('#importFile');
  $('#importBtn').onclick = () => { importFile.value = ''; importFile.click(); };
  importFile.onchange = async () => {
    const f = importFile.files[0]; if (!f) return;
    let obj;
    try { obj = JSON.parse(await f.text()); } catch { toast('Not a valid JSON file'); return; }
    const src = obj && typeof obj.settings === 'object' ? obj.settings : obj;
    if (!src || typeof src !== 'object' || Array.isArray(src)) { toast('No settings in this file'); return; }
    let n = 0;
    for (const [k, v] of Object.entries(src)) {
      const inp = form.elements[k];
      if (!inp || typeof v !== 'number' && typeof v !== 'boolean') continue;
      if (inp.type === 'checkbox') inp.checked = +v >= 0.5;
      else inp.value = +(+v).toFixed(3);
      ++n;
    }
    if (!n) { toast('No settings in this file'); return; }
    form.reportValidity();  // flags any value outside its range
    toast(`Imported ${n} setting${n === 1 ? '' : 's'}. Tap Save to apply.`);
  };

  // Live PID terms (% of output) under each gain; dashes while that PID isn't running.
  const f1 = (v) => (+v).toFixed(1);
  // Heater FF: only the one for the current mode is live (Steam FF in steam / hot water).
  onMachine = (m) => {
    const steam = m.state === 'STEAM' || m.state === 'HOT_WATER';
    for (const el of document.querySelectorAll('.pidterm')) {
      const mode = el.dataset.mode;
      const t = (!mode || (mode === 'steam') === steam) ? m[el.dataset.pid] : null;
      el.textContent = `${el.dataset.term.toUpperCase()}: ${t ? f1(t[el.dataset.term]) + ' %' : '–'}`;
    }
    for (const el of document.querySelectorAll('.pidout')) {
      const t = m[el.dataset.pid];
      el.textContent = t ? `Output: ${f1(t.out)} % (FF ${f1(t.ff)} + P ${f1(t.p)} + I ${f1(t.i)} + D ${f1(t.d)})`
                         : 'Output: –';
    }
  };

  // Pressure profile buttons: label with the profile's name, open its editor.
  const profBtns = $('#profBtns');
  fetch('/api/profiles').then((r) => r.json()).then((j) => {
    profBtns.querySelectorAll('button').forEach((b, i) => { b.textContent = j.profiles[i]?.name ?? b.textContent; });
  }).catch(() => {});
  profBtns.onclick = (e) => {
    const b = e.target.closest('button[data-id]');
    if (b) location.href = 'profile.html?id=' + b.dataset.id;
  };

  const seg = $('#themeSeg');
  seg.querySelector(`[value=${getTheme()}]`).checked = true;
  seg.onchange = (e) => applyTheme(e.target.value);
}

// ---------- pressure profile editor ----------
if (page === 'profile') {
  const id = +new URLSearchParams(location.search).get('id');
  const form = $('#profForm'), list = $('#pSteps'), addBtn = $('#addStep'), nameInp = $('#pName');
  let lim = { steps: 8, name: 20, barMax: 11, timeMax: 120, reachedBar: 0.2 };
  let prof = null, saved = null, dirty = false;  // saved = profile as stored on the machine (Export)
  const f1 = (v) => +(+v).toFixed(1);
  const newStep = () => ({ endBar: 6, startBar: 2, timeS: 0, ramp: false, endAtBar: false, endAtTime: false });

  const el = (tag, attrs = {}, kids = []) => {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs)) {
      if (k === 'text') e.textContent = v; else if (k in e && k !== 'list') e[k] = v; else e.setAttribute(k, v);
    }
    e.append(...kids);
    return e;
  };
  const num = (id, value, min, max, step) =>
    el('input', { type: 'number', id, value, min, max, step, inputMode: 'decimal' });

  // Plain-language description of what one step does.
  function summary(s, last) {
    const what = s.ramp ? `Jumps to ${f1(s.startBar)} bar and ramps to ${f1(s.endBar)} bar over ${f1(s.timeS)} s`
                        : `Holds ${f1(s.endBar)} bar`;
    const ends = [s.endAtBar && `it reaches ${f1(s.endBar)} bar`, s.endAtTime && `${f1(s.timeS)} s have passed`].filter(Boolean);
    if (!ends.length) return `${what} until the shot ends.` + (last ? '' : ' Later steps never run.');
    return `${what}, until ${ends.join(' or ')}${ends.length > 1 ? ', whichever is first' : ''}.`
         + (last ? ` Then holds ${f1(s.endBar)} bar until the shot ends.` : '');
  }

  function renderSteps() {
    list.replaceChildren(...prof.steps.map((s, i) => {
      const last = i === prof.steps.length - 1;
      const start = num(`s${i}start`, s.startBar, 0, lim.barMax, 0.1);
      const end = num(`s${i}end`, s.endBar, 0, lim.barMax, 0.1);
      const time = num(`s${i}time`, s.timeS, 0, lim.timeMax, 0.5);
      const ramp = el('input', { type: 'checkbox', id: `s${i}ramp`, checked: s.ramp });
      const atBar = el('input', { type: 'checkbox', id: `s${i}atBar`, checked: s.endAtBar });
      const atTime = el('input', { type: 'checkbox', id: `s${i}atTime`, checked: s.endAtTime });
      const sum = el('p', { className: 'psum' });
      const remove = el('button', { type: 'button', className: 'small', text: 'Remove', disabled: prof.steps.length < 2 });
      const sync = () => {
        start.disabled = !s.ramp;
        time.disabled = !(s.ramp || s.endAtTime);
        sum.textContent = summary(s, last);
      };
      const bindNum = (inp, key) => { inp.oninput = () => { s[key] = inp.value === '' ? NaN : +inp.value; dirty = true; sync(); }; };
      bindNum(start, 'startBar'); bindNum(end, 'endBar'); bindNum(time, 'timeS');
      const bindChk = (inp, key) => { inp.onchange = () => { s[key] = inp.checked; dirty = true; sync(); }; };
      bindChk(ramp, 'ramp'); bindChk(atBar, 'endAtBar'); bindChk(atTime, 'endAtTime');
      remove.onclick = () => { prof.steps.splice(i, 1); dirty = true; renderSteps(); };
      sync();
      const field = (label, inp) => el('label', { className: 'field' }, [el('span', { text: label }), inp]);
      return el('div', { className: 'pstep' }, [
        el('div', { className: 'pstep-head' }, [el('h3', { text: `Step ${i + 1}` }), remove]),
        el('label', { className: 'check' }, [ramp, ' Start Bar (jump to it, then ramp to End Bar over the Time)']),
        el('div', { className: 'row3' }, [field('Start Bar', start), field('End Bar', end), field('Time (s)', time)]),
        el('div', { className: 'pends', role: 'group', 'aria-label': `Step ${i + 1} ends` }, [
          el('span', { text: 'Step ends' }),
          el('label', { className: 'check' }, [atBar, ' At End Bar']),
          el('label', { className: 'check' }, [atTime, ' At time']),
        ]),
        sum,
      ]);
    }));
    addBtn.disabled = prof.steps.length >= lim.steps;
    addBtn.textContent = prof.steps.length >= lim.steps ? `Add step (${lim.steps} at most)` : 'Add step';
  }

  function show(j) {
    lim = j.limits || lim;
    const p = j.profiles[id - 1];
    saved = p;
    prof = { name: p.name, steps: p.steps.map((s) => ({ ...s })) };
    nameInp.value = prof.name;
    $('#pTitle').textContent = prof.name;
    document.title = `${prof.name} · Gaggia Guru`;
    dirty = false;
    renderSteps();
  }

  // Same rules as the firmware (pressure_profile.cpp); returns [message, field id] or null.
  function check() {
    const name = nameInp.value.trim();
    if (!name) return ['Give the profile a name', 'pName'];
    if (new TextEncoder().encode(name).length > lim.name) return [`Name is too long (${lim.name} characters at most)`, 'pName'];
    const bar = (v) => Number.isFinite(v) && v >= 0 && v <= lim.barMax;
    for (const [i, s] of prof.steps.entries()) {
      const n = i + 1;
      if (s.ramp && !bar(s.startBar)) return [`Step ${n}: Start Bar must be 0 to ${lim.barMax} bar`, `s${i}start`];
      if (!bar(s.endBar)) return [`Step ${n}: End Bar must be 0 to ${lim.barMax} bar`, `s${i}end`];
      if ((s.ramp || s.endAtTime) && !(s.timeS >= 0.1 && s.timeS <= lim.timeMax))
        return [`Step ${n}: Time must be 0.1 to ${lim.timeMax} s for a ramp or "At time"`, `s${i}time`];
    }
    return null;
  }

  if (!(id >= 1 && id <= 3)) {
    toast('Unknown profile'); form.hidden = true;
  } else {
    fetch('/api/profiles').then((r) => r.json()).then(show).catch(() => toast('Could not load the profile'));
  }
  nameInp.oninput = () => { dirty = true; };
  addBtn.onclick = () => {
    const prev = prof.steps[prof.steps.length - 1];
    prof.steps.push({ ...newStep(), endBar: prev ? prev.endBar : 6 });
    dirty = true;
    renderSteps();
    $(`#s${prof.steps.length - 1}end`)?.focus();
  };
  form.onsubmit = async (e) => {
    e.preventDefault();
    const bad = check();
    if (bad) { toast(bad[0]); $('#' + bad[1])?.focus(); return; }
    const body = {
      name: nameInp.value.trim(),
      steps: prof.steps.map((s) => ({ endBar: s.endBar, startBar: s.ramp ? s.startBar : s.endBar,
                                      timeS: (s.ramp || s.endAtTime) ? s.timeS : 0,
                                      ramp: s.ramp, endAtBar: s.endAtBar, endAtTime: s.endAtTime })),
    };
    try {
      show(await post('/api/profiles', new URLSearchParams({ action: 'save', id, profile: JSON.stringify(body) })));
      toast('Saved');
    } catch (err) { toast('Error: ' + err.message); }
  };
  $('#pReset').onclick = async (e) => {
    if (!armed(e.target)) return;
    try { show(await post('/api/profiles', new URLSearchParams({ action: 'reset', id }))); toast('Profile reset'); }
    catch (err) { toast('Error: ' + err.message); }
  };
  addEventListener('beforeunload', (e) => { if (dirty) e.preventDefault(); });

  // Import / export: a JSON file {"app","type":"profile","version","profile":{name, steps}}.
  // Export writes the saved profile; Import only fills the editor (Save checks and applies).
  $('#pExport').onclick = () => {
    if (!saved) { toast('Profile not loaded yet'); return; }
    const r = (v) => +(+v).toPrecision(6);
    const profile = { name: saved.name, steps: saved.steps.map((s) => ({
      endBar: r(s.endBar), startBar: r(s.startBar), timeS: r(s.timeS),
      ramp: !!s.ramp, endAtBar: !!s.endAtBar, endAtTime: !!s.endAtTime })) };
    const file = { app: 'Gaggia Guru', type: 'profile', version: 1, exported: new Date().toISOString(), profile };
    const slug = saved.name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || `profile-${id}`;
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([JSON.stringify(file, null, 2) + '\n'], { type: 'application/json' }));
    a.download = `gaggia-guru-profile-${slug}.json`;
    document.body.append(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  };
  const importFile = $('#pImportFile');
  $('#pImport').onclick = () => { if (!prof) return; importFile.value = ''; importFile.click(); };
  importFile.onchange = async () => {
    const f = importFile.files[0]; if (!f) return;
    let obj;
    try { obj = JSON.parse(await f.text()); } catch { toast('Not a valid JSON file'); return; }
    const p = obj && typeof obj.profile === 'object' ? obj.profile : obj;
    if (!p || !Array.isArray(p.steps)) { toast('No pressure profile in this file'); return; }
    if (p.steps.length < 1 || p.steps.length > lim.steps) { toast(`A profile needs 1 to ${lim.steps} steps`); return; }
    const n = (v) => (typeof v === 'number' ? v : NaN);
    prof.steps = p.steps.map((s) => ({ ...newStep(), ...(s && typeof s === 'object' ? {
      endBar: n(s.endBar), startBar: s.startBar == null ? 0 : n(s.startBar), timeS: s.timeS == null ? 0 : n(s.timeS),
      ramp: !!s.ramp, endAtBar: !!s.endAtBar, endAtTime: !!s.endAtTime } : { endBar: NaN }) }));
    if (typeof p.name === 'string') nameInp.value = p.name;
    dirty = true;
    renderSteps();
    const bad = check();  // show the first problem now rather than on Save
    if (bad) { toast('Imported, but ' + bad[0].charAt(0).toLowerCase() + bad[0].slice(1)); $('#' + bad[1])?.focus(); }
    else toast('Imported. Tap Save to apply.');
  };
}
