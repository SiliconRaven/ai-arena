// Environment art for the replay viewer: painted ground with roads, themed walls, framed glass, the rock under
// the island and props. Decoration only: the grid in replay.map says where walls are, every wall is drawn inside
// its own cell (see terrain_grid.js), and props stand on wall tops: open floor only gets paint, rails and a low buffer
// stop at each track end.
import * as THREE from 'three';
import {
  seedOf, hash3, vnoise, fbm, smoothstep, gridMasks, islandDepth, cellFootprint, inFootprint,
} from './terrain_grid.js';

const PX = 32;              // ground texture pixels per cell
const ROAD_HALF = 1.08;     // painted road half-width around each cart track, in cells

const rgb = (hex) => { const c = parseInt(hex.slice(1), 16); return [(c >> 16) & 255, (c >> 8) & 255, c & 255]; };
function mixInto(o, a, b, t) { o[0] = a[0] + (b[0] - a[0]) * t; o[1] = a[1] + (b[1] - a[1]) * t; o[2] = a[2] + (b[2] - a[2]) * t; return o; }
function blend(o, b, t) { o[0] += (b[0] - o[0]) * t; o[1] += (b[1] - o[1]) * t; o[2] += (b[2] - o[2]) * t; return o; }
function shade(o, k) { o[0] *= k; o[1] *= k; o[2] *= k; return o; }

// Voronoi stones: VOR.edge is the distance to the nearest mortar line, VOR.id a per-stone random value.
const VOR = { edge: 0, id: 0, f1: 0 };
function voronoi(x, y, s, period = 0) {
  const xi = Math.floor(x), yi = Math.floor(y);
  let f1 = 9, f2 = 9, id = 0;
  for (let j = -1; j <= 1; j++) for (let i = -1; i <= 1; i++) {
    const cx = xi + i, cy = yi + j;
    const hx = period ? ((cx % period) + period) % period : cx, hy = period ? ((cy % period) + period) % period : cy;
    const px = cx + 0.12 + 0.76 * hash3(hx, hy, s), py = cy + 0.12 + 0.76 * hash3(hx, hy, s + 7);
    const d = (px - x) * (px - x) + (py - y) * (py - y);
    if (d < f1) { f2 = f1; f1 = d; id = hash3(hx, hy, s + 13); } else if (d < f2) f2 = d;
  }
  VOR.f1 = Math.sqrt(f1); VOR.edge = Math.sqrt(f2) - VOR.f1; VOR.id = id;
  return VOR;
}

function canvas(w, h = w) { const c = document.createElement('canvas'); c.width = w; c.height = h; return c; }
function texOf(c, repeat = true) {
  const t = new THREE.CanvasTexture(c);
  t.colorSpace = THREE.SRGBColorSpace;
  t.anisotropy = 8;
  if (repeat) t.wrapS = t.wrapT = THREE.RepeatWrapping;
  return t;
}
// Tileable texture painted per pixel: fn(u, v, out) writes rgb for u, v in [0, 1); v grows upward (wall height).
function pixelTile(size, fn) {
  const c = canvas(size), g = c.getContext('2d'), img = g.createImageData(size, size), d = img.data, o = [0, 0, 0];
  for (let y = 0; y < size; y++) for (let x = 0; x < size; x++) {
    fn(x / size, 1 - (y + 1) / size, o);
    const i = (y * size + x) * 4;
    d[i] = o[0]; d[i + 1] = o[1]; d[i + 2] = o[2]; d[i + 3] = 255;
  }
  g.putImageData(img, 0, 0);
  return c;
}
// Draw `fn(dx, dy)` at the spot and its wrapped copies so blobs crossing a border tile seamlessly.
function wrapped(size, x, y, r, fn) {
  for (const dx of [-size, 0, size]) for (const dy of [-size, 0, size]) {
    if (x + dx + r < 0 || x + dx - r > size || y + dy + r < 0 || y + dy - r > size) continue;
    fn(x + dx, y + dy);
  }
}
function leafCanvas(size, seed, base, tones, count, rMin, rMax) {
  const c = canvas(size), g = c.getContext('2d');
  g.fillStyle = base; g.fillRect(0, 0, size, size);
  for (let i = 0; i < count; i++) {
    const x = hash3(i, 1, seed) * size, y = hash3(i, 2, seed) * size;
    const r = rMin + (rMax - rMin) * hash3(i, 3, seed), a = hash3(i, 4, seed) * Math.PI;
    g.fillStyle = tones[Math.floor(hash3(i, 5, seed) * tones.length)];
    wrapped(size, x, y, r, (px, py) => { g.beginPath(); g.ellipse(px, py, r, r * 0.55, a, 0, Math.PI * 2); g.fill(); });
  }
  return c;
}

const SQ3 = Math.sqrt(3);
// Pointy-top hexagon of size 1 containing (x, y): HEX.edge is the distance to its border, HEX.id a random value.
// With `period` the ids repeat every `period` hexes across and every 4 rows (a tile 4·√3 wide and 6 high).
const HEX = { edge: 0, id: 0 };
function hexCell(x, y, s, period = 0) {
  const fq = SQ3 / 3 * x - y / 3, fr = 2 / 3 * y, fs = -fq - fr;
  let q = Math.round(fq), r = Math.round(fr);
  const t = Math.round(fs), dq = Math.abs(q - fq), dr = Math.abs(r - fr), dt = Math.abs(t - fs);
  if (dq > dr && dq > dt) q = -r - t; else if (dr > dt) r = -q - t;
  const px = Math.abs(x - SQ3 * (q + r / 2)), py = Math.abs(y - 1.5 * r);
  HEX.edge = SQ3 / 2 - Math.max(px, px * 0.5 + py * SQ3 / 2);
  let iq = q, ir = r;
  if (period) { ir = ((r % 4) + 4) % 4; iq = (((q + (r - ir) / 2) % period) + period) % period; }
  HEX.id = hash3(iq, ir, s);
  return HEX;
}
// Running-bond blocks: `rows` courses per tile, `cols` blocks per course, mortar `mw` wide (tile units).
function blockTile(seed, rows, cols, tones, mortarHex, mw, rough = 0.1) {
  const T = tones.map(rgb), M = rgb(mortarHex);
  return pixelTile(256, (u, v, o) => {
    const row = Math.floor(v * rows), cu = u * cols + ((row & 1) ? 0.5 : 0), col = Math.floor(cu);
    const fu = cu - col, fv = v * rows - row, id = hash3(((col % cols) + cols) % cols, row, seed);
    const c = T[Math.floor(id * T.length)];
    o[0] = c[0]; o[1] = c[1]; o[2] = c[2];
    shade(o, 1 - rough + 2 * rough * fbm(u * 24, v * 24, seed + 5, 2, 24));
    if (Math.min(fu, 1 - fu) / cols < mw || Math.min(fv, 1 - fv) / rows < mw * 1.4) { o[0] = M[0]; o[1] = M[1]; o[2] = M[2]; shade(o, 0.95 + 0.1 * hash3(Math.floor(u * 256), Math.floor(v * 256), seed)); }
    else if (Math.min(fv, 1 - fv) / rows < mw * 2.6 && fv < 0.5) shade(o, 0.88);   // soft shadow under each course
  });
}
function flowerDots(c, seed, count, colors, r = 1.6) {
  const g = c.getContext('2d'), size = c.width;
  for (let i = 0; i < count; i++) {
    const x = hash3(i, 11, seed) * size, y = hash3(i, 12, seed) * size;
    g.fillStyle = colors[Math.floor(hash3(i, 13, seed) * colors.length)];
    wrapped(size, x, y, r * 2, (px, py) => { g.beginPath(); g.arc(px, py, r, 0, Math.PI * 2); g.fill(); });
  }
  return c;
}

// ---------------------------------------------------------------- themes
// light: sky colour, hemisphere sky/ground, sun colour/intensity. ground(o, p): rgb for one ground pixel.
// wall: height field, trimmed corners, textures; glass: frame colours; cliff: rock colours; props(builder).

