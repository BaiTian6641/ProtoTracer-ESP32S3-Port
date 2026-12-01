
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');

const src = fs.readFileSync('web-app/js/app.js', 'utf8');
function extract(name) {
  const re = new RegExp('function ' + name + '\\([\\s\\S]*?\\r?\\n  \\}', 'm');
  const m = src.match(re);
  if (!m) throw new Error('not found: ' + name);
  return m[0];
}
eval(extract('norm360'));
eval(extract('angularDistDeg'));
eval(extract('rgbToHueDeg'));
eval(extract('rgbToHsl'));
eval(extract('hslToRgb'));
eval(extract('quantizeFwHueShift'));
eval(extract('fwHueShiftRgb'));
eval(extract('computeHueShiftForTarget'));
eval(extract('targetHueFromShift'));

let fails = 0;
function approx(a, b, eps, label) {
  const ok = Math.abs(a - b) <= eps;
  if (!ok) { fails++; console.log('FAIL', label, 'got', a, 'want', b); }
  else console.log('ok  ', label, '=', a);
}
function check(cond, label) {
  if (!cond) { fails++; console.log('FAIL', label); }
  else console.log('ok  ', label);
}

approx(rgbToHueDeg(255, 0, 0), 0, 0.01, 'hue red');
approx(rgbToHueDeg(0, 255, 0), 120, 0.01, 'hue green');
approx(rgbToHueDeg(0, 0, 255), 240, 0.01, 'hue blue');
approx(rgbToHueDeg(25, 125, 235), 211.43, 0.5, 'hue fw-default');
approx(rgbToHueDeg(128, 128, 128), 0, 0.01, 'hue gray');
approx(norm360(-30), 330, 0.001, 'norm -30');
approx(norm360(390), 30, 0.001, 'norm 390');
approx(angularDistDeg(359, 1), 2, 0.001, 'angularDist wrap');

// Firmware-default base color: user picks red (target 0) -> solved shift lands at 0.0 deg on real FW
const defaultBase = { r: 25, g: 125, b: 235, hue: rgbToHueDeg(25, 125, 235) };
const redShift = computeHueShiftForTarget(defaultBase, 0);
check(Number.isInteger(redShift * 8), 'red shift is exact 1/8 deg multiple (' + redShift + ')');
const redOut = fwHueShiftRgb(defaultBase.r, defaultBase.g, defaultBase.b, quantizeFwHueShift(redShift));
approx(angularDistDeg(rgbToHueDeg(redOut.r, redOut.g, redOut.b), 0), 0, 0.5, 'fw default -> red target error');
const redEcho = targetHueFromShift(defaultBase, redShift);
approx(angularDistDeg(redEcho, 0), 0, 0.5, 'echo round-trip to red');

// Round-trip across full 0..359 hue circle for diverse bases
const bases = [
  { name: 'fw-default', r: 25, g: 125, b: 235 },
  { name: 'pure-red',   r: 255, g: 0, b: 0 },
  { name: 'pure-green', r: 0, g: 255, b: 0 },
  { name: 'pure-blue',  r: 0, g: 0, b: 255 },
  { name: 'cyan',       r: 30, g: 180, b: 235 },
  { name: 'purple',     r: 160, g: 40, b: 240 },
];
for (const b of bases) {
  let worstErr = 0;
  for (let t = 0; t < 360; t++) {
    const s = computeHueShiftForTarget(b, t);
    const q = quantizeFwHueShift(s);
    if (q !== s) { fails++; console.log('FAIL non-quantized shift', b.name, t, s, q); break; }
    const d = targetHueFromShift(b, q);
    const err = angularDistDeg(d, t);
    if (err > worstErr) worstErr = err;
  }
  check(worstErr <= 0.5, b.name + ' 0..359 round-trip <= 0.5 deg (worst ' + worstErr.toFixed(2) + ' deg)');
}

// Grayscale & legacy (null base) fallbacks
approx(computeHueShiftForTarget(null, 360), 0, 0.001, 'legacy 360 wraps to 0');
approx(computeHueShiftForTarget({ r: 255, g: 255, b: 255 }, 120), 120, 0.001, 'grayscale fallback shift');
approx(targetHueFromShift(null, 180), 180, 0.001, 'legacy echo passthrough');

