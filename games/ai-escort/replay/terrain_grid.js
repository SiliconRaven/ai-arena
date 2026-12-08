// Grid helpers for the environment art (no three.js, so node tests can import them).
// The map grid decides everything: a wall is drawn only on a wall cell and only inside that cell. A corner is
// trimmed only where both side neighbours and the diagonal one are open, so a trimmed corner never opens a
// gap the engine would block, and nothing is drawn outside the cell it belongs to.

export const CHAMFER_MAX = 0.34;

export function seedOf(str) {
  let h = 2166136261;
  for (const ch of String(str)) { h ^= ch.codePointAt(0); h = Math.imul(h, 16777619); }
  return h >>> 0;
}

export function hash3(x, y, s) {
  let h = Math.imul(x | 0, 0x27d4eb2d) ^ Math.imul(y | 0, 0x165667b1) ^ Math.imul(s | 0, 0x9e3779b1);
  h = Math.imul(h ^ (h >>> 15), 0x85ebca6b);
  h = Math.imul(h ^ (h >>> 13), 0xc2b2ae35);
  return ((h ^ (h >>> 16)) >>> 0) / 4294967296;
}

const ease = (t) => t * t * (3 - 2 * t);
const wrap = (v, p) => (p ? ((v % p) + p) % p : v);

// Value noise in [0, 1]; with a period it tiles every `p` lattice steps.
export function vnoise(x, y, s, p = 0) {
  const xi = Math.floor(x), yi = Math.floor(y), fx = ease(x - xi), fy = ease(y - yi);
  const x0 = wrap(xi, p), x1 = wrap(xi + 1, p), y0 = wrap(yi, p), y1 = wrap(yi + 1, p);
  const a = hash3(x0, y0, s), b = hash3(x1, y0, s), c = hash3(x0, y1, s), d = hash3(x1, y1, s);
  return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

export function fbm(x, y, s, oct = 3, p = 0) {
  let v = 0, amp = 0.5, f = 1, norm = 0;
  for (let o = 0; o < oct; o++) {
    v += amp * vnoise(x * f, y * f, s + o * 101, p ? p * f : 0);
    norm += amp; amp *= 0.5; f *= 2;
  }
  return v / norm;
}

export function smoothstep(a, b, x) {
  const t = Math.min(1, Math.max(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

// Cells outside the playable island: solid cells with no floor or glass in their 8-neighbourhood that connect
// to the map border. They are open sky, so every arena shows its own silhouette.
export function islandOutside(m) {
  const W = m.width, H = m.height;
  const deep = new Uint8Array(W * H), out = new Uint8Array(W * H);
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    if (m.rows[y][x] !== '#') continue;
    let ok = 1;
    for (let dy = -1; dy <= 1 && ok; dy++) for (let dx = -1; dx <= 1; dx++) {
      const nx = x + dx, ny = y + dy;
      if (nx >= 0 && ny >= 0 && nx < W && ny < H && m.rows[ny][nx] !== '#') { ok = 0; break; }
    }
    deep[y * W + x] = ok;
  }
  const stack = [];
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    if ((x === 0 || y === 0 || x === W - 1 || y === H - 1) && deep[y * W + x]) { out[y * W + x] = 1; stack.push(y * W + x); }
  }
  while (stack.length) {
    const i = stack.pop(), x = i % W, y = (i / W) | 0;
    for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      const nx = x + dx, ny = y + dy, j = ny * W + nx;
      if (nx >= 0 && ny >= 0 && nx < W && ny < H && deep[j] && !out[j]) { out[j] = 1; stack.push(j); }
    }
  }
  return out;
}

// Steps from each island cell to the sky (multi-source BFS), used to shape the rock underneath.
export function islandDepth(m, outside) {
  const W = m.width, H = m.height, d = new Int16Array(W * H).fill(-1), q = [];
  for (let i = 0; i < W * H; i++) if (outside[i]) { d[i] = 0; q.push(i); }
  if (!q.length) { d.fill(6); return d; }
  for (let k = 0; k < q.length; k++) {
    const i = q[k], x = i % W, y = (i / W) | 0;
    for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      const nx = x + dx, ny = y + dy, j = ny * W + nx;
      if (nx >= 0 && ny >= 0 && nx < W && ny < H && d[j] < 0) { d[j] = d[i] + 1; q.push(j); }
    }
  }
  return d;
}

// solid: '#' on the island; glass: 'G'; island: every cell that is not sky.
export function gridMasks(m) {
  const W = m.width, H = m.height, outside = islandOutside(m);
  const solid = new Uint8Array(W * H), glass = new Uint8Array(W * H), island = new Uint8Array(W * H);
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    const i = y * W + x, ch = m.rows[y][x];
    island[i] = outside[i] ? 0 : 1;
    solid[i] = ch === '#' && !outside[i] ? 1 : 0;
    glass[i] = ch === 'G' ? 1 : 0;
  }
  return { W, H, outside, solid, glass, island };
}

const CORNERS = [[-1, -1], [1, -1], [1, 1], [-1, 1]];   // NW, NE, SE, SW (z grows southwards)

// Footprint of cell (x, y) as a clockwise-from-above outline. `inside(x, y)` says which cells belong to the
// shape; `blocks(x, y)` says which cells keep a corner square (default: the shape itself). Each edge carries
// `side`: 'n' | 'e' | 's' | 'w' for edges on the cell border, 'cut' for a trimmed corner.
export function cellFootprint(x, y, inside, cut, blocks = inside) {
  const x0 = x, x1 = x + 1, z0 = y, z1 = y + 1, c = Math.min(cut, CHAMFER_MAX);
  const cutAt = CORNERS.map(([dx, dy]) => c > 0 && !blocks(x + dx, y) && !blocks(x, y + dy) && !blocks(x + dx, y + dy));
  const pts = [];
  if (cutAt[0]) pts.push([x0, z0 + c], [x0 + c, z0]); else pts.push([x0, z0]);
  if (cutAt[1]) pts.push([x1 - c, z0], [x1, z0 + c]); else pts.push([x1, z0]);
  if (cutAt[2]) pts.push([x1, z1 - c], [x1 - c, z1]); else pts.push([x1, z1]);
  if (cutAt[3]) pts.push([x0 + c, z1], [x0, z1 - c]); else pts.push([x0, z1]);
  const edges = [];
  for (let i = 0; i < pts.length; i++) {
    const a = pts[i], b = pts[(i + 1) % pts.length];
    let side = 'cut';
    if (a[1] === z0 && b[1] === z0) side = 'n';
    else if (a[0] === x1 && b[0] === x1) side = 'e';
    else if (a[1] === z1 && b[1] === z1) side = 's';
    else if (a[0] === x0 && b[0] === x0) side = 'w';
    const nb = { n: [x, y - 1], e: [x + 1, y], s: [x, y + 1], w: [x - 1, y], cut: null }[side];
    edges.push({ a, b, side, exposed: side === 'cut' || !inside(nb[0], nb[1]) });
  }
  return { pts, edges, cutAt };
}

// Whether a point in world (x, z) is inside the trimmed footprint of cell (cx, cy).
export function inFootprint(fp, x, z) {
  let inside = true;
  const n = fp.pts.length;
  for (let i = 0; i < n; i++) {
    const a = fp.pts[i], b = fp.pts[(i + 1) % n];
    // clockwise from above in a z-down frame: the inside is on the right of each edge
    const cross = (b[0] - a[0]) * (z - a[1]) - (b[1] - a[1]) * (x - a[0]);
    if (cross < -1e-9) { inside = false; break; }
  }
  return inside;
}