const SANDSTONE = {
  id: 'canyon',
  light: { sky: '#bfe4f6', hemiSky: '#fffaf0', hemiGround: '#c8ad86', hemi: 1.05, sun: '#fff1da', sunI: 1.75 },
  palette: {
    sand: rgb('#dcc7a0'), sandDark: rgb('#cdb287'), dryGrass: rgb('#b0ab6c'), dryGrass2: rgb('#9d9c5c'),
    pebble: rgb('#a08663'), slab: rgb('#d2c2a2'), slab2: rgb('#c4b08c'), mortar: rgb('#8e7c60'),
    curb: rgb('#b59b76'), plaza: rgb('#dccfb3'), plazaAccent: rgb('#c48e66'), metal: rgb('#b8bfc2'),
  },
  ground(o, p) {
    const P = this.palette;
    mixInto(o, P.sand, P.sandDark, smoothstep(0.35, 0.75, p.macro));
    // wind ripples in the sand
    const rip = Math.sin((p.x * 0.85 + p.z * 0.45) * 5.2 + p.mid * 7) * 0.5 + 0.5;
    shade(o, 0.965 + rip * 0.05);
    const grass = smoothstep(0.66, 0.76, p.macro * 0.62 + p.mid * 0.5 + p.wallNear * 0.1);
    if (grass > 0) blend(o, p.grain > 0.2 ? P.dryGrass2 : P.dryGrass, grass * (0.55 + 0.35 * p.fine));
    if (p.fine > 0.93) blend(o, P.pebble, 0.6);
    shade(o, 0.94 + p.grain * 0.06);
    paveOver(o, p, P);
  },
  wall: {
    base: 1.46, amp: 0.34, freq: 0.32, shoulder: 0.1, crown: 0.03, chamfer: 0.3, lean: 0.35,
    sideWorld: 2.2, topWorld: 2.6, sideAO: 0.5,
    side: (seed) => pixelTile(256, (u, v, o) => {
      const warp = fbm(u * 4, v * 4, seed, 3, 4) * 0.9;
      const band = Math.sin((v * 9 + warp) * Math.PI * 2) * 0.5 + 0.5, band2 = Math.sin((v * 23 + warp * 2) * Math.PI * 2) * 0.5 + 0.5;
      mixInto(o, rgb('#b07c57'), rgb('#cf9f74'), band * 0.8 + band2 * 0.2);
      const n = fbm(u * 16, v * 16, seed + 5, 3, 16);
      shade(o, 0.84 + n * 0.3);
      if (fbm(u * 6, v * 6, seed + 9, 2, 6) > 0.66) blend(o, rgb('#8d6447'), 0.5);
    }),
    top: (seed) => pixelTile(256, (u, v, o) => {
      const n = fbm(u * 8, v * 8, seed + 21, 3, 8);
      mixInto(o, rgb('#c08e66'), rgb('#d6a87e'), n);
      const moss = fbm(u * 3, v * 3, seed + 31, 3, 3);
      if (moss > 0.46) blend(o, rgb('#8f9a55'), smoothstep(0.46, 0.6, moss) * 0.9);
      shade(o, 0.9 + hash3(Math.floor(u * 256), Math.floor(v * 256), seed) * 0.12);
    }),
  },
  glass: { frame: '#9a8460', sill: '#a88d6a' },
  cliff: { lip: rgb('#a9a768'), soil: rgb('#a4774f'), rock: rgb('#a9805e'), deep: rgb('#6f523d') },
  props: [['boulder', 0.07, ['#b98b62', '#c79c72', '#a67a55']], ['shrub', 0.2, ['#8f9a52', '#7d8b47', '#a3a45e']], ['tuft', 0.42, ['#a6a55f', '#b9b26c', '#93974f']]],
};

const HEDGE = {
  id: 'garden',
  light: { sky: '#c3e6f7', hemiSky: '#fbfff4', hemiGround: '#9fb57c', hemi: 1.08, sun: '#fff6e2', sunI: 1.7 },
  palette: {
    lawn: rgb('#a3bc6c'), lawn2: rgb('#92ae5c'), clover: rgb('#b4c97c'), mulch: rgb('#7a5a40'),
    gravel: rgb('#ddd3bd'), gravel2: rgb('#c6b99d'), curb: rgb('#a8694c'), slab: rgb('#d9ccb2'), slab2: rgb('#cbbb9b'),
    mortar: rgb('#9a8a70'), plaza: rgb('#e0d4bb'), plazaAccent: rgb('#b4705a'), metal: rgb('#bcc4c6'),
    pebble: rgb('#8c8a7a'), daisy: rgb('#f6f3e8'), butter: rgb('#efd56a'), roadStyle: 'gravel',
  },
  ground(o, p) {
    const P = this.palette;
    // mowing stripes, two cells wide
    const stripe = (Math.floor((p.x + p.z * 0.0) / 2) & 1) ? 1 : 0;
    mixInto(o, P.lawn, P.lawn2, stripe * 0.55 + smoothstep(0.3, 0.8, p.macro) * 0.45);
    if (p.mid > 0.62) blend(o, P.clover, smoothstep(0.62, 0.75, p.mid) * 0.5);
    shade(o, 0.95 + p.grain * 0.07);
    // mulch border with flowers along hedge feet
    if (p.wallDist < 0.2 && p.road > 0.2) {
      mixInto(o, P.mulch, P.mulch, 0); shade(o, 0.9 + p.fine * 0.2);
      if (p.fine > 0.82) o.splice(0, 3, ...(p.grain > 0 ? P.daisy : P.butter));
    } else if (p.fine > 0.985) o.splice(0, 3, ...(p.grain > 0.3 ? P.daisy : P.butter));
    paveOver(o, p, P);
  },
  wall: {
    base: 1.22, amp: 0.12, freq: 0.7, shoulder: 0.2, crown: 0.06, chamfer: 0.24, lean: 0.75,
    sideWorld: 1.6, topWorld: 1.6, sideAO: 0.42,
    side: (seed) => leafCanvas(256, seed + 3, '#3c5a2a', ['#46682f', '#517737', '#5b8440', '#3f6030', '#6a9149'], 2600, 4, 10),
    top: (seed) => leafCanvas(256, seed + 4, '#55793a', ['#628a42', '#6f984a', '#7da653', '#5a8040', '#89b25c'], 2600, 4, 10),
  },
  glass: { frame: '#f4f1ea', sill: '#c9bfae' },
  cliff: { lip: rgb('#8fae5a'), soil: rgb('#8a6849'), rock: rgb('#8f8170'), deep: rgb('#5e5449') },
  props: [['flower', 0.16, ['#f7f3ea', '#f3d35e', '#f0a8c2']], ['ball', 0.2, ['#6f9a48'], true]],
};

// orbit: a sky station. Steel deck plates, graphite bulkheads with light strips, asphalt cart lanes.
const STATION = {
  id: 'station',
  light: { sky: '#c4e0f2', hemiSky: '#f3f7ff', hemiGround: '#8c96a2', hemi: 1.12, sun: '#ffffff', sunI: 1.7 },
  palette: {
    deck: rgb('#97a1ab'), deck2: rgb('#8a949f'), asphalt: rgb('#5d6670'), asphalt2: rgb('#535b64'), paint: rgb('#d3d9de'),
    curb: rgb('#4a525b'), slab: rgb('#a9b2bb'), slab2: rgb('#9aa3ad'), mortar: rgb('#5a636c'),
    plaza: rgb('#aab3bc'), plazaAccent: rgb('#7f8a96'), metal: rgb('#c0c8ce'),
    roadStyle: 'asphalt', plazaStyle: 'metal',
  },
  ground(o, p) {
    const P = this.palette, cx = Math.floor(p.x / 2), cz = Math.floor(p.z / 2), id = hash3(cx, cz, p.seed + 5);
    mixInto(o, P.deck, P.deck2, id);
    shade(o, (0.975 + p.grain * 0.025) * (1 - smoothstep(0.55, 0.85, p.macro) * 0.09));
    const fx = p.x / 2 - cx, fz = p.z / 2 - cz;
    const seam = Math.min(fx, 1 - fx, fz, 1 - fz) * 2;
    if (seam < 0.03) shade(o, 0.7); else if (seam < 0.055) shade(o, 1.05);
    const rx = Math.min(fx, 1 - fx) * 2, rz = Math.min(fz, 1 - fz) * 2;
    if (Math.hypot(rx - 0.15, rz - 0.15) < 0.035) shade(o, 0.72);
    if (id > 0.72 && ((Math.floor(p.x * 7 + p.z * 7) + Math.floor(p.x * 7 - p.z * 7)) & 1)) shade(o, 0.95);   // tread plate
    paveOver(o, p, P);
  },
  wall: {
    base: 1.5, amp: 0.02, freq: 0.5, shoulder: 0, crown: 0, chamfer: 0.16, lean: 0.12,
    sideWorld: 2, topWorld: 2.7, sideAO: 0.45,
    side: (seed) => pixelTile(256, (u, v, o) => {
      const panel = Math.floor(u * 4);
      mixInto(o, rgb('#58626d'), rgb('#66707b'), hash3(panel, 0, seed + 3));
      shade(o, 0.95 + fbm(u * 16, v * 16, seed + 9, 2, 16) * 0.1);
      const fu = u * 4 - panel;
      if (fu < 0.02 || fu > 0.98) shade(o, 0.62);
      if (v < 0.07) shade(o, 0.72);
      if (Math.abs(v - 0.07) < 0.006 || Math.abs(v - 0.42) < 0.006) shade(o, 0.6);
      if (v > 0.58 && v < 0.61) { o[0] = 236; o[1] = 242; o[2] = 250; }
    }),
    emissive: (seed) => pixelTile(256, (u, v, o) => { const on = v > 0.58 && v < 0.61 ? 255 : 0; o[0] = on; o[1] = on; o[2] = on; }),
    top: (seed) => pixelTile(256, (u, v, o) => {
      mixInto(o, rgb('#9aa4ae'), rgb('#abb4be'), fbm(u * 4, v * 4, seed + 21, 2, 4));
      if ((Math.floor(u * 32 + v * 32) + Math.floor(u * 32 - v * 32)) & 1) shade(o, 0.95);
      const fu = (u * 3) % 1, fv = (v * 3) % 1;
      if (Math.min(fu, 1 - fu, fv, 1 - fv) < 0.014) shade(o, 0.72);
    }),
  },
  glass: { frame: '#d2d8de', sill: '#59626c' },
  cliff: { lip: rgb('#7b8590'), soil: rgb('#6c737b'), rock: rgb('#8b8580'), deep: rgb('#4f4b48') },
  props: [['vent', 0.07, ['#7b8591', '#8d97a2']], ['antenna', 0.025, ['#c9d0d6']]],
};

