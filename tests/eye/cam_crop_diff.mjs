// cam_crop_diff.mjs - saccade.js's crop.ts on random inputs, for
// tests/adapt/eye_cam_test.c's "node" mode to compare with ysp/eye.h's port.
//
//   node cam_crop_diff.mjs SACCADEJS_DIR WORK_DIR OUT.bin [N] [SEED]
//
// SACCADEJS_DIR holds crop.ts and types.ts as tools/vendor_eye_cam.py
// --test-data wrote them (pinned by hash). Node 22.6 or later strips the
// types; crop.ts imports "./types" without the extension Node needs, so a
// copy with that one import fixed goes to WORK_DIR.
//
// OUT.bin, little endian, one record after another:
//   u8 kind (1 resize+clahe, 2 clahe, 3 pipeline), u32 w, u32 h, then
//   kind 1: src w*h, resized 144*36, clahe 144*36
//   kind 2: src w*h, out w*h
//   kind 3: rgb w*h*3, 478*2 f32 landmarks (x, y), u8 ok, and when ok:
//           i32 left, top, right, bottom, f64 mean, f64 sd, strip 144*36
import { readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { join } from "node:path";
import { pathToFileURL } from "node:url";

const [src, work, out, nArg, seedArg] = process.argv.slice(2);
if (!src || !work || !out) {
  console.error("usage: node cam_crop_diff.mjs SACCADEJS_DIR WORK_DIR OUT.bin [N] [SEED]");
  process.exit(2);
}
mkdirSync(work, { recursive: true });
const crop = readFileSync(join(src, "crop.ts"), "utf8").replaceAll('from "./types"', 'from "./types.ts"');
writeFileSync(join(work, "crop.ts"), crop);
writeFileSync(join(work, "types.ts"), readFileSync(join(src, "types.ts")));
const m = await import(pathToFileURL(join(work, "crop.ts")).href);

const N = Number(nArg ?? 300);
let state = (Number(seedArg ?? 1) >>> 0) || 1;
function rnd() {  // xorshift32: the same cases on every run
  state ^= state << 13; state >>>= 0;
  state ^= state >>> 17;
  state ^= state << 5; state >>>= 0;
  return state / 4294967296;
}
const ri = (lo, hi) => lo + Math.floor(rnd() * (hi - lo + 1));

// Smooth images with noise, as eyes are, and flat or binary ones, as the
// histogram clip's edge cases are.
function image(w, h, style) {
  const a = new Uint8Array(w * h);
  const fx = rnd() * 0.3, fy = rnd() * 0.3, base = ri(0, 255), amp = ri(0, 128), noise = ri(0, 40);
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      let v;
      if (style === 0) v = base;
      else if (style === 1) v = rnd() < 0.5 ? 0 : 255;
      else v = base + amp * Math.sin(fx * x + fy * y) + (rnd() - 0.5) * noise;
      a[y * w + x] = v < 0 ? 0 : v > 255 ? 255 : Math.round(v);
    }
  return a;
}

const parts = [];
const u32 = (v) => { const b = Buffer.alloc(4); b.writeUInt32LE(v); return b; };
const i32 = (v) => { const b = Buffer.alloc(4); b.writeInt32LE(v); return b; };
const f64 = (v) => { const b = Buffer.alloc(8); b.writeDoubleLE(v); return b; };
const style = () => { const r = rnd(); return r < 0.05 ? 0 : r < 0.1 ? 1 : 2; };

for (let c = 0; c < N; c++) {
  const kind = 1 + (c % 3);
  if (kind === 1) {
    const w = rnd() < 0.2 ? ri(1, 8) : ri(1, 700), h = rnd() < 0.2 ? ri(1, 4) : ri(1, 240);
    const s = image(w, h, style());
    const r = new Uint8Array(m.resizeBilinearCv(s, w, h, 144, 36));
    const q = new Uint8Array(m.clahe(r, 144, 36, { clip: 2, tiles: [8, 8] }));
    parts.push(Buffer.from([1]), u32(w), u32(h), Buffer.from(s), Buffer.from(r), Buffer.from(q));
  } else if (kind === 2) {
    const w = ri(1, 160), h = ri(1, 48);
    const s = image(w, h, style());
    const q = new Uint8Array(m.clahe(s, w, h, { clip: 2, tiles: [8, 8] }));
    parts.push(Buffer.from([2]), u32(w), u32(h), Buffer.from(s), Buffer.from(q));
  } else {
    const W = ri(16, 480), H = ri(16, 360);
    const g = image(W, H, 2), rgb = new Uint8Array(W * H * 3), rgba = new Uint8Array(W * H * 4);
    for (let i = 0; i < W * H; i++) {
      for (let k = 0; k < 3; k++) {
        const v = Math.min(255, Math.max(0, g[i] + ri(-30, 30)));
        rgb[3 * i + k] = v;
        rgba[4 * i + k] = v;
      }
      rgba[4 * i + 3] = 255;
    }
    // MediaPipe's landmarks are float32; the port takes floats, so these are too.
    const lm = [];
    for (let i = 0; i < 478; i++) lm.push({ x: Math.fround(rnd()), y: Math.fround(rnd()), z: 0 });
    const cx = rnd() * 1.2 - 0.1, cy = rnd() * 1.2 - 0.1, hw = rnd() * 0.3, hh = rnd() * 0.12;
    lm[226].x = Math.fround(cx - hw); lm[446].x = Math.fround(cx + hw * (rnd() < 0.05 ? -1 : 1));
    lm[27].y = Math.fround(cy - hh); lm[257].y = Math.fround(cy - hh * rnd());
    lm[23].y = Math.fround(cy + hh); lm[253].y = Math.fround(cy + hh * rnd());
    const lmb = Buffer.alloc(478 * 8);
    for (let i = 0; i < 478; i++) { lmb.writeFloatLE(lm[i].x, 8 * i); lmb.writeFloatLE(lm[i].y, 8 * i + 4); }
    const e = m.extractEyeCrop(rgba, W, H, lm);
    parts.push(Buffer.from([3]), u32(W), u32(H), Buffer.from(rgb), lmb, Buffer.from([e ? 1 : 0]));
    if (e)
      parts.push(i32(e.bbox.left), i32(e.bbox.top), i32(e.bbox.right), i32(e.bbox.bottom),
                 f64(e.brightness), f64(e.contrast), Buffer.from(e.data));
  }
}
writeFileSync(out, Buffer.concat(parts));
console.log(`cam_crop_diff: ${N} cases`);
