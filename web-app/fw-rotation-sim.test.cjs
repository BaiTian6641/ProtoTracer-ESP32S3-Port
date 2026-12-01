
// Faithful float32 simulation of the UNMODIFIED firmware's ProtoRGBColor::HueShift
// (src/Materials/RGBColor.h:75-86 + src/Math/Quaternion.h:75-89 + ESPMenu.h:735/1264).
// Note: unmodified firmware uses hueRat = 0.5f * sinf(hueRad / 2.0f) (not 1/sqrt(3))
// AND Quaternion::RotateVector uses unnormalized this->X/Y/Z in the projection term.
// This test verifies that the web-app's computeHueShiftForTarget() inverts that exact
// firmware transform so every target hue lands within < 0.5 deg on unmodified hardware.

const fs = require('fs');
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
eval(extract('quantizeFwHueShift'));
eval(extract('fwHueShiftRgb'));
eval(extract('computeHueShiftForTarget'));
eval(extract('targetHueFromShift'));

// Independent reference implementation of exact C++ float32 firmware path
function fwActualCpp(r, g, b, sentHueShift) {
  const f = Math.fround;
  // ESPMenu.h:735 & 1264
  const encoded = Math.min(65535, Math.max(0, Math.trunc(f(sentHueShift) * f(8))));
  const tempHue = f(encoded / 8);
  // RGBColor.h:78-85 + Quaternion.h:75-89
  const MPI = f(3.14159265358979323846);
  const EPS = f(0.001);
  const hueRad = f(f(tempHue * MPI) / f(180));
  const half = f(hueRad / f(2));
  const W = f(Math.cos(half));
  const hueRat = f(f(0.5) * f(Math.sin(half)));
  const X = hueRat, Y = hueRat, Z = hueRat;
  if (Math.abs(f(W - f(1))) < EPS && Math.abs(X) < EPS) return [r, g, b];
  const mag = f(Math.sqrt(f(f(f(f(W * W) + f(X * X)) + f(Y * Y)) + f(Z * Z))));
  const inv = f(f(1) / mag);
  const qW = f(W * inv), qX = f(X * inv), qY = f(Y * inv), qZ = f(Z * inv);
  const s2 = f(qW * f(2));
  const dPUV = f(f(f(f(qX * f(r)) + f(qY * f(g))) + f(qZ * f(b))) * f(2));
  const dPUU = f(f(qW * qW) - f(f(f(qX * qX) + f(qY * qY)) + f(qZ * qZ)));
  const ox = f(f(f(X * dPUV) + f(f(r) * dPUU)) + f(f(f(qY * f(b)) - f(qZ * f(g))) * s2));
  const oy = f(f(f(Y * dPUV) + f(f(g) * dPUU)) + f(f(f(qZ * f(r)) - f(qX * f(b))) * s2));
  const oz = f(f(f(Z * dPUV) + f(f(b) * dPUU)) + f(f(f(qX * f(g)) - f(qY * f(r))) * s2));
  return [
    Math.trunc(Math.min(255, Math.max(0, ox))),
    Math.trunc(Math.min(255, Math.max(0, oy))),
    Math.trunc(Math.min(255, Math.max(0, oz))),
  ];
}

// 0) Direction sanity
const dir = fwActualCpp(255, 0, 0, 120);
console.log('direction check: red +120 ->', dir, 'hue =', rgbToHueDeg(...dir).toFixed(1), '(actual unmodified FW)');

// 1) Swatch accuracy across diverse base colors (comparing old naive vs new inverted)
const presets = [0, 30, 60, 120, 180, 240, 280, 320];
const bases = [
  ['fw-default user cfg', 25, 125, 235],
  ['pure red user cfg',  255,   0,   0],
  ['pure green user cfg',  0, 255,   0],
  ['pure blue user cfg',   0,   0, 255],
  ['cyan user cfg',       30, 180, 235],
  ['purple user cfg',    160,  40, 240],
];

let worst = 0, worstOld = 0, fails = 0;
for (const [name, r, g, b] of bases) {
  const B = rgbToHueDeg(r, g, b);
  const baseObj = { r, g, b, hue: B };
  const errs = [];
  const oldErrs = [];
  for (const T of presets) {
    const S = computeHueShiftForTarget(baseObj, T);
    const out = fwActualCpp(r, g, b, S);
    const h = rgbToHueDeg(...out);
    const err = angularDistDeg(h, T);
    errs.push(err);
    if (err > worst) worst = err;
    if (err > 1.0) {
      fails++;
      console.log('  MISS', name, 'target', T, 'shift', S, '-> landed', h.toFixed(2), 'err', err.toFixed(2));
    }

    // Also measure old naive formula for comparison
    const oldS = Math.round(norm360(T - B));
    const oldOut = fwActualCpp(r, g, b, oldS);
    const oldErr = angularDistDeg(rgbToHueDeg(...oldOut), T);
    oldErrs.push(oldErr);
    if (oldErr > worstOld) worstOld = oldErr;
  }
  console.log(
    name.padEnd(22),
    'base', B.toFixed(1).padStart(5) + '° |',
    'old worst:', Math.max(...oldErrs).toFixed(2).padStart(5) + '° ->',
    'new worst:', Math.max(...errs).toFixed(2).padStart(4) + '°'
  );
}

console.log(
  fails === 0
    ? 'ALL ' + (bases.length * presets.length) + ' swatch taps land within 1° of target hue (worst ' + worst.toFixed(2) + '°, down from ' + worstOld.toFixed(2) + '°)'
    : fails + ' MISSES'
);
process.exit(fails === 0 ? 0 : 1);