// hive: beeswax honeycomb walls in a flower meadow, hexagonal pavers.
const HONEY = {
  id: 'hive',
  light: { sky: '#c6e5f5', hemiSky: '#fffbec', hemiGround: '#b0a26c', hemi: 1.06, sun: '#fff3d8', sunI: 1.7 },
  palette: {
    grass: rgb('#a2bb6b'), grass2: rgb('#91ab5c'), clover: rgb('#b6c97e'), daisy: rgb('#f6f2e6'), butter: rgb('#f0d66c'), pink: rgb('#eea9bf'),
    slab: rgb('#ddd0ae'), slab2: rgb('#cfbf98'), mortar: rgb('#a08c66'), curb: rgb('#b0925c'),
    plaza: rgb('#e3d5b2'), plazaAccent: rgb('#d0a24e'), metal: rgb('#bfc5c4'),
    roadStyle: 'hex', plazaStyle: 'hex',
  },
  ground(o, p) {
    const P = this.palette;
    mixInto(o, P.grass, P.grass2, smoothstep(0.3, 0.75, p.macro));
    if (p.mid > 0.6) blend(o, P.clover, smoothstep(0.6, 0.72, p.mid) * 0.5);
    shade(o, 0.94 + p.grain * 0.07);
    if (p.mid < 0.48 && p.fine > 0.955) { const c = [P.daisy, P.butter, P.pink][Math.floor((p.grain + 1) * 1.5) % 3]; o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; }
    paveOver(o, p, P);
  },
  wall: {
    base: 1.36, amp: 0.08, freq: 0.6, shoulder: 0.08, crown: 0.04, chamfer: 0.2, lean: 0.4,
    sideWorld: 1.6, topWorld: 1.4, sideAO: 0.45,
    side: (seed) => pixelTile(256, (u, v, o) => {
      const h = hexCell(u * 4 * SQ3, v * 6, seed + 3, 4);
      mixInto(o, rgb('#9c6e30'), rgb('#d2a455'), smoothstep(0, 0.5, h.edge));
      if (h.edge < 0.08) { o[0] = 122; o[1] = 84; o[2] = 38; }
      shade(o, 0.9 + h.id * 0.16);
    }),
    top: (seed) => pixelTile(256, (u, v, o) => {
      const h = hexCell(u * 4 * SQ3, v * 6, seed + 4, 4);
      if (h.id > 0.3) mixInto(o, rgb('#cf9f4e'), rgb('#e6c271'), smoothstep(0, 0.6, h.edge));
      else { mixInto(o, rgb('#a8681d'), rgb('#c98a2c'), smoothstep(0, 0.7, h.edge)); if (h.edge > 0.45 && h.edge < 0.55) shade(o, 1.12); }
      if (h.edge < 0.07) { o[0] = 133; o[1] = 92; o[2] = 40; }
    }),
  },
  glass: { frame: '#8b6b3e', sill: '#b28f5a' },
  cliff: { lip: rgb('#94ad5f'), soil: rgb('#8a6a49'), rock: rgb('#9a8a72'), deep: rgb('#5e5547') },
  props: [['flower', 0.16, ['#f7f3ea', '#f3d35e', '#f0a8c2']], ['tuft', 0.3, ['#86a750', '#9bb85e', '#7a9a46']]],
};

// prism: a greenhouse. Slate paving, red-brick planter beds full of plants, white-framed glass.
const GREENHOUSE = {
  id: 'greenhouse',
  light: { sky: '#c8e8f6', hemiSky: '#fbfff8', hemiGround: '#a7b39a', hemi: 1.1, sun: '#fffaf0', sunI: 1.66 },
  palette: {
    slate: rgb('#b0b7a9'), slate2: rgb('#a0a999'), joint: rgb('#7b8274'), moss: rgb('#7f9a5c'),
    slab: rgb('#dcd7c8'), slab2: rgb('#cdc7b5'), mortar: rgb('#9a9484'), curb: rgb('#8d9488'),
    plaza: rgb('#e0dbcc'), plazaAccent: rgb('#8ea07a'), metal: rgb('#c1c8c9'), slabScale: 1.6,
  },
  ground(o, p) {
    const P = this.palette, s = voronoi(p.x * 1.25, p.z * 1.25, p.seed + 11);
    mixInto(o, P.slate, P.slate2, s.id);
    shade(o, 0.94 + p.fine * 0.08);
    if (s.edge < 0.05) mixInto(o, o, p.mid > 0.5 ? P.moss : P.joint, 0.6);
    blend(o, P.moss, smoothstep(0.62, 0.8, p.macro) * 0.22);
    paveOver(o, p, P);
  },
  wall: {
    base: 1.18, amp: 0.0, freq: 0.5, shoulder: 0, crown: 0.05, chamfer: 0, lean: 0.3,
    sideWorld: 1.6, topWorld: 1.4, sideAO: 0.4, coping: { color: '#d8d2c2', inset: 0.12, rise: 0.05 },
    side: (seed) => blockTile(seed + 3, 14, 7, ['#9a5842', '#a66249', '#8e503c', '#ad6c50', '#94553f'], '#cbbfa8', 0.012, 0.08),
    top: (seed) => flowerDots(leafCanvas(256, seed + 4, '#4f7436', ['#5f8a40', '#6e9a48', '#7eaa52', '#567d3a', '#8db85e'], 2400, 4, 11), seed + 6, 70, ['#f7f3ea', '#f3d35e', '#f0a8c2'], 2.2),
  },
  glass: { frame: '#f4f4f0', sill: '#8d9488' },
  cliff: { lip: rgb('#8fa86a'), soil: rgb('#7d6650'), rock: rgb('#8d877c'), deep: rgb('#55514b') },
  props: [['shrub', 0.2, ['#5f8a40', '#6f9a48', '#4f7a37']], ['flower', 0.36, ['#f7f3ea', '#f3d35e', '#f0a8c2']], ['tuft', 0.55, ['#6f9a48', '#82ac55']]],
};

// bastion: a stone castle. Cobbled courtyard, ashlar curtain walls with crenellations, flagstone roads.
const CASTLE = {
  id: 'castle',
  light: { sky: '#c2ddef', hemiSky: '#f7f9ff', hemiGround: '#9a9387', hemi: 1.06, sun: '#fff2de', sunI: 1.75 },
  palette: {
    cobble: rgb('#9c8d74'), cobble2: rgb('#8b7d66'), joint: rgb('#62574a'), moss: rgb('#7c8c52'), earth: rgb('#a8916c'),
    slab: rgb('#c0b7a5'), slab2: rgb('#b1a893'), mortar: rgb('#776f63'), curb: rgb('#8a8273'),
    plaza: rgb('#c6bfae'), plazaAccent: rgb('#7a766f'), metal: rgb('#b9bfc2'), slabScale: 1.5,
  },
  ground(o, p) {
    const P = this.palette, s = voronoi(p.x * 3, p.z * 3, p.seed + 11);
    mixInto(o, P.cobble, P.cobble2, s.id);
    shade(o, 0.9 + 0.12 * (1 - smoothstep(0, 0.4, s.f1)));
    if (s.edge < 0.09) mixInto(o, o, p.wallNear > 0.3 && p.mid > 0.5 ? P.moss : P.joint, 0.85);
    blend(o, P.earth, smoothstep(0.62, 0.8, p.macro) * 0.4);
    shade(o, 0.97 + p.grain * 0.035);
    paveOver(o, p, P);
  },
  wall: {
    base: 1.46, amp: 0.0, freq: 0.5, shoulder: 0, crown: 0, chamfer: 0, lean: 0.05,
    sideWorld: 2, topWorld: 2, sideAO: 0.4, merlons: true,
    side: (seed) => blockTile(seed + 3, 6, 3, ['#9b978f', '#a6a29a', '#908c84', '#a29e95', '#8a867e'], '#6c685f', 0.007, 0.12),
    top: (seed) => pixelTile(256, (u, v, o) => {
      const vs = voronoi(u * 5, v * 5, seed + 23, 5);
      mixInto(o, rgb('#b7b3aa'), rgb('#c6c2b9'), vs.id); shade(o, 0.93 + 0.1 * fbm(u * 20, v * 20, seed, 2, 20));
      if (vs.edge < 0.05) { o[0] = 122; o[1] = 117; o[2] = 108; }
    }),
  },
  glass: { frame: '#55524d', sill: '#7d776d' },
  cliff: { lip: rgb('#8c9a62'), soil: rgb('#7a6a55'), rock: rgb('#8a8379'), deep: rgb('#4d4944') },
  props: [['tuft', 0.12, ['#8a9a5a', '#9aa865']], ['rubble', 0.17, ['#9b958a', '#8a857b']]],
};