// hslToRgb sanity
const red = hslToRgb(0, 1, 0.5), grn = hslToRgb(120, 1, 0.5), blu = hslToRgb(240, 1, 0.5);
approx(red.r, 255, 1, 'hsl red r'); approx(red.g, 0, 1, 'hsl red g');
approx(grn.g, 255, 1, 'hsl green g'); approx(blu.b, 255, 1, 'hsl blue b');

// Preset swatch HTML audit: every .hue-btn background matches its data-hue
const html = fs.readFileSync('web-app/index.html', 'utf8');
const btnMatches = [...html.matchAll(/class="hue-btn"[^>]*data-hue="(\d+)"[^>]*style="([^"]+)"/g)];
check(btnMatches.length === 8, 'index.html has 8 hue preset buttons');
for (const m of btnMatches) {
  const deg = m[1], style = m[2];
  check(style.includes('hsl(' + deg + ', 100%, 60%)'), 'preset swatch ' + deg + ' matches hsl(' + deg + ', 100%, 60%)');
}

// End-to-end app.js UI & session-lifecycle test (no browser required)
(async () => {
  function makeClassList(initial = []) {
    const set = new Set(initial);
    return {
      add: (...c) => c.forEach(x => set.add(x)),
      remove: (...c) => c.forEach(x => set.delete(x)),
      toggle: (c, f) => (f === undefined ? (set.has(c) ? set.delete(c) : set.add(c)) : (f ? set.add(c) : set.delete(c))),
      contains: c => set.has(c),
    };
  }
  function makeEl(id, extra = {}) {
    const listeners = {};
    const props = {};
    const el = {
      id,
      value: '0',
      textContent: '',
      innerHTML: '',
      checked: false,
      disabled: false,
      dataset: {},
      className: '',
      classList: makeClassList(extra.classes || []),
      children: [],
      parentElement: extra.parentElement || { classList: makeClassList() },
      style: {
        setProperty: (k, v) => { props[k] = v; },
        getPropertyValue: k => props[k] || '',
        removeProperty: k => { delete props[k]; },
      },
      addEventListener: (ev, fn) => { (listeners[ev] ||= []).push(fn); },
      dispatch: async (ev) => { for (const fn of (listeners[ev] || [])) await fn({}); },
      appendChild: (c) => { el.children.push(c); return c; },
      removeChild: (c) => { const i = el.children.indexOf(c); if (i >= 0) el.children.splice(i, 1); },
      querySelectorAll: () => el.children,
      ...extra,
    };
    return el;
  }

  const ids = [
    'statusDot', 'statusText', 'deviceName', 'batteryBadge', 'btnLangToggle',
    'connectPanel', 'controlPanel', 'btnScan', 'btnManualConnect', 'manualDeviceName',
    'scanStatus', 'deviceList', 'bleSupportInfo', 'expressionGrid', 'exprCount',
    'brightnessSlider', 'brightnessValue', 'hueSlider', 'hueValue', 'btnHueReset',
    'voiceToggle', 'displayModeToggle', 'btnPing', 'btnRefreshManifest',
    'btnDisconnect', 'btnClearLog', 'logOutput', 'toastContainer',
  ];
  const byId = Object.fromEntries(ids.map(id => [id, makeEl(id)]));
  byId.btnHueReset.classList.add('hidden');
  const presets = [0, 30, 60, 120, 180, 240, 280, 320].map(h => makeEl('p' + h, { dataset: { hue: String(h) } }));

  const bleListeners = {};
  const emitBle = (ev, data) => (bleListeners[ev] || []).forEach(fn => fn(data));
  const sent = [];
  let holdWrite = null;
  const ProtoTracerBLE = {
    SERVICE_UUID: 'test',
    isSupported: () => true,
    on: (ev, fn) => { (bleListeners[ev] ||= []).push(fn); },
    controlSet: async (fields) => {
      sent.push(fields);
      if (holdWrite) await holdWrite();
    },
    ping: async () => {},
    requestManifest: async () => {},
    disconnect: async () => {},
  };

  const windowListeners = {};
  const sandbox = {
    console,
    Math,
    Number,
    Object,
    Array,
    Promise,
    parseInt,
    parseFloat,
    JSON,
    Date,
    setTimeout: () => 0,
    I18N: { applyToDOM: () => {}, getLang: () => 'en', setLang: () => {}, t: (k) => k },
    ProtoTracerBLE,
    window: {
      addEventListener: (ev, fn) => { (windowListeners[ev] ||= []).push(fn); },
      dispatch: (ev) => (windowListeners[ev] || []).forEach(fn => fn({})),
    },
    document: {
      readyState: 'complete',
      body: {},
      querySelector: (sel) => (sel.startsWith('#') ? byId[sel.slice(1)] : null),
      querySelectorAll: (sel) => (sel === '.hue-btn' ? presets : []),
      createElement: () => makeEl('dyn'),
      addEventListener: () => {},
    },
  };
  vm.runInNewContext(src, sandbox);

  // 1) Connect + manifest with default base (25, 125, 235)
  emitBle('connected', { name: 'Proto-A' });
  emitBle('manifest', { visual: { expression_names: ['Default', 'Happy'], red: 25, green: 125, blue: 235 } });
  check(byId.hueSlider.value === 211 || byId.hueSlider.value === '211', 'manifest initializes slider to base hue 211');
  check(!byId.btnHueReset.classList.contains('hidden'), 'Reset button shown when baseColor present');
  check(byId.hueValue.style.background === 'rgb(25, 125, 235)', 'badge shows exact base RGB at boot');

  // 2) Live drag (onHueInput) updates badge, thumb tint, and preset highlight immediately
  byId.hueSlider.value = '120';
  await byId.hueSlider.dispatch('input');
  check(byId.hueValue.textContent === '120°', 'onHueInput updates degree label');
  check(byId.hueValue.style.background === 'rgb(57, 239, 57)', 'onHueInput live-updates badge to exact firmware RGB');
  check(byId.hueSlider.style.getPropertyValue('--hue-thumb-color') === 'rgb(57, 239, 57)', 'onHueInput updates slider thumb tint');
  check(presets[3].classList.contains('active'), 'onHueInput highlights matching 120 preset');

  // 3) Click Red preset (0 deg): sends solved shift 152.5, echo stays at 0 (not 360!)
  await presets[0].dispatch('click');
  check(sent[sent.length - 1].hue_shift === 152.5, 'Red preset sends solved firmware shift 152.5');
  emitBle('controlState', { hue_shift: 152.5 });
  check(byId.hueValue.textContent === '0°', 'Red echo displays 0° (never wraps to 360°)');
  check(presets[0].classList.contains('active'), 'Red echo keeps 0° preset highlighted');

  // 4) Click Reset: sends exact hue_shift: 0 and restores base RGB
  await byId.btnHueReset.dispatch('click');
  check(sent[sent.length - 1].hue_shift === 0, 'Reset button sends exact hue_shift: 0');
  check(byId.hueValue.style.background === 'rgb(25, 125, 235)', 'Reset restores exact base RGB badge');

  // 5) Disconnect -> reconnect resets stale hueEchoReceived so new device base color takes effect
  emitBle('disconnected', {});
  check(byId.btnHueReset.classList.contains('hidden'), 'Disconnect hides Reset button');
  emitBle('connected', { name: 'Proto-B' });
  emitBle('manifest', { visual: { expression_names: ['Default'], red: 0, green: 255, blue: 0 } });
  check(byId.hueValue.textContent === '120°', 'Reconnect syncs to new device base hue (120°)');
  check(presets[3].classList.contains('active'), 'Reconnect highlights 120° preset on green base');

  // 6) Clicking already-active expression (0) still sends expression command
  const exprCountBefore = sent.length;
  await byId.expressionGrid.children[0].dispatch('click');
  check(sent.length === exprCountBefore + 1 && sent[sent.length - 1].expression === 0, 'Re-clicking current expression still sends control.set');

  // 7) Dragging suppresses echo yank; releasing restores echo handling
  await byId.hueSlider.dispatch('pointerdown');
  byId.hueSlider.value = '240';
  await byId.hueSlider.dispatch('input');
  emitBle('controlState', { hue_shift: 235.5 }); // Red echo arriving mid-drag
  check(byId.hueValue.textContent === '240°', 'Dragging suppresses mid-drag echo yank');
  sandbox.window.dispatch('pointerup');

  console.log(fails === 0 ? 'ALL TESTS PASSED' : fails + ' TESTS FAILED');
  process.exit(fails === 0 ? 0 : 1);
})();