// Roads, plaza, base pads and charger pads painted over any terrain, in the theme's paving style.
function paveOver(o, p, P) {
  if (p.road < 0) {
    const st = P.roadStyle || 'slab';
    if (st === 'gravel') {
      const s = voronoi(p.x * 2.1, p.z * 2.1, p.seed + 61);
      mixInto(o, P.gravel, P.gravel2, p.fine * 0.6 + (s.id > 0.7 ? 0.3 : 0));
      if (p.fine > 0.9) shade(o, 0.85);
    } else if (st === 'asphalt') {
      mixInto(o, P.asphalt, P.asphalt2, p.fine * 0.45 + p.mid * 0.35); shade(o, 0.96 + p.grain * 0.04);
      if (Math.abs(p.road + 0.3) < 0.035) mixInto(o, P.paint, P.paint, 0);
    } else if (st === 'hex') {
      const h = hexCell(p.x * 3.4, p.z * 3.4, p.seed + 61);
      mixInto(o, P.slab, P.slab2, h.id); shade(o, 0.94 + 0.08 * p.fine);
      if (h.edge < 0.12) mixInto(o, o, P.mortar, 0.75);
    } else {
      const s = voronoi(p.x * (P.slabScale || 2.1), p.z * (P.slabScale || 2.1), p.seed + 61);
      mixInto(o, P.slab, P.slab2, s.id); shade(o, 0.93 + 0.1 * p.fine);
      if (s.edge < 0.07) mixInto(o, o, P.mortar, 0.75);
    }
    if (p.road > -0.16) { o[0] = P.curb[0]; o[1] = P.curb[1]; o[2] = P.curb[2]; shade(o, 0.9 + 0.15 * p.fine); }
    // worn wheel ruts along the rails
    if (Math.abs(Math.abs(p.trackOff) - 0.3) < 0.09) shade(o, 0.86);
  }
  if (p.plaza < 4.1) {
    const r = p.plazaR, ang = Math.atan2(p.plazaDz, p.plazaDx) / (Math.PI * 2) + 0.5;
    if (P.plazaStyle === 'metal') {
      const ring = Math.floor(r / 0.95), seg = Math.max(4, ring * 6), segF = ang * seg, inRing = r / 0.95 - ring;
      mixInto(o, P.plaza, P.plazaAccent, ring & 1 ? 0.85 : 0); shade(o, 0.96 + p.fine * 0.05);
      if (inRing < 0.04 || (segF - Math.floor(segF)) * r * 6.28 / seg < 0.03) shade(o, 0.68);
      if (Math.abs(inRing - 0.5) < 0.05 && ((segF * 3) % 1) < 0.08) shade(o, 0.6);   // bolts
    } else if (P.plazaStyle === 'hex') {
      const h = hexCell(p.x * 2.6, p.z * 2.6, p.seed + 79);
      mixInto(o, P.plaza, P.slab2, h.id * 0.6);
      if (r > 2.1 && r < 2.9) mixInto(o, o, P.plazaAccent, 0.6);
      shade(o, 0.95 + p.fine * 0.07);
      if (h.edge < 0.1) mixInto(o, o, P.mortar, 0.7);
    } else {
      const ring = Math.floor(r / 0.62), seg = Math.max(6, ring * 7);
      const segF = ang * seg + (ring & 1) * 0.5, inSeg = segF - Math.floor(segF), inRing = r / 0.62 - ring;
      const id = hash3(ring, Math.floor(segF), p.seed + 77);
      mixInto(o, P.plaza, P.slab2, id * 0.5);
      if (ring === 2 || ring === 5) mixInto(o, o, P.plazaAccent, 0.55);
      shade(o, 0.95 + p.fine * 0.07);
      if (inRing < 0.08 || inSeg * r * 6.28 / seg < 0.06) mixInto(o, o, P.mortar, 0.7);
    }
    if (r > 3.85) { o[0] = P.curb[0]; o[1] = P.curb[1]; o[2] = P.curb[2]; shade(o, 0.92); }
  }
  if (p.base < 2.95) {
    if (P.plazaStyle === 'metal') {
      const gx = p.x * 1.5 - Math.floor(p.x * 1.5), gz = p.z * 1.5 - Math.floor(p.z * 1.5);
      mixInto(o, P.plaza, P.plaza, 0); shade(o, 0.94 + 0.08 * p.fine);
      if (gx < 0.04 || gz < 0.04) shade(o, 0.72);
    } else if (P.plazaStyle === 'hex') {
      const h = hexCell(p.x * 2.6, p.z * 2.6, p.seed + 93);
      mixInto(o, P.slab, P.plaza, h.id); shade(o, 0.95 + 0.07 * p.fine);
      if (h.edge < 0.1) mixInto(o, o, P.mortar, 0.7);
    } else {
      const s = voronoi(p.x * 1.7, p.z * 1.7, p.seed + 91);
      mixInto(o, P.slab, P.plaza, s.id); shade(o, 0.95 + 0.07 * p.fine);
      if (s.edge < 0.06) mixInto(o, o, P.mortar, 0.7);
    }
    if (p.base > 2.7) { o[0] = P.curb[0]; o[1] = P.curb[1]; o[2] = P.curb[2]; shade(o, 0.9); }
  }
  if (p.charger < 2.05) {
    const gx = p.x * 2 - Math.floor(p.x * 2), gz = p.z * 2 - Math.floor(p.z * 2);
    o[0] = P.metal[0]; o[1] = P.metal[1]; o[2] = P.metal[2]; shade(o, 0.93 + 0.1 * p.fine);
    if (gx < 0.05 || gz < 0.05) shade(o, 0.8);
    if (p.charger > 1.85) shade(o, 0.78);
  }
}

// Themes by map id (unknown maps fall back to the canyon).
const THEMES = { vortex: SANDSTONE, orbit: STATION, hive: HONEY, prism: GREENHOUSE, clover: HEDGE, bastion: CASTLE };
export function themeFor(m) { return THEMES[m.id] || SANDSTONE; }

// ---------------------------------------------------------------- geometry helpers
class Buf {
  constructor() { this.p = []; this.n = []; this.uv = []; this.c = []; }
  // V = [x, y, z, nx, ny, nz, u, v, r, g, b]; wanted = rough outward normal used to fix the winding
  tri(A, B, C, wx, wy, wz) {
    const ux = B[0] - A[0], uy = B[1] - A[1], uz = B[2] - A[2], vx = C[0] - A[0], vy = C[1] - A[1], vz = C[2] - A[2];
    const cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
    if (cx * wx + cy * wy + cz * wz < 0) { const t = B; B = C; C = t; }
    for (const V of [A, B, C]) {
      this.p.push(V[0], V[1], V[2]); this.n.push(V[3], V[4], V[5]); this.uv.push(V[6], V[7]); this.c.push(V[8], V[9], V[10]);
    }
  }
  geometry() {
    const g = new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(this.p, 3));
    g.setAttribute('normal', new THREE.Float32BufferAttribute(this.n, 3));
    g.setAttribute('uv', new THREE.Float32BufferAttribute(this.uv, 2));
    g.setAttribute('color', new THREE.Float32BufferAttribute(this.c, 3));
    g.computeBoundingSphere();
    return g;
  }
}
function faceNormal(A, B, C, up) {
  const ux = B[0] - A[0], uy = B[1] - A[1], uz = B[2] - A[2], vx = C[0] - A[0], vy = C[1] - A[1], vz = C[2] - A[2];
  let nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
  if (nx * up[0] + ny * up[1] + nz * up[2] < 0) { nx = -nx; ny = -ny; nz = -nz; }
  const l = Math.hypot(nx, ny, nz) || 1;
  return [nx / l, ny / l, nz / l];
}
// Concatenate non-indexed copies of geometries (position + normal only), each placed by a matrix.
function merge(parts) {
  const p = [], n = [];
  const v = new THREE.Vector3(), nm = new THREE.Matrix3();
  for (const [geo, mat] of parts) {
    const g = geo.index ? geo.toNonIndexed() : geo;
    nm.getNormalMatrix(mat);
    const P = g.attributes.position, N = g.attributes.normal;
    for (let i = 0; i < P.count; i++) {
      v.fromBufferAttribute(P, i).applyMatrix4(mat); p.push(v.x, v.y, v.z);
      v.fromBufferAttribute(N, i).applyMatrix3(nm).normalize(); n.push(v.x, v.y, v.z);
    }
  }
  const out = new THREE.BufferGeometry();
  out.setAttribute('position', new THREE.Float32BufferAttribute(p, 3));
  out.setAttribute('normal', new THREE.Float32BufferAttribute(n, 3));
  return out;
}
const M4 = (x = 0, y = 0, z = 0, sx = 1, sy = 1, sz = 1, ry = 0, rx = 0) =>
  new THREE.Matrix4().compose(new THREE.Vector3(x, y, z), new THREE.Quaternion().setFromEuler(new THREE.Euler(rx, ry, 0)), new THREE.Vector3(sx, sy, sz));

// ---------------------------------------------------------------- ground
function groundTexture(m, G, theme, seed, layout) {
  const { W, H, solid, glass, island } = G;
  const w = W * PX, h = H * PX;
  const c = canvas(w, h), g = c.getContext('2d'), img = g.createImageData(w, h), data = img.data;
  const cut = theme.wall.chamfer;
  const isIsland = (x, y) => x >= 0 && y >= 0 && x < W && y < H && island[y * W + x] === 1;
  const fps = new Map();
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    if (!island[y * W + x]) continue;
    const fp = cellFootprint(x, y, isIsland, cut);
    if (fp.cutAt.some(Boolean)) fps.set(y * W + x, fp);
  }
  // low-frequency fields sampled 4x per cell, then interpolated per pixel
  const S = 4, FW = W * S + 1, FH = H * S + 1, macro = new Float32Array(FW * FH), mid = new Float32Array(FW * FH);
  for (let j = 0; j < FH; j++) for (let i = 0; i < FW; i++) {
    macro[j * FW + i] = fbm(i / S * 0.11, j / S * 0.11, seed + 1, 4);
    mid[j * FW + i] = fbm(i / S * 0.55, j / S * 0.55, seed + 2, 3);
  }
  const field = (F, x, z) => {
    const fx = x * S, fz = z * S, i = Math.min(FW - 2, Math.floor(fx)), j = Math.min(FH - 2, Math.floor(fz)), tx = fx - i, tz = fz - j;
    const a = F[j * FW + i], b = F[j * FW + i + 1], cc = F[(j + 1) * FW + i], d = F[(j + 1) * FW + i + 1];
    return a + (b - a) * tx + (cc - a) * tz + (a - b - cc + d) * tx * tz;
  };
  const segs = [];
  for (const pts of layout.tracks) for (let i = 0; i < pts.length - 1; i++) segs.push([pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]]);
  const blockAt = (x, y) => (x < 0 || y < 0 || x >= W || y >= H) ? 0 : (solid[y * W + x] ? 1 : glass[y * W + x] ? 0.5 : 0);
  const p = { seed, x: 0, z: 0, macro: 0, mid: 0, fine: 0, grain: 0, road: 9, trackOff: 0, plaza: 9, plazaR: 9, plazaDx: 0, plazaDz: 0, base: 9, charger: 9, wallDist: 9, wallNear: 0 };
  const o = [0, 0, 0];
  const [pcx, pcz] = layout.center;
  for (let py = 0; py < h; py++) {
    const z = (py + 0.5) / PX, cy = Math.floor(z), fz = z - cy;
    for (let px = 0; px < w; px++) {
      const x = (px + 0.5) / PX, cx = Math.floor(x), fx = x - cx, ci = cy * W + cx, k = (py * w + px) * 4;
      if (!island[ci] || (fps.has(ci) && !inFootprint(fps.get(ci), x, z))) { data[k + 3] = 0; continue; }
      // distance to the nearest wall (glass counts half), for contact shadow and mulch borders
      let wd = 9, ao = 0;
      for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
        const b = blockAt(cx + dx, cy + dy); if (!b) continue;
        const ex = dx < 0 ? fx : dx > 0 ? 1 - fx : 0, ez = dy < 0 ? fz : dy > 0 ? 1 - fz : 0;
        const d = (dx || dy) ? Math.hypot(ex, ez) : 0;
        if (b === 1) wd = Math.min(wd, d);
        ao = Math.max(ao, b * (1 - smoothstep(0, 0.7, d)));
      }
      let road = 9, off = 0;
      for (const [ax, az, bx, bz] of segs) {
        const vx = bx - ax, vz = bz - az, L2 = vx * vx + vz * vz;
        const t = Math.max(-0.2, Math.min(1.2, ((x - ax) * vx + (z - az) * vz) / L2));
        const qx = ax + vx * t, qz = az + vz * t, d = Math.hypot(x - qx, z - qz);
        if (d < road) { road = d; off = ((x - ax) * vz - (z - az) * vx) / Math.sqrt(L2); }
      }
      let base = 9, charger = 9;
      for (const [bx, bz] of layout.bases) base = Math.min(base, Math.hypot(x - bx, z - bz));
      for (const [bx, bz] of layout.chargers) charger = Math.min(charger, Math.hypot(x - bx, z - bz));
      p.x = x; p.z = z;
      p.macro = field(macro, x, z); p.mid = field(mid, x, z);
      p.fine = hash3(px >> 1, py >> 1, seed + 3); p.grain = hash3(px, py, seed + 4) * 2 - 1;
      p.road = road - ROAD_HALF; p.trackOff = off;
      p.plazaDx = x - pcx; p.plazaDz = z - pcz; p.plazaR = Math.hypot(p.plazaDx, p.plazaDz); p.plaza = p.plazaR;
      p.base = base; p.charger = charger; p.wallDist = wd; p.wallNear = 1 - smoothstep(0, 1, wd);
      theme.ground(o, p);
      const k2 = 1 - 0.36 * ao;
      data[k] = Math.max(0, Math.min(255, o[0] * k2)); data[k + 1] = Math.max(0, Math.min(255, o[1] * k2));
      data[k + 2] = Math.max(0, Math.min(255, o[2] * k2)); data[k + 3] = 255;
    }
  }
  g.putImageData(img, 0, 0);
  const t = texOf(c, false);
  t.generateMipmaps = true;
  t.minFilter = THREE.LinearMipmapLinearFilter;
  return t;
}

// ---------------------------------------------------------------- walls
function wallHeightFn(G, w, seed) {
  const { W, H, solid } = G;
  const isSolid = (x, y) => x >= 0 && y >= 0 && x < W && y < H && solid[y * W + x] === 1;
  return (x, z, kind) => {
    let h = w.base + w.amp * (fbm(x * w.freq, z * w.freq, seed + 41, 3) - 0.5) * 2;
    if (kind === 'center') return h + w.crown;
    if (kind === 'corner') {
      const xi = Math.round(x), zi = Math.round(z);
      const inner = isSolid(xi - 1, zi - 1) && isSolid(xi, zi - 1) && isSolid(xi - 1, zi) && isSolid(xi, zi);
      return inner ? h : h - w.shoulder;
    }
    return h - w.shoulder;   // a trimmed-corner point is always on the outline
  };
}

function buildWalls(G, theme, seed) {
  const { W, H, solid, glass } = G, w = theme.wall;
  const isSolid = (x, y) => x >= 0 && y >= 0 && x < W && y < H && solid[y * W + x] === 1;
  const blocks = (x, y) => x >= 0 && y >= 0 && x < W && y < H && (solid[y * W + x] === 1 || glass[y * W + x] === 1);
  const hAt = wallHeightFn(G, w, seed);
  const side = new Buf(), top = new Buf(), trim = new Buf(), tops = [], merlons = [];
  const copeCol = w.coping ? new THREE.Color(w.coping.color) : null;
  const eps = 1e-4;
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    if (!solid[y * W + x]) continue;
    const fp = cellFootprint(x, y, isSolid, w.chamfer, blocks);
    const tint = 0.92 + hash3(x, y, seed + 51) * 0.14;
    const pts = fp.pts.map(([px, pz]) => {
      const onGrid = Math.abs(px - Math.round(px)) < eps && Math.abs(pz - Math.round(pz)) < eps;
      return [px, hAt(px, pz, onGrid ? 'corner' : 'cut'), pz];
    });
    const cx = x + 0.5, cz = y + 0.5, ch = hAt(cx, cz, 'center');
    tops.push([cx, ch, cz]);
    // interior points face up; outline points lean toward the open side, so outlines read as rounded shoulders
    const lean = (p, onGrid) => {
      let dx = 0, dz = 0;
      if (onGrid) {
        const xi = Math.round(p[0]), zi = Math.round(p[2]);
        for (const [ox, oz] of [[-1, -1], [0, -1], [-1, 0], [0, 0]]) if (!isSolid(xi + ox, zi + oz)) { dx += xi + ox + 0.5 - p[0]; dz += zi + oz + 0.5 - p[2]; }
      } else { dx = p[0] - cx; dz = p[2] - cz; }
      const l = Math.hypot(dx, dz);
      if (l < 1e-6) return [0, 1, 0];
      const n = [dx / l * w.lean, 1, dz / l * w.lean], L = Math.hypot(n[0], n[1], n[2]);
      return [n[0] / L, n[1] / L, n[2] / L];
    };
    const grid = fp.pts.map(([px, pz]) => Math.abs(px - Math.round(px)) < eps && Math.abs(pz - Math.round(pz)) < eps);
    const tc = (p, n) => [p[0], p[1], p[2], n[0], n[1], n[2], p[0] / w.topWorld, p[2] / w.topWorld, tint, tint, tint];
    const C = [cx, ch, cz], up = [0, 1, 0];
    for (let i = 0; i < pts.length; i++) {
      const j = (i + 1) % pts.length;
      top.tri(tc(C, up), tc(pts[i], lean(pts[i], grid[i])), tc(pts[j], lean(pts[j], grid[j])), 0, 1, 0);
    }
    // sides on exposed edges, darker toward the ground
    fp.edges.forEach((e, i) => {
      if (!e.exposed) return;
      const a = pts[i], b = pts[(i + 1) % pts.length];
      const dx = b[0] - a[0], dz = b[2] - a[2], L = Math.hypot(dx, dz) || 1;
      const nx = dz / L, nz = -dx / L;           // outward (see terrain_grid.js footprint orientation)
      const ua = (a[0] * dx + a[2] * dz) / L / w.sideWorld, ub = (b[0] * dx + b[2] * dz) / L / w.sideWorld;
      const lo = 1 - w.sideAO, y0 = -0.02;
      const V = (p, y, u, k) => [p[0], y, p[2], nx, 0, nz, u, y / w.sideWorld, k * tint, k * tint, k * tint];
      const A = V(a, y0, ua, lo), B = V(b, y0, ub, lo), C = V(b, b[1], ub, 1), D = V(a, a[1], ua, 1);
      // mid ring keeps the contact darkening near the ground only
      const am = V(a, Math.min(0.55, a[1] * 0.5), ua, 0.97), bm = V(b, Math.min(0.55, b[1] * 0.5), ub, 0.97);
      side.tri(A, B, bm, nx, 0, nz); side.tri(A, bm, am, nx, 0, nz);
      side.tri(am, bm, C, nx, 0, nz); side.tri(am, C, D, nx, 0, nz);
      if (w.coping) {
        // capping stones along the outline, inside the cell
        const { inset, rise } = w.coping, lift = e.side === 'e' || e.side === 'w' ? 0.003 : 0;
        const ai = [a[0] - nx * inset, a[1], a[2] - nz * inset], bi = [b[0] - nx * inset, b[1], b[2] - nz * inset];
        const T = (pt, y, n, k = 1) => [pt[0], y, pt[2], n[0], n[1], n[2], 0, 0, copeCol.r * k, copeCol.g * k, copeCol.b * k];
        const ya = a[1] + rise + lift, yb = b[1] + rise + lift, up = [0, 1, 0], out = [nx, 0, nz], inn = [-nx, 0, -nz];
        trim.tri(T(a, ya, up), T(b, yb, up), T(bi, yb, up), 0, 1, 0); trim.tri(T(a, ya, up), T(bi, yb, up), T(ai, ya, up), 0, 1, 0);
        trim.tri(T(a, a[1] - 0.07, out, 0.9), T(b, b[1] - 0.07, out, 0.9), T(b, yb, out, 0.9), nx, 0, nz); trim.tri(T(a, a[1] - 0.07, out, 0.9), T(b, yb, out, 0.9), T(a, ya, out, 0.9), nx, 0, nz);
        trim.tri(T(ai, a[1], inn, 0.8), T(bi, b[1], inn, 0.8), T(bi, yb, inn, 0.8), -nx, 0, -nz); trim.tri(T(ai, a[1], inn, 0.8), T(bi, yb, inn, 0.8), T(ai, ya, inn, 0.8), -nx, 0, -nz);
      }
      if (w.merlons && e.side !== 'cut') merlons.push([(a[0] + b[0]) / 2 - nx * 0.13, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2 - nz * 0.13, e.side === 'e' || e.side === 'w']);
    });
  }
  const sideTex = texOf(w.side(seed)), topTex = texOf(w.top(seed));
  const sideMat = new THREE.MeshStandardMaterial({ map: sideTex, vertexColors: true, roughness: 0.92, metalness: 0 });
  if (w.emissive) { sideMat.emissiveMap = texOf(w.emissive(seed)); sideMat.emissive = new THREE.Color('#ffffff'); sideMat.emissiveIntensity = 0.85; }
  const sideMesh = new THREE.Mesh(side.geometry(), sideMat);
  const topMesh = new THREE.Mesh(top.geometry(), new THREE.MeshStandardMaterial({ map: topTex, vertexColors: true, roughness: 0.95, metalness: 0 }));
  const meshes = [sideMesh, topMesh];
  if (w.coping) meshes.push(new THREE.Mesh(trim.geometry(), new THREE.MeshStandardMaterial({ vertexColors: true, roughness: 0.85 })));
  if (merlons.length) {
    const mm = new THREE.InstancedMesh(new THREE.BoxGeometry(0.44, 0.3, 0.26), new THREE.MeshStandardMaterial({ map: sideTex, color: '#d8d4cc', roughness: 0.92 }), merlons.length);
    const d = new THREE.Object3D();
    merlons.forEach(([x, y, z, alongZ], i) => { d.position.set(x, y + 0.14, z); d.rotation.set(0, alongZ ? Math.PI / 2 : 0, 0); d.updateMatrix(); mm.setMatrixAt(i, d.matrix); });
    meshes.push(mm);
  }
  for (const mm of meshes) { mm.castShadow = true; mm.receiveShadow = true; }
  return { meshes, tops };
}

// ---------------------------------------------------------------- glass
function buildGlass(G, theme) {
  const { W, H, glass } = G, cells = [];
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) if (glass[y * W + x]) cells.push([x, y]);
  const group = new THREE.Group();
  if (!cells.length) return group;
  const isGlass = (x, y) => x >= 0 && y >= 0 && x < W && y < H && glass[y * W + x] === 1;
  const GH = 1.42;
  // glass stays cyan on every map: it is the gameplay cue for "blocks movement, not sight"
  const streaks = canvas(64), sg = streaks.getContext('2d');
  sg.fillStyle = '#9fe6ff'; sg.fillRect(0, 0, 64, 64);
  sg.fillStyle = 'rgba(255,255,255,0.75)';
  for (const [x0, wdt] of [[10, 7], [22, 3], [44, 9]]) { sg.beginPath(); sg.moveTo(x0, 64); sg.lineTo(x0 + wdt, 64); sg.lineTo(x0 + wdt + 26, 0); sg.lineTo(x0 + 26, 0); sg.fill(); }
  const paneTex = texOf(streaks, false);
  const pane = new THREE.InstancedMesh(new THREE.BoxGeometry(0.94, GH - 0.14, 0.94),
    new THREE.MeshStandardMaterial({ map: paneTex, color: '#b8ecff', emissive: '#0ea5e9', emissiveIntensity: 0.28, transparent: true, opacity: 0.5, roughness: 0.1, metalness: 0.05, depthWrite: false }), cells.length);
  const sill = new THREE.InstancedMesh(new THREE.BoxGeometry(1, 0.16, 1), new THREE.MeshStandardMaterial({ color: theme.glass.sill, roughness: 0.9 }), cells.length);
  const dummy = new THREE.Object3D();
  const rails = [], posts = [];
  cells.forEach(([x, y], i) => {
    dummy.position.set(x + 0.5, 0.14 + (GH - 0.14) / 2, y + 0.5); dummy.scale.set(1, 1, 1); dummy.updateMatrix(); pane.setMatrixAt(i, dummy.matrix);
    dummy.position.set(x + 0.5, 0.08, y + 0.5); dummy.updateMatrix(); sill.setMatrixAt(i, dummy.matrix);
    // frames sit just inside the cell: rails along exposed sides, posts at their ends
    const t = 0.035, sides = [[0, -1, x + 0.5, y + t, 0], [0, 1, x + 0.5, y + 1 - t, 0], [-1, 0, x + t, y + 0.5, 1], [1, 0, x + 1 - t, y + 0.5, 1]];
    const mine = new Set();
    for (const [dx, dy, rx, rz, vert] of sides) {
      if (isGlass(x + dx, y + dy)) continue;
      rails.push([rx, rz, vert]);
      for (const end of [0, 1]) {
        const px = vert ? rx : x + (end ? 1 - t : t), pz = vert ? y + (end ? 1 - t : t) : rz, key = px.toFixed(3) + ',' + pz.toFixed(3);
        if (!mine.has(key)) { mine.add(key); posts.push([px, pz]); }
      }
    }
  });
  const frameMat = new THREE.MeshStandardMaterial({ color: theme.glass.frame, roughness: 0.6, metalness: 0.15 });
  const rail = new THREE.InstancedMesh(new THREE.BoxGeometry(0.99, 0.07, 0.07), frameMat, rails.length);
  rails.forEach(([rx, rz, vert], i) => {
    dummy.position.set(rx, GH, rz); dummy.rotation.set(0, vert ? Math.PI / 2 : 0, 0); dummy.updateMatrix(); rail.setMatrixAt(i, dummy.matrix);
  });
  const post = new THREE.InstancedMesh(new THREE.BoxGeometry(0.06, GH, 0.06), frameMat, posts.length);
  dummy.rotation.set(0, 0, 0);
  posts.forEach(([px, pz], i) => { dummy.position.set(px, GH / 2, pz); dummy.updateMatrix(); post.setMatrixAt(i, dummy.matrix); });
  sill.castShadow = sill.receiveShadow = true; rail.castShadow = true; post.castShadow = true;
  group.add(sill, pane, rail, post);
  return group;
}

// ---------------------------------------------------------------- island rock
function buildCliff(m, G, theme, seed) {
  const { W, H, island } = G;
  const depth = islandDepth(m, G.outside);
  const isIsland = (x, y) => x >= 0 && y >= 0 && x < W && y < H && island[y * W + x] === 1;
  const dOf = (x, y) => (isIsland(x, y) ? depth[y * W + x] : 0);
  const deepAt = (d) => 0.9 + Math.min(9, d * 0.62);
  const jitter = (x, z, d) => (fbm(x * 0.33, z * 0.33, seed + 71, 3) - 0.5) * 3.2 * Math.min(1, d / 5) + (vnoise(x * 1.7, z * 1.7, seed + 72) - 0.5) * 0.5;
  const depthAt = (x, z, kind) => {
    if (kind === 'corner') {
      const xi = Math.round(x), zi = Math.round(z);
      const d = (dOf(xi - 1, zi - 1) + dOf(xi, zi - 1) + dOf(xi - 1, zi) + dOf(xi, zi)) / 4;
      return deepAt(d) + jitter(x, z, d);
    }
    return 0.8;   // trimmed rim corner
  };
  const C = theme.cliff, buf = new Buf(), eps = 1e-4, LIP = 0.32;
  const col = (y, dd) => {
    if (y > -LIP) return C.lip.map((v) => v / 255);
    const t = Math.min(1, (-y - LIP) / 7);
    const o = mixInto([0, 0, 0], y > -LIP - 0.5 ? C.soil : C.rock, C.deep, t);
    return o.map((v) => v / 255);
  };
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    if (!island[y * W + x]) continue;
    const fp = cellFootprint(x, y, isIsland, theme.wall.chamfer);
    const pts = fp.pts.map(([px, pz]) => {
      const onGrid = Math.abs(px - Math.round(px)) < eps && Math.abs(pz - Math.round(pz)) < eps;
      return [px, -depthAt(px, pz, onGrid ? 'corner' : 'cut'), pz];
    });
    const d = depth[y * W + x], cx = x + 0.5, cz = y + 0.5;
    const C0 = [cx, -(deepAt(d) + jitter(cx, cz, d) + (hash3(x, y, seed + 73) - 0.3) * 0.9), cz];
    for (let i = 0; i < pts.length; i++) {
      const a = pts[i], b = pts[(i + 1) % pts.length];
      const n = faceNormal(C0, a, b, [0, -1, 0]);
      const V = (p) => { const c = col(p[1], d); const k = 0.62; return [p[0], p[1], p[2], n[0], n[1], n[2], p[0] / 3, p[2] / 3, c[0] * k, c[1] * k, c[2] * k]; };
      buf.tri(V(C0), V(a), V(b), 0, -1, 0);
    }
    fp.edges.forEach((e, i) => {
      if (!e.exposed) return;
      const a = pts[i], b = pts[(i + 1) % pts.length];
      const dx = b[0] - a[0], dz = b[2] - a[2], L = Math.hypot(dx, dz) || 1, nx = dz / L, nz = -dx / L;
      const u = (p) => (p[0] * dx + p[2] * dz) / L / 3;
      const V = (p, yy) => { const c = col(yy); return [p[0], yy, p[2], nx, 0, nz, u(p), yy / 3, c[0], c[1], c[2]]; };
      const la = Math.max(a[1], -LIP), lb = Math.max(b[1], -LIP);
      buf.tri(V(a, 0.001), V(b, 0.001), V(b, lb), nx, 0, nz); buf.tri(V(a, 0.001), V(b, lb), V(a, la), nx, 0, nz);
      buf.tri(V(a, la), V(b, lb), V(b, b[1]), nx, 0, nz); buf.tri(V(a, la), V(b, b[1]), V(a, a[1]), nx, 0, nz);
    });
  }
  const tex = texOf(pixelTile(128, (u, v, o) => { const n = fbm(u * 8, v * 8, seed + 81, 3, 8); o[0] = o[1] = o[2] = 200 + n * 55; }));
  const mesh = new THREE.Mesh(buf.geometry(), new THREE.MeshStandardMaterial({ map: tex, vertexColors: true, roughness: 0.95, flatShading: true }));
  mesh.receiveShadow = true;
  return mesh;
}

// ---------------------------------------------------------------- props
// Every prop sits on a wall top (scaled with the wall layer in broadcast mode) or in the sky around the island.
class PropSet {
  constructor(geo, mat, items, onWall = true) {
    this.items = items; this.onWall = onWall;
    this.mesh = new THREE.InstancedMesh(geo, mat, Math.max(1, items.length));
    this.mesh.count = items.length;
    this.mesh.castShadow = true; this.mesh.receiveShadow = true;
    items.forEach((it, i) => it.color && this.mesh.setColorAt(i, new THREE.Color(it.color)));
    this.apply(1);
  }
  apply(scaleY) {
    const d = new THREE.Object3D();
    this.items.forEach((it, i) => {
      d.position.set(it.x, (this.onWall ? it.y * scaleY : it.y) + (it.lift || 0), it.z);
      d.rotation.set(it.rx || 0, it.ry || 0, 0); d.scale.set(it.sx || 1, it.sy || 1, it.sz || 1); d.updateMatrix();
      this.mesh.setMatrixAt(i, d.matrix);
    });
    this.mesh.instanceMatrix.needsUpdate = true;
  }
}

function shrubGeometry() {
  const parts = [];
  for (let k = 0; k < 4; k++) {
    const a = k * 1.9, r = k ? 0.13 : 0;
    parts.push([new THREE.IcosahedronGeometry(k ? 0.16 : 0.2, 0), M4(Math.cos(a) * r, 0.12 + (k ? 0.02 : 0.08), Math.sin(a) * r)]);
  }
  return merge(parts);
}
function tuftGeometry() {
  const parts = [];
  for (let k = 0; k < 6; k++) {
    const a = k * 2.4, r = 0.05 + (k % 3) * 0.03;
    parts.push([new THREE.ConeGeometry(0.035, 0.22 + (k % 2) * 0.08, 3), M4(Math.cos(a) * r, 0.11, Math.sin(a) * r, 1, 1, 1, 0, (k % 2 ? 0.25 : -0.25))]);
  }
  return merge(parts);
}
function flowerGeometry() {
  const parts = [];
  for (let k = 0; k < 5; k++) {
    const a = k * 1.26, r = k ? 0.09 : 0;
    parts.push([new THREE.IcosahedronGeometry(0.055, 0), M4(Math.cos(a) * r, 0.05, Math.sin(a) * r)]);
  }
  return merge(parts);
}

function ventGeometry() {
  return merge([[new THREE.BoxGeometry(0.38, 0.14, 0.38), M4(0, 0.07, 0)], [new THREE.BoxGeometry(0.3, 0.05, 0.3), M4(0, 0.165, 0)]]);
}
function antennaGeometry() {
  return merge([[new THREE.CylinderGeometry(0.025, 0.035, 0.62, 6), M4(0, 0.31, 0)], [new THREE.SphereGeometry(0.06, 8, 6), M4(0, 0.64, 0)],
    [new THREE.BoxGeometry(0.22, 0.05, 0.22), M4(0, 0.025, 0)]]);
}
// kind: [geometry factory, flat shading, item shape (rnd -> partial item), wanted offset from the cell centre]
const PROP_KINDS = {
  boulder: [() => new THREE.IcosahedronGeometry(0.32, 0), true, (r) => ({ sx: 0.9 + r() * 0.5, sy: 0.55 + r() * 0.4, sz: 0.8 + r() * 0.5, dy: -0.06 }), 0.3],
  rubble: [() => new THREE.IcosahedronGeometry(0.16, 0), true, (r) => ({ sx: 0.8 + r() * 0.6, sy: 0.6 + r() * 0.4, sz: 0.8 + r() * 0.6, dy: -0.02 }), 0.5],
  shrub: [shrubGeometry, true, (r) => ({ sx: 0.8 + r() * 0.6, sy: 0.7 + r() * 0.5, sz: 0.8 + r() * 0.6, dy: -0.04 }), 0.4],
  tuft: [tuftGeometry, true, (r) => ({ sx: 1, sy: 0.8 + r() * 0.6, sz: 1, dy: -0.05 }), 0.5],
  flower: [flowerGeometry, false, () => ({ dy: -0.06 }), 0.5],
  ball: [() => new THREE.SphereGeometry(0.34, 12, 9), false, () => ({ dy: -0.05 }), 0],
  vent: [ventGeometry, false, () => ({ dy: 0 }), 0.15],
  antenna: [antennaGeometry, false, () => ({ dy: 0 }), 0.2],
};
// theme.props: [[kind, cumulative chance, colours, interior cells only]], one roll per wall cell
function buildProps(G, theme, seed, tops) {
  const { W, H, solid } = G;
  const isSolid = (x, y) => x >= 0 && y >= 0 && x < W && y < H && solid[y * W + x] === 1;
  const interior = (x, y) => isSolid(x - 1, y) && isSolid(x + 1, y) && isSolid(x, y - 1) && isSolid(x, y + 1);
  const lists = theme.props.map(() => []);
  const geos = theme.props.map(([kind]) => PROP_KINDS[kind][0]());
  const radius = geos.map((g) => { const P = g.attributes.position; let r = 0; for (let i = 0; i < P.count; i++) r = Math.max(r, Math.hypot(P.getX(i), P.getZ(i))); return r; });
  tops.forEach(([x, y, z]) => {
    const cx = Math.floor(x), cz = Math.floor(z);
    let salt = 200;
    const r = () => hash3(cx, cz, seed + salt++);
    const roll = r(), k = theme.props.findIndex(([, chance, , inner]) => roll < chance && (!inner || interior(cx, cz)));
    if (k < 0) return;
    const [kind, , colours] = theme.props[k], [, , shape, spread] = PROP_KINDS[kind], it = shape(r);
    const rad = radius[k] * Math.max(it.sx || 1, it.sz || 1), room = Math.max(0, Math.min(spread / 2, 0.47 - rad));
    lists[k].push({ ...it, rad, x: x + (r() * 2 - 1) * room, y: y + (it.dy || 0), z: z + (r() * 2 - 1) * room, ry: r() * 6.28, color: colours[Math.floor(r() * colours.length)] });
  });
  return theme.props.map(([kind], k) => {
    const flat = PROP_KINDS[kind][1], geo = () => geos[k];
    return new PropSet(geo(), new THREE.MeshStandardMaterial({ color: '#ffffff', roughness: 0.88, metalness: kind === 'vent' || kind === 'antenna' ? 0.4 : 0, flatShading: flat }), lists[k]);
  });
}

// Small floating rocks around the main island: lumpy, with a cap in the island's ground colour.
function isletGeometry(seed, cap, rock) {
  const g = new THREE.IcosahedronGeometry(1, 1), P = g.attributes.position, cols = [];
  const v = new THREE.Vector3();
  for (let i = 0; i < P.count; i++) {
    v.fromBufferAttribute(P, i);
    const k = 0.78 + 0.44 * hash3(Math.round(v.x * 50), Math.round(v.y * 50) * 7 + Math.round(v.z * 50), seed);
    v.multiplyScalar(k);
    v.y = v.y > 0.1 ? 0.1 + (v.y - 0.1) * 0.18 : v.y * 1.7;
    P.setXYZ(i, v.x, v.y, v.z);
  }
  g.computeVertexNormals();
  for (let i = 0; i < P.count; i += 3) {
    const top = Math.min(P.getY(i), P.getY(i + 1), P.getY(i + 2)) > 0.02;
    const c = top ? cap : rock;
    for (let j = 0; j < 3; j++) cols.push(c[0] / 255, c[1] / 255, c[2] / 255);
  }
  g.setAttribute('color', new THREE.Float32BufferAttribute(cols, 3));
  return g;
}
function buildIslets(m, G, theme, seed) {
  const group = new THREE.Group(), W = m.width, H = m.height, C = theme.cliff;
  const mat = new THREE.MeshStandardMaterial({ vertexColors: true, roughness: 0.95, flatShading: true });
  const geos = [0, 1, 2].map((k) => isletGeometry(seed + k * 17, C.lip, C.rock));
  for (let i = 0; i < 10; i++) {
    const a = (i / 10) * Math.PI * 2 + hash3(i, 1, seed) * 0.4, d = Math.max(W, H) * (0.68 + hash3(i, 2, seed) * 0.2);
    const r = 0.8 + hash3(i, 3, seed) * 1.4;
    const mesh = new THREE.Mesh(geos[i % 3], mat);
    mesh.scale.set(r, r, r);
    mesh.position.set(W / 2 + Math.cos(a) * d, -5 - hash3(i, 4, seed) * 8, H / 2 + Math.sin(a) * d);
    mesh.rotation.y = hash3(i, 5, seed) * 6.28;
    mesh.castShadow = true;
    group.add(mesh);
  }
  return group;
}

// ---------------------------------------------------------------- tracks
// A rail line per team: steel rails on team-coloured sleepers, a glowing centre strip and a buffer stop.
export function buildTrack(points, teamHex) {
  const g = new THREE.Group(), team = new THREE.Color(teamHex);
  const sleeperCol = new THREE.Color('#5c4636').lerp(team, 0.55);
  const segs = [];
  let total = 0;
  for (let i = 0; i < points.length - 1; i++) {
    const [x0, z0] = points[i], [x1, z1] = points[i + 1], len = Math.hypot(x1 - x0, z1 - z0);
    segs.push({ x0, z0, x1, z1, len, ang: Math.atan2(x1 - x0, z1 - z0) }); total += len;
  }
  const steel = new THREE.MeshStandardMaterial({ color: '#c9d1d8', metalness: 0.7, roughness: 0.35 });
  const strip = new THREE.MeshStandardMaterial({ color: team, emissive: team, emissiveIntensity: 0.55, roughness: 0.6 });
  const n = Math.max(1, Math.floor(total / 0.55));
  const sleepers = new THREE.InstancedMesh(new THREE.BoxGeometry(0.98, 0.06, 0.2), new THREE.MeshStandardMaterial({ color: sleeperCol, roughness: 0.85 }), n);
  const d = new THREE.Object3D();
  let k = 0;
  for (const s of segs) {
    for (const off of [-0.3, 0.3]) {
      const rail = new THREE.Mesh(new THREE.BoxGeometry(0.07, 0.08, s.len + 0.2), steel);
      rail.position.set((s.x0 + s.x1) / 2 + Math.cos(s.ang) * off, 0.1, (s.z0 + s.z1) / 2 - Math.sin(s.ang) * off);
      rail.rotation.y = s.ang; rail.castShadow = true; g.add(rail);
    }
    const st = new THREE.Mesh(new THREE.BoxGeometry(0.12, 0.03, s.len + 0.2), strip);
    st.position.set((s.x0 + s.x1) / 2, 0.075, (s.z0 + s.z1) / 2); st.rotation.y = s.ang; g.add(st);
    for (let t = 0.25; t < s.len && k < n; t += 0.55, k++) {
      d.position.set(s.x0 + (s.x1 - s.x0) * t / s.len, 0.035, s.z0 + (s.z1 - s.z0) * t / s.len); d.rotation.set(0, s.ang, 0); d.updateMatrix();
      sleepers.setMatrixAt(k, d.matrix);
    }
  }
  sleepers.count = k; sleepers.receiveShadow = true;
  g.add(sleepers);
  const last = segs[segs.length - 1];
  const stop = new THREE.Group();
  const beam = new THREE.Mesh(new THREE.BoxGeometry(0.95, 0.14, 0.16), new THREE.MeshStandardMaterial({ color: team, emissive: team, emissiveIntensity: 0.35, roughness: 0.5 }));
  beam.position.y = 0.2;
  for (const off of [-0.32, 0.32]) {
    const post = new THREE.Mesh(new THREE.BoxGeometry(0.09, 0.22, 0.09), steel); post.position.set(off, 0.11, 0); stop.add(post);
  }
  const stripeMat = new THREE.MeshStandardMaterial({ color: '#1e293b', roughness: 0.5 });
  const stripe = new THREE.Mesh(new THREE.BoxGeometry(0.26, 0.15, 0.17), stripeMat); stripe.position.y = 0.2;
  stop.add(beam, stripe); stop.position.set(last.x1, 0, last.z1); stop.rotation.y = last.ang;
  beam.castShadow = true;
  g.add(stop);
  return g;
}

// ---------------------------------------------------------------- entry point
// layout: { tracks: [[x, z]...][], bases: [[x, z]], chargers: [[x, z]], center: [x, z] }
export function buildTerrain(m, layout) {
  const theme = themeFor(m), seed = seedOf(m.id), G = gridMasks(m);
  const root = new THREE.Group(), wallLayer = new THREE.Group();
  const floorGeo = new THREE.PlaneGeometry(m.width, m.height); floorGeo.rotateX(-Math.PI / 2);
  const floor = new THREE.Mesh(floorGeo, new THREE.MeshStandardMaterial({ map: groundTexture(m, G, theme, seed, layout), alphaTest: 0.5, roughness: 0.97, metalness: 0 }));
  floor.position.set(m.width / 2, 0, m.height / 2); floor.receiveShadow = true;
  root.add(floor, buildCliff(m, G, theme, seed), buildIslets(m, G, theme, seed));
  const walls = buildWalls(G, theme, seed);
  wallLayer.add(...walls.meshes, buildGlass(G, theme));
  root.add(wallLayer);
  const props = buildProps(G, theme, seed, walls.tops);
  for (const p of props) root.add(p.mesh);
  return {
    root, theme, outside: G.outside,
    setWallScale(s) { wallLayer.scale.y = s; for (const p of props) p.apply(s); },
    // opaque things that can hide a player from the camera
    blockers: () => [...walls.meshes, ...props.map((p) => p.mesh)],
    check: () => checkTerrain(G, wallLayer, props),
  };
}

// Every vertex of the walls, glass and trims must lie inside a wall or glass cell, and every prop must fit
// inside the wall cell it stands on. Returns { ok, checked, bad: [first problems] }.
export function checkTerrain(G, wallLayer, props) {
  const { W, H, solid, glass } = G, bad = [], eps = 1e-3;
  const blockedCell = (cx, cz) => cx >= 0 && cz >= 0 && cx < W && cz < H && (solid[cz * W + cx] || glass[cz * W + cx]);
  const inBlock = (x, z) => {
    for (const cx of new Set([Math.floor(x - eps), Math.floor(x + eps)])) for (const cz of new Set([Math.floor(z - eps), Math.floor(z + eps)])) {
      if (blockedCell(cx, cz) && x >= cx - eps && x <= cx + 1 + eps && z >= cz - eps && z <= cz + 1 + eps) return true;
    }
    return false;
  };
  let checked = 0;
  const v = new THREE.Vector3(), m4 = new THREE.Matrix4();
  wallLayer.updateMatrixWorld(true);
  wallLayer.traverse((o) => {
    if (!o.isMesh) return;
    const P = o.geometry.attributes.position, n = o.isInstancedMesh ? o.count : 1;
    for (let k = 0; k < n; k++) {
      if (o.isInstancedMesh) o.getMatrixAt(k, m4); else m4.identity();
      for (let i = 0; i < P.count; i++) {
        v.fromBufferAttribute(P, i).applyMatrix4(m4); checked++;
        if (!inBlock(v.x, v.z) && bad.length < 20) bad.push(`${o.isInstancedMesh ? 'instance' : 'mesh'} vertex at (${v.x.toFixed(3)}, ${v.z.toFixed(3)}) is outside every wall/glass cell`);
      }
    }
  });
  for (const p of props) for (const it of p.items) {
    checked++;
    const cx = Math.floor(it.x), cz = Math.floor(it.z), r = it.rad || 0;
    if (!solid[cz * W + cx] || it.x - r < cx - eps || it.x + r > cx + 1 + eps || it.z - r < cz - eps || it.z + r > cz + 1 + eps) {
      if (bad.length < 20) bad.push(`prop at (${it.x.toFixed(2)}, ${it.z.toFixed(2)}) r=${r.toFixed(2)} leaves wall cell (${cx}, ${cz})`);
    }
  }
  return { ok: bad.length === 0, checked, bad };
}
