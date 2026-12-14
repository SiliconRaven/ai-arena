// Native AI Mech EP1 renderer by SiliconRaven, adapted from ai-arena-web for public replay.
import * as THREE from "three";
import {GLTFLoader} from "./vendor/GLTFLoader.js";
/** Team colours as in game.js: main, light (highlights), dark (shading). */
const TEAM = [
  {main: "#4fdcef", light: "#c4f6fd", dark: "#11495a"},
  {main: "#ffa04a", light: "#ffdcb6", dark: "#5e3112"},
];
/** Effect colours as in game.js, picked to stay apart from both team colours. */
const FX = {danger: "#ff4057", charge: "#fff3a6", stagger: "#b98bff", shield: "#dcfcff", hook: "#ffe28c",
            knife: "#f4f1e6", pulseblade: "#b8ff5a", pilebunker: "#ff6fae", lance: "#c7f0ff", baton: "#8f9dff",
            energy: "#8f9dff", slow: "#7dffc4", repair: "#7dff8a"};
const bladeColor = kind => FX[kind] || FX.knife;
const FONT = '"PingFang SC", "Microsoft YaHei", "Noto Sans CJK SC", system-ui, sans-serif';
const MONO = '"Cascadia Code", Consolas, monospace';
const PARTS_URL = new URL("./assets/mech/mech_parts.glb", import.meta.url);
const SKINS_URL = new URL("./assets/mech/skins.json", import.meta.url);
const SOCKET_OF = {weapon: "weapon", melee: "melee", module: "module", booster: "back", generator: "back"};
const NAMES = {light: "轻型", heavy: "重型", repeater: "连发炮", cannon: "重炮", shotgun: "霰弹", knife: "短刀",
  pulseblade: "脉冲重刀", grenade: "榴弹炮", pilebunker: "打桩机", lance: "突刺枪", baton: "电击棍", laser: "激光步枪",
  slowfield: "减速领域", hook: "钩爪", shield: "护盾", missile: "导弹", none: "空副槽",
  eco: "节能", burst: "爆发", regen: "快充", battery: "大电池"};
// Display values, not rules: covers have no height in the game, mechs stand 1.6 (heavy) to 2.0 (light) tall.
const COVER_HEIGHT = 1.5;
const SHOT_HEIGHT = 1.1;
const HEAD = {light: 1.98, heavy: 1.6};         // model heights with the antenna (build.py)
const ZONE_WALL = 2.2;
const FOV = 30;                                // vertical, degrees
const VIEWS = {top: 89.9, oblique: 55};        // camera elevation, degrees; exactly 90 has no "up" for the orbit
const PPU = window.innerWidth < 700 ? 20 : 32, MARGIN = 2;
// Gait of the biped (display values): arena units walked per full step cycle (both feet), how far a foot reaches
// ahead and behind, how high it lifts, how far the body dips; the hull's tracks use the true belt from the model.
const GAIT = {cycle: 2.4, reach: .36, lift: .2, dip: .05};                    // ground texture: pixels per arena unit, arena units around the field

export async function loadParts() {
  const gltf = await new GLTFLoader().loadAsync(PARTS_URL.href);
  const parts = new Map();
  gltf.scene.children.forEach(node => parts.set(node.name, node));
  let teamSource = null;
  gltf.scene.traverse(node => {
    if (!node.isMesh) return;
    node.castShadow = true;
    const m = node.material;
    if (m.name === "mech.team") teamSource = m;
    // Metal reflects only an environment, which this scene has none of: cap it so steel does not turn black.
    m.metalness = Math.min(m.metalness, .25);
    // Emissive strength 4-5 clips to white without tone mapping; at 1 a glowing part shows its own colour unlit.
    if (m.emissiveIntensity > 1) m.emissiveIntensity = 1;
  });
  // Contestants' skins (assets/mech/skins.json); without the file every mech keeps the plain colours.
  const skins = await fetch(SKINS_URL).then(r => r.ok ? r.json() : {skins: {}}, () => ({skins: {}}));
  const wreck = new THREE.MeshStandardMaterial({color: "#3a4048", roughness: .9});
  const team = TEAM.map(t => {
    const material = teamSource.clone();
    material.color.set(t.main);
    return material;
  });
  return {parts, team, wreck, skins: skins.skins || {}};
}

export function createScene(canvas,overlay,library) {
const keys = new URLSearchParams(), view={T:0,clean:false};
let R = null;
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const mix = (a, b, f) => a + (b - a) * f;
const ease = f => 1 - (1 - clamp(f, 0, 1)) ** 3;
const alphaHex = a => Math.round(clamp(a, 0, 1) * 255).toString(16).padStart(2, "0");
const stamp = t => {
  const secs = Math.max(0, t / R.rate);
  return Math.floor(secs / 60) + ":" + (secs % 60).toFixed(1).padStart(4, "0");
};

function latest(items, T, getTick) {
  let lo = 0, hi = items.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (getTick(items[mid]) <= T) lo = mid + 1;
    else hi = mid;
  }
  return lo - 1;
}

const aimOf = p => { const x = p?.dx ?? 0, y = p?.dy ?? 0; return x || y ? Math.atan2(y, x) : 0; };

/** Per-seat time spans (ticks [start, end)) of the timed states, as game.js: a cannon charge runs until the shot, a
    melee windup until the swing, and a stagger or the mech's destruction cuts any of them short. Hurt holds the hits
    and the burns (zone, slow field), whose damage is hit points lost. */
function spans(events, loadouts, rules) {
  const part = (group, id) => rules?.parts?.[group]?.[id] || {};
  const staggerTicks = rules?.impact?.stagger_ticks ?? 12;
  const seats = loadouts.map(() => ({charge: [], melee: [], shield: [], dash: [], stagger: [], pulled: [], fired: [], swings: [], hurt: []}));
  const outAt = loadouts.map(() => Infinity);
  for (const e of events) if (e.type === "out" && seats[e.seat]) outAt[e.seat] = Math.min(outAt[e.seat], e.tick);
  const cut = (seat, start, end, more = () => false) => {
    for (const e of events) {
      if (e.tick < start || (e.tick === start && e.type !== "stagger" && e.type !== "out")) continue;
      if (e.tick >= end) break;
      if ((e.type === "stagger" && e.target === seat) || (e.type === "out" && e.seat === seat) || more(e)) return e.tick;
    }
    return Math.min(end, outAt[seat]);
  };
  for (const e of events) {
    const seat = e.seat, own = seats[seat], load = loadouts[seat] || {};
    if (e.type === "charge" && own) {
      const windup = part("weapon", load.weapon).windup || 12;
      own.charge.push({start: e.tick, end: cut(seat, e.tick, e.tick + windup + 1, x => x.type === "fire" && x.seat === seat && x.kind === load.weapon), windup});
    } else if (e.type === "melee_charge" && own) {
      const windup = part("melee", e.kind || load.melee).windup || 3;
      own.melee.push({start: e.tick, end: cut(seat, e.tick, e.tick + windup + 1, x => x.type === "swing" && x.seat === seat), kind: e.kind || load.melee});
    } else if (e.type === "shield" && own) {
      own.shield.push({start: e.tick, end: cut(seat, e.tick, e.tick + (part("module", "shield").duration || 20))});
    } else if (e.type === "dash" && own) {
      own.dash.push({start: e.tick, end: cut(seat, e.tick, e.tick + (part("booster", load.booster).duration || 6))});
    } else if (e.type === "fire" && own) {
      own.fired.push(e);
    } else if (e.type === "swing" && own) {
      own.swings.push(e);
    } else if (e.type === "stagger" && seats[e.target]) {
      seats[e.target].stagger.push({start: e.tick, end: Math.min(e.tick + staggerTicks, outAt[e.target]), by: e.attacker});
    } else if (e.type === "hook" && seats[e.target]) {
      const ticks = part("module", "hook").pull_ticks || 12;
      seats[e.target].pulled.push({start: e.tick, end: Math.min(e.tick + ticks, outAt[e.target], outAt[e.attacker] ?? Infinity), by: e.attacker});
    } else if ((e.type === "hit" || e.type === "burn") && seats[e.target]) {
      seats[e.target].hurt.push(e);
    }
  }
  return {seats, outAt};
}

function index(replay) {
  const {header, frames} = replay;
  const stage = header?.stage;
  if (!stage || !(stage.width > 0 && stage.height > 0) || !frames?.length || frames[0].players?.length !== 4)
    throw new Error("文件不是 2v2 机甲回放");
  const times = [0], geometry = [], owners = new Map();
  for (let i = 0; i < frames.length; i++) {
    const frame = frames[i];
    if (i) {
      const before = times[i - 1], samples = frame.ticks || [];
      for (let k = 0; k < samples.length; k++) geometry[before + k + 1] = samples[k];
      times.push(frame.tick ?? before + (samples.length || header.decision_ticks || 1));
    }
    for (const shot of frame.shots || []) owners.set(shot.id, shot.owner);
    for (const event of frame.events || []) if (event.type === "fire") owners.set(event.id, event.seat);
  }
  const events = frames.flatMap(frame => frame.events || []).sort((a, b) => a.tick - b.tick);
  const end = times.at(-1);
  const loadouts = frames[0].players.map((p, i) => p.loadout || header.loadouts?.[i] || {});
  const rules = header.rules || {};
  const {seats, outAt} = spans(events, loadouts, rules);
  // Lobbed shots (grenade, slow field): the fire event holds the landing point and the landing tick.
  const lobs = new Map(events.filter(e => e.type === "fire" && (e.kind === "grenade" || e.kind === "slowfield")).map(e => [e.id, e]));
  const fields = events.filter(e => e.type === "field");
  // Packs: when each is on the field, from the spawn and pickup events; positions from the stage of this match.
  const packs = (stage.pickups || []).map(p => ({x: p.x, y: p.y, kind: p.kind, spans: [], next: []}));
  for (const e of events) {
    const pack = packs[e.index];
    if (!pack) continue;
    if (e.type === "pickup_spawn") pack.spans.push({start: e.tick, end: Infinity});
    else if (e.type === "pickup") {
      const open = pack.spans.at(-1);
      if (open && open.end === Infinity) open.end = e.tick;
      if (e.next_tick != null) pack.next.push({from: e.tick, at: e.next_tick});
    }
  }
  if (rules.pickups?.first_tick != null) for (const pack of packs) pack.next.unshift({from: 0, at: rules.pickups.first_tick});
  // Where each destroyed mech came to rest.
  const wrecks = [];
  for (const e of events) {
    if (e.type !== "out" || wrecks.some(w => w.seat === e.seat)) continue;
    let at = null;
    for (let t = Math.min(e.tick, end); t >= 1 && !at; t--) if (geometry[t]?.p?.[e.seat]) at = geometry[t].p[e.seat];
    if (!at) {
      const k = latest(times, e.tick, x => x);
      for (let i = Math.max(0, k); i >= 0 && !at; i--) if (!frames[i].players[e.seat].out) at = [frames[i].players[e.seat].x, frames[i].players[e.seat].y];
    }
    if (at) wrecks.push({seat: e.seat, tick: e.tick, x: at[0], y: at[1],
                         aim: aimOf(frames[Math.max(0, latest(times, e.tick, x => x))].players[e.seat])});
  }
  const feed = events.filter(e => ["out", "hit", "hook", "block", "charge", "stagger", "swing", "blast", "pickup", "field"].includes(e.type) ||
                                  (e.type === "fire" && (e.kind === "grenade" || e.kind === "slowfield")));
  return {replay, frames, stage, times, geometry, owners, events, feed, seats, outAt, lobs, fields, packs, wrecks, end, rules,
          loadouts, rate: header.tick_rate || 30,
          names: frames[0].players.map((_, i) => header.names?.[i] || "机甲 " + (i + 1)),
          mechNames: frames[0].players.map((_, i) => header.mech_names?.[i] || ""),
          teamOf: frames[0].players.map((p, seat) => p.team === 0 || p.team === 1 ? p.team : Math.floor(seat / 2))};
}

/** Per seat and tick, for the legs and tracks: the distance walked (not while dashing, lunging or hooked), the
    smoothed velocity in the mech's own frame (side: to its left, ahead: forward; units a tick), and how far each
    track has run (forward motion plus turning, the tracks 0.6 from the middle as in build.py BELT_X). */
function motion() {
  const n = Math.ceil(R.end) + 2, w = .6;
  return R.loadouts.map((_, seat) => {
    const walk = new Float32Array(n), side = new Float32Array(n), ahead = new Float32Array(n);
    const left = new Float32Array(n), right = new Float32Array(n);
    const vx = new Float32Array(n), vy = new Float32Array(n), aims = new Float32Array(n);
    const lunges = R.rules.parts?.melee?.[R.loadouts[seat].melee]?.lunge_speed;
    let last = null, lastAim = null;
    for (let t = 0; t < n; t++) {
      const k = Math.max(0, latest(R.times, t, x => x)), at = t <= R.end ? position(t, k, seat) : null;
      aims[t] = at ? aimAt(t, k, seat) : lastAim ?? 0;
      if (at && last) { vx[t] = at.x - last.x; vy[t] = at.y - last.y; }
      if (at) last = at;
      const flying = during(R.seats[seat].dash, t) || during(R.seats[seat].pulled, t) || (lunges && during(R.seats[seat].melee, t));
      const turn = lastAim == null ? 0 : Math.atan2(Math.sin(aims[t] - lastAim), Math.cos(aims[t] - lastAim));
      const f = vx[t] * Math.cos(aims[t]) + vy[t] * Math.sin(aims[t]);
      walk[t] = (t ? walk[t - 1] : 0) + (flying ? 0 : Math.hypot(vx[t], vy[t]));
      left[t] = (t ? left[t - 1] : 0) + f - turn * w;
      right[t] = (t ? right[t - 1] : 0) + f + turn * w;
      lastAim = aims[t];
    }
    for (let t = 0; t < n; t++) {
      let sx = 0, sy = 0, c = 0;
      for (let u = Math.max(1, t - 3); u <= Math.min(n - 1, t + 3); u++) { sx += vx[u]; sy += vy[u]; c++; }
      sx /= c || 1; sy /= c || 1;
      const a = aims[t];
      ahead[t] = sx * Math.cos(a) + sy * Math.sin(a);
      side[t] = -sx * Math.sin(a) + sy * Math.cos(a);
    }
    return {walk, side, ahead, left, right};
  });
}

/** A motion array at fractional tick T. */
const motionAt = (array, T) => { const t = clamp(Math.floor(T), 0, array.length - 2); return mix(array[t], array[t + 1], clamp(T - t, 0, 1)); };

function position(T, k, seat) {
  const a = R.frames[k].players[seat];
  const b = R.frames[k + 1]?.players[seat];
  if (T === R.times[k] && a.out) return null;
  const tick = Math.floor(T);
  const near = R.geometry[tick], far = R.geometry[tick + 1];
  if (near?.p && !near.p[seat]) return null;
  if (near?.p?.[seat]) {
    const [x, y] = near.p[seat], f = T - tick;
    const [nx, ny] = far?.p?.[seat] || [x, y];
    return {x: mix(x, nx, f), y: mix(y, ny, f)};
  }
  if (a.out) return null;
  const span = R.times[k + 1] - R.times[k];
  const f = b && span > 0 ? (T - R.times[k]) / span : 0;
  return {x: mix(a.x, b?.x ?? a.x, f), y: mix(a.y, b?.y ?? a.y, f)};
}

/** The aim during the ticks after a decision is the one that decision set, which the next snapshot holds. */
function aimAt(T, k, seat) {
  const next = R.frames[k + 1]?.players[seat];
  return aimOf(T > R.times[k] && next && !next.out ? next : R.frames[k].players[seat]);
}

const radiusOf = seat => R.rules.parts?.chassis?.[R.loadouts[seat].chassis]?.radius || (R.loadouts[seat].chassis === "heavy" ? .84 : .62);
/** The span of `list` covering T, or null. */
const during = (list, T) => { for (let i = list.length - 1; i >= 0; i--) if (list[i].start <= T) return T < list[i].end ? list[i] : null; return null; };

/** Hit points at T: the snapshot less the hits and burns since it. */
function hpAt(T, seat) {
  const k = latest(R.times, T, t => t);
  const p = R.frames[Math.max(0, k)].players[seat];
  if (p.out || T >= R.outAt[seat]) return 0;
  let hp = p.hp;
  const since = R.times[Math.max(0, k)];
  for (const e of R.seats[seat].hurt) if (e.tick > since && e.tick <= T) hp -= e.damage || 0;
  return Math.max(0, hp);
}

function timed(seat, kind, T, k) {
  const found = during(R.seats[seat][kind], T);
  if (found || R.seats[seat][kind].length) return found;
  // Replays without the matching events: the snapshot's own countdown.
  const p = R.frames[k].players[seat], field = {charge: "windup", melee: "melee_windup", shield: "shield", dash: "dash", stagger: "stagger"}[kind];
  const left = field ? p[field] : 0;
  return left > 0 && T < R.times[k] + left ? {start: R.times[k], end: R.times[k] + left} : null;
}

function lastOf(list, T, keep = () => true) {
  for (let i = list.length - 1; i >= 0; i--) if (list[i].tick <= T && keep(list[i])) return list[i];
  return null;
}

/** What every live seat is doing at T: one object per seat, or null for a seat off the field. */
function states(T, k) {
  return R.frames[k].players.map((p, seat) => {
    const at = position(T, k, seat);
    if (!at) return null;
    const next = R.frames[k + 1]?.players[seat];
    const stagger = timed(seat, "stagger", T, k);
    let hurtAgo = Infinity;
    for (const e of R.seats[seat].hurt) { if (e.tick > T) break; if (e.type === "hit") hurtAgo = T - e.tick; }
    return {
      at, p, aim: aimAt(T, k, seat), r: radiusOf(seat), team: R.teamOf[seat], stagger, hurtAgo,
      charge: ["cannon", "laser"].includes(R.loadouts[seat].weapon) ? timed(seat, "charge", T, k) : null,
      windup: timed(seat, "melee", T, k), shield: timed(seat, "shield", T, k), dash: timed(seat, "dash", T, k),
      pulled: during(R.seats[seat].pulled, T) || (p.pulled_by != null && p.pull_ticks > 0 && !R.seats[seat].pulled.length ? {by: p.pulled_by} : null),
      slowed: (p.slow || 0) > 0 || (next?.slow || 0) > 0,
      immune: !stagger && ((p.stagger_immune || 0) > T - R.times[k] || (next?.stagger_immune || 0) > 0),
      barrier: T > R.times[k] && next ? next.barrier || 0 : p.barrier || 0,
    };
  });
}

/** The zone at time T: the half sizes of the rectangle outside which mechs burn, from header.rules.zone. */
function zoneAt(T) {
  const z = R.rules.zone, W = R.stage.width / 2, H = R.stage.height / 2;
  if (!z) return null;
  const f = clamp((T - z.start_tick) / Math.max(1, z.end_tick - z.start_tick), 0, 1);
  return {w: mix(W, z.width / 2, f), h: mix(H, z.height / 2, f), f, started: T > z.start_tick};
}

// ---- Canvas drawing (ground texture and overlay share these; `ctx` is whichever is being drawn) -------------------------

let ctx = null;

function box(x, y, w, h, fill, stroke = null, radius = 0, width = 1) {
  ctx.beginPath();
  ctx.roundRect(x, y, w, h, radius);
  if (fill) { ctx.fillStyle = fill; ctx.fill(); }
  if (stroke) { ctx.strokeStyle = stroke; ctx.lineWidth = width; ctx.stroke(); }
}

function line(x1, y1, x2, y2, color, width = 1) {
  ctx.beginPath(); ctx.moveTo(x1, y1); ctx.lineTo(x2, y2);
  ctx.strokeStyle = color; ctx.lineWidth = width; ctx.stroke();
}

function circle(x, y, r, color, fill = false, width = 1) {
  ctx.beginPath(); ctx.arc(x, y, Math.max(0, r), 0, Math.PI * 2);
  if (fill) { ctx.fillStyle = color; ctx.fill(); }
  else { ctx.strokeStyle = color; ctx.lineWidth = width; ctx.stroke(); }
}

function sector(x, y, r, from, to) {
  ctx.beginPath(); ctx.moveTo(x, y); ctx.arc(x, y, Math.max(0, r), from, to); ctx.closePath();
}

function label(text, x, y, color, size = 12, weight = 700, outline = "#070c12") {
  ctx.font = `${weight} ${size}px ${FONT}`;
  ctx.textAlign = "center"; ctx.textBaseline = "middle";
  ctx.lineJoin = "round"; ctx.lineWidth = Math.max(3, size / 3.2); ctx.strokeStyle = outline;
  ctx.strokeText(text, x, y);
  ctx.fillStyle = color; ctx.fillText(text, x, y);
}

function star(x, y, r, color) {
  ctx.beginPath();
  for (let i = 0; i < 8; i++) { const a = i * Math.PI / 4, d = i % 2 ? r * .4 : r; ctx.lineTo(x + Math.cos(a) * d, y + Math.sin(a) * d); }
  ctx.closePath(); ctx.fillStyle = color; ctx.fill();
}

// ---- Ground layer: flat things, drawn in arena units on the floor ---------------------------------------------------------

const groundCanvas = document.createElement("canvas");
const groundCtx = groundCanvas.getContext("2d");
const groundTexture = new THREE.CanvasTexture(groundCanvas);
groundTexture.colorSpace = THREE.SRGBColorSpace;
groundTexture.anisotropy = 2;
groundTexture.generateMipmaps = false;
groundTexture.minFilter = THREE.LinearFilter;
const s = PPU;                                 // ground pixels per unit, the `s` of the code copied from game.js
const sx = x => (x + R.stage.width / 2 + MARGIN) * PPU;
const sy = y => (R.stage.height / 2 + MARGIN - y) * PPU;
/** Screen angle of a world direction on the ground texture (its y points to game -y). */
const screenAngle = a => -a;

/** Scorch marks: blasts fade over 3 s, wrecks keep theirs. */
function decals(T) {
  const first = latest(R.events, T - 3 * R.rate, e => e.tick) + 1;
  for (let i = first; i < R.events.length && R.events[i].tick <= T; i++) {
    const e = R.events[i];
    if (e.type !== "blast" || !Number.isFinite(e.x + e.y)) continue;
    const f = (T - e.tick) / (3 * R.rate), r = e.radius * s * .55;
    const g = ctx.createRadialGradient(sx(e.x), sy(e.y), 0, sx(e.x), sy(e.y), r);
    g.addColorStop(0, `rgba(10,8,8,${.55 * (1 - f)})`); g.addColorStop(1, "rgba(10,8,8,0)");
    circle(sx(e.x), sy(e.y), r, g, true);
  }
  for (const w of R.wrecks) {
    if (w.tick > T) continue;
    const r = radiusOf(w.seat) * s * 1.8, g = ctx.createRadialGradient(sx(w.x), sy(w.y), 0, sx(w.x), sy(w.y), r);
    g.addColorStop(0, "rgba(6,6,8,.7)"); g.addColorStop(1, "rgba(6,6,8,0)");
    circle(sx(w.x), sy(w.y), r, g, true);
  }
}

/** Outside the zone: a dark red veil with moving hatching and a red edge; the final size dashed while it shrinks,
    and in the last five seconds before it starts. The walls standing on the edge are scene objects. */
function zoneGround(T) {
  const z = zoneAt(T);
  if (!z) return;
  const W = R.stage.width / 2, H = R.stage.height / 2, last = R.rules.zone;
  const final = () => box(sx(-last.width / 2), sy(last.height / 2), last.width * s, last.height * s, null, FX.danger + "90", 2, 3);
  if (!z.started) {
    if (last.start_tick - T < 5 * R.rate) { ctx.setLineDash([16, 12]); final(); ctx.setLineDash([]); }
    return;
  }
  ctx.save();
  ctx.beginPath(); ctx.rect(sx(-W), sy(H), 2 * W * s, 2 * H * s); ctx.rect(sx(-z.w), sy(z.h), 2 * z.w * s, 2 * z.h * s);
  ctx.clip("evenodd");
  ctx.fillStyle = "#5a0a1a66"; ctx.fillRect(sx(-W), sy(H), 2 * W * s, 2 * H * s);
  const step = .8 * s, shift = (T * .6) % step;
  for (let d = -2 * H * s; d < 2 * W * s + 2 * H * s; d += step)
    line(sx(-W) + d + shift, sy(H), sx(-W) + d + shift - 2 * H * s, sy(-H), "#ff405730", 4);
  ctx.restore();
  box(sx(-z.w), sy(z.h), 2 * z.w * s, 2 * z.h * s, null, FX.danger, 1, 5);
  if (z.f < 1) { ctx.setLineDash([16, 12]); final(); ctx.setLineDash([]); }
}

/** Slow fields on the ground: the true radius in the slow colour over the owner's, ripples drifting inward, the
    time left as an arc, fading at the end. */
function slowFields(T) {
  for (const e of R.fields) {
    if (!(e.tick <= T && T < e.tick + e.ttl)) continue;
    const px = sx(e.x), py = sy(e.y), r = e.radius * s, team = TEAM[R.teamOf[e.seat] ?? 0];
    ctx.globalAlpha = clamp(Math.min((T - e.tick) / 4, (e.tick + e.ttl - T) / 15), 0, 1);
    circle(px, py, r, FX.slow + "26", true);
    circle(px, py, r, team.main + "18", true);
    for (let i = 0; i < 3; i++) {
      const f = 1 - ((T / 40 + i / 3) % 1);
      circle(px, py, r * f, FX.slow + alphaHex(.35 * (1 - f) + .05), false, 3);
    }
    ctx.setLineDash([12, 8]); ctx.lineDashOffset = -T;
    circle(px, py, r, FX.slow + "e0", false, 4);
    ctx.setLineDash([]); ctx.lineDashOffset = 0;
    ctx.beginPath(); ctx.arc(px, py, r + .14 * s, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * (e.tick + e.ttl - T) / e.ttl);
    ctx.lineWidth = 4; ctx.strokeStyle = team.main + "c0"; ctx.stroke();
    ctx.globalAlpha = 1;
  }
}

/** Lob landing zones (grenade blast, slow field): the true radius, the fuse as a draining ring, a crosshair; the
    countdown is overlay text. The shell's shadow runs from the thrower to the landing point. */
function lobZones(T) {
  for (const g of R.lobs.values()) {
    if (!(g.tick <= T && T < g.impact_tick)) continue;
    const px = sx(g.x), py = sy(g.y), r = g.radius * s;
    const total = g.impact_tick - g.tick, left = g.impact_tick - T, f = 1 - left / total;
    const team = TEAM[R.teamOf[g.seat] ?? 0], warn = g.kind === "slowfield" ? FX.slow : FX.danger;
    const pulse = .5 + .5 * Math.sin(T * 1.3);
    circle(px, py, r, warn + alphaHex(.12 + .16 * f), true);
    ctx.save();
    ctx.beginPath(); ctx.arc(px, py, r, 0, Math.PI * 2); ctx.clip();
    const step = .55 * s, shift = (T * .9) % 1 * step;
    for (let d = -r * 2; d < r * 2; d += step) line(px + d + shift - r, py - r, px + d + shift + r, py + r, warn + alphaHex(.14 + .08 * f), .14 * s);
    ctx.restore();
    circle(px, py, r, warn + alphaHex(.75 + .25 * pulse * f), false, 4);
    ctx.beginPath(); ctx.arc(px, py, r + .16 * s, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * (left / total));
    ctx.lineWidth = .16 * s; ctx.strokeStyle = "#ffe0e4"; ctx.stroke();
    const c = .35 * s;
    line(px - c, py, px + c, py, warn, 4); line(px, py - c, px, py + c, warn, 4);
    circle(px, py, c * .55, team.main, false, 4);
    const at = clamp((T - g.tick) / total, 0, 1);
    circle(mix(sx(g.from_x), px, at), mix(sy(g.from_y), py, at), .2 * s, "#00000080", true);
  }
}

/** Where packs lie: a glow under a pack on the field; an empty pad, and a filling ring in the last five seconds before
    the next one. The packs themselves are scene objects, the seconds overlay text. */
function packPads(T) {
  const r = (R.rules.pickups?.radius || .5) * s;
  for (const pack of R.packs) {
    const px = sx(pack.x), py = sy(pack.y), color = pack.kind === "repair" ? FX.repair : FX.shield;
    if (pack.spans.some(span => span.start <= T && T < span.end)) {
      const g = ctx.createRadialGradient(px, py, 0, px, py, r * 1.6);
      g.addColorStop(0, color + "50"); g.addColorStop(1, color + "00");
      circle(px, py, r * 1.6, g, true);
      circle(px, py, r * (1.15 + .1 * Math.sin(T * .2)), color + "70", false, 3);
      continue;
    }
    circle(px, py, r * .8, color + "30", false, 3);
    const due = pack.next.filter(n => n.from <= T && n.at > T).at(-1);
    if (due && due.at - T < 5 * R.rate) {
      ctx.beginPath(); ctx.arc(px, py, r * .8, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * (1 - (due.at - T) / (5 * R.rate)));
      ctx.lineWidth = 5; ctx.strokeStyle = color + "c0"; ctx.stroke();
    }
  }
}

/** Melee windups: the true reach and arc, filling from the mech outward as the swing comes; the lance's lunge still
    to travel as an arrow. */
function meleeTelegraphs(T, live) {
  live.forEach((m, seat) => {
    if (!m?.windup) return;
    const kind = m.windup.kind || R.loadouts[seat].melee, spec = R.rules.parts?.melee?.[kind];
    if (!spec) return;
    const color = bladeColor(kind);
    const f = clamp((T - m.windup.start) / Math.max(1, spec.windup || 1), 0, 1);
    const angle = screenAngle(m.aim), arc = Math.acos(spec.arc_cos), r = spec.range * s;
    const px = sx(m.at.x), py = sy(m.at.y);
    if (spec.lunge_speed) {
      const rest = spec.lunge_speed * Math.max(0, m.windup.start + spec.windup - T) * s;
      const ex = px + Math.cos(angle) * rest, ey = py + Math.sin(angle) * rest, head = .35 * s;
      ctx.setLineDash([14, 10]); line(px, py, ex, ey, color + "d0", .12 * s); ctx.setLineDash([]);
      ctx.beginPath(); ctx.moveTo(ex + Math.cos(angle) * head, ey + Math.sin(angle) * head);
      ctx.lineTo(ex + Math.cos(angle + 2.5) * head, ey + Math.sin(angle + 2.5) * head); ctx.lineTo(ex + Math.cos(angle - 2.5) * head, ey + Math.sin(angle - 2.5) * head);
      ctx.closePath(); ctx.fillStyle = color; ctx.fill();
    }
    sector(px, py, r, angle - arc, angle + arc);
    ctx.fillStyle = color + "18"; ctx.fill();
    ctx.setLineDash([10, 8]); ctx.lineWidth = 3; ctx.strokeStyle = color + "c0"; ctx.stroke(); ctx.setLineDash([]);
    sector(px, py, r * ease(f), angle - arc, angle + arc);
    ctx.fillStyle = color + alphaHex(.18 + .22 * f); ctx.fill();
    ctx.beginPath(); ctx.arc(px, py, r, angle - arc, angle + arc); ctx.lineWidth = 6; ctx.strokeStyle = color + alphaHex(.5 + .5 * f); ctx.stroke();
  });
}

/** Around each mech on the floor: its true collision circle, and the rings of its states. */
function mechRings(T, live) {
  live.forEach((m, seat) => {
    if (!m) return;
    const t = TEAM[m.team], x = sx(m.at.x), y = sy(m.at.y), rp = m.r * s;
    // Dash and lunge afterimages: where the mech was a few ticks ago.
    const lunge = R.rules.parts?.melee?.[R.loadouts[seat].melee]?.lunge_speed ? m.windup : null;
    if (m.dash || lunge) for (let i = 3; i >= 1; i--) {
      const back = R.geometry[Math.floor(T) - i * 2]?.p?.[seat];
      if (back) circle(sx(back[0]), sy(back[1]), rp * .9, t.main + alphaHex(.3 * (1 - i / 4)), true);
    }
    circle(x, y, rp, t.main + "26", true);
    circle(x, y, rp, t.main + "d0", false, 3);
    if (m.slowed) {
      ctx.setLineDash([6, 8]); ctx.lineDashOffset = T * .6;
      circle(x, y, rp + .16 * s, FX.slow, false, .08 * s);
      ctx.setLineDash([]); ctx.lineDashOffset = 0;
    }
    if (m.immune) circle(x, y, rp + .3 * s, FX.stagger + "70", false, 3);
    if (m.pulled) circle(x, y, rp + .08 * s, FX.hook, false, 4);
    if (m.charge && R.loadouts[seat].weapon === "laser") {
      // The sight line the beam will follow.
      const a = screenAngle(m.aim), reach = (R.rules.parts?.weapon?.laser?.range || 24) * s;
      ctx.setLineDash([8, 12]);
      line(x, y, x + Math.cos(a) * reach, y + Math.sin(a) * reach, t.main + "90", 3);
      ctx.setLineDash([]);
    }
    if (m.charge) {
      const f = clamp((T - m.charge.start) / Math.max(1, m.charge.windup || 12), 0, 1);
      ctx.beginPath(); ctx.arc(x, y, rp + .2 * s, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * f);
      ctx.lineWidth = .12 * s; ctx.strokeStyle = FX.charge; ctx.stroke();
    }
    if (m.shield) {
      // The shield's true radius and arc on the floor; the wall itself is a scene object.
      const spec = R.rules.parts?.module?.shield || {range: 1.55, arc_cos: .45};
      const arc = Math.acos(spec.arc_cos), a = screenAngle(m.aim), rr = spec.range * s;
      sector(x, y, rr, a - arc, a + arc);
      ctx.fillStyle = FX.shield + "26"; ctx.fill();
    }
    if (m.stagger) {
      const f = (T - m.stagger.start) / Math.max(1, m.stagger.end - m.stagger.start), rr = rp + .3 * s;
      circle(x, y, rr, FX.stagger + "40", false, .25 * s);
      ctx.beginPath(); ctx.arc(x, y, rr, -Math.PI / 2 + Math.PI * 2 * f, Math.PI * 1.5);
      ctx.lineWidth = .12 * s; ctx.strokeStyle = FX.stagger; ctx.stroke();
      const age = T - m.stagger.start;
      if (age < 6) circle(x, y, rr + age * .25 * s, FX.stagger + alphaHex(1 - age / 6), false, 5);
    }
    if (keys.has("seat") && Number(keys.get("seat")) === seat) {
      ctx.setLineDash([8, 8]); circle(x, y, rp + .45 * s, "#ffffffb0", false, 3); ctx.setLineDash([]);
    }
  });
}

/** Short-lived marks of events on the floor: swing sectors, rings of pickups, landings, blocks, hooks and blasts,
    the shock ring and debris of a destruction. */
function groundEffects(T) {
  const first = latest(R.events, T - 1.2 * R.rate, e => e.tick) + 1;
  for (let i = first; i < R.events.length && R.events[i].tick <= T; i++) {
    const e = R.events[i], age = T - e.tick;
    if (e.type === "out") {
      const w = R.wrecks.find(x => x.seat === e.seat);
      if (!w || age > 24) continue;
      const x = sx(w.x), y = sy(w.y), r = radiusOf(e.seat) * s, f = age / 24;
      circle(x, y, r * (1 + 2.2 * ease(f)), `rgba(255,236,190,${.9 * (1 - f)})`, false, 10 * (1 - f) + 2);
      for (let j = 0; j < 10; j++) {
        const a = j * 2.4 + e.seat, d = r * (.6 + 2.6 * ease(f));
        box(x + Math.cos(a) * d - 5, y + Math.sin(a) * d - 5, 10, 10, `rgba(60,66,74,${1 - f})`, null, 2);
      }
      continue;
    }
    if (!Number.isFinite(e.x + e.y)) continue;
    const x = sx(e.x), y = sy(e.y);
    if (e.type === "swing" && age < 12) {
      const angle = Math.atan2(-e.dy, e.dx), arc = Math.acos(e.arc_cos), r = e.radius * s, color = bladeColor(e.kind);
      const sweep = ease(age / 3);
      ctx.globalAlpha = clamp(1 - (age - 3) / 9, 0, 1);
      sector(x, y, r, angle - arc, angle + arc);
      ctx.fillStyle = color + "22"; ctx.fill();
      sector(x, y, r, angle + arc - 2 * arc * sweep, angle + arc);
      const g = ctx.createRadialGradient(x, y, r * .3, x, y, r);
      g.addColorStop(0, color + "00"); g.addColorStop(1, color + "b0");
      ctx.fillStyle = g; ctx.fill();
      ctx.beginPath(); ctx.arc(x, y, r, angle + arc - 2 * arc * sweep, angle + arc);
      ctx.lineWidth = .12 * s; ctx.strokeStyle = "#ffffff"; ctx.stroke();
      ctx.globalAlpha = 1;
    } else if (e.type === "pickup" && age < 24) {
      const f = age / 24;
      circle(x, y, (.4 + 1.6 * ease(f)) * s, (e.kind === "repair" ? FX.repair : FX.shield) + alphaHex(1 - f), false, 6);
    } else if (e.type === "field" && age < 10) {
      circle(x, y, e.radius * s * ease(age / 6), FX.slow + alphaHex(1 - age / 10), false, 6);
    } else if (e.type === "blast" && age < 14) {
      const r = e.radius * s, flash = clamp(1 - age / 5, 0, 1);
      const g = ctx.createRadialGradient(x, y, 0, x, y, r);
      g.addColorStop(0, `rgba(255,248,220,${.95 * flash})`); g.addColorStop(.5, `rgba(255,140,70,${.75 * flash})`); g.addColorStop(1, `rgba(255,64,87,${.35 * flash})`);
      circle(x, y, r, g, true);
      circle(x, y, r * ease(age / 8), `rgba(255,220,180,${clamp(1 - age / 10, 0, 1)})`, false, .14 * s);
    } else if (e.type === "block" && age < 14) {
      circle(x, y, (.25 + age / 14 * .7) * s, FX.shield + alphaHex(1 - age / 14), false, 6);
    } else if (e.type === "hook" && age < 10) {
      circle(x, y, (.3 + age * .08) * s, FX.hook + alphaHex(1 - age / 10), false, 5);
    } else if (e.type === "hit" && age < 8) {
      circle(x, y, (.2 + age / 8 * .6) * s, `rgba(255,255,255,${.6 * (1 - age / 8)})`, false, 4);
    }
  }
}

function drawGround(T, live) {
  ctx = groundCtx;
  ctx.clearRect(0, 0, groundCanvas.width, groundCanvas.height);
  decals(T);
  slowFields(T);
  lobZones(T);
  packPads(T);
  zoneGround(T);
  meleeTelegraphs(T, live);
  mechRings(T, live);
  groundEffects(T);
  groundTexture.needsUpdate = true;
}

// ---- Scene ------------------------------------------------------------------------------------------------------------------

const renderer = new THREE.WebGLRenderer({canvas, antialias: true, alpha: false});
renderer.setPixelRatio(Math.min(2,devicePixelRatio || 1));
renderer.shadowMap.enabled = true;
renderer.shadowMap.type = THREE.PCFShadowMap;
const scene = new THREE.Scene();
scene.background = new THREE.Color("#070c12");
const camera = new THREE.PerspectiveCamera(FOV, 1, .1, 500);

scene.add(new THREE.HemisphereLight("#e4eef8", "#2a3440", 3.2));
const sun = new THREE.DirectionalLight("#ffffff", 3.2);
sun.position.set(-10, 30, 16);
sun.castShadow = true;
sun.shadow.mapSize.set(1024, 1024);
Object.assign(sun.shadow.camera, {left: -24, right: 24, top: 24, bottom: -24, near: 1, far: 80});
sun.shadow.bias = -.0005;
sun.shadow.normalBias = .02;
scene.add(sun);

const world = new THREE.Group();   // the arena of the loaded replay
scene.add(world);
let fx = new THREE.Group();        // pooled effect objects, re-placed every frame
const pools = new Map();
const zoneWalls = [], packModels = [];

function arena(stage) {
  world.clear();
  pools.clear();
  zoneWalls.length = packModels.length = 0;
  fx = new THREE.Group();
  world.add(fx);
  const {width: W, height: H} = stage;
  const ground = new THREE.Mesh(new THREE.PlaneGeometry(W + 40, H + 40), new THREE.MeshStandardMaterial({color: "#05090e", roughness: 1}));
  ground.rotation.x = -Math.PI / 2;
  ground.position.y = -.01;
  world.add(ground);
  const floor = new THREE.Mesh(new THREE.PlaneGeometry(W, H), new THREE.MeshStandardMaterial({color: "#16212c", roughness: .95}));
  floor.rotation.x = -Math.PI / 2;
  floor.receiveShadow = true;
  world.add(floor);
  // Floor plates every 2 units, every 6th seam brighter, the centre line brightest.
  const lines = (step, keep, color) => {
    const points = [];
    for (let x = -W / 2; x <= W / 2 + 1e-6; x += step) if (keep(x + W / 2)) points.push(x, .004, -H / 2, x, .004, H / 2);
    for (let z = -H / 2; z <= H / 2 + 1e-6; z += step) if (keep(z + H / 2)) points.push(-W / 2, .004, z, W / 2, .004, z);
    const geometry = new THREE.BufferGeometry();
    geometry.setAttribute("position", new THREE.Float32BufferAttribute(points, 3));
    world.add(new THREE.LineSegments(geometry, new THREE.LineBasicMaterial({color})));
  };
  lines(2, d => Math.round(d) % 6 !== 0, "#38495b");
  lines(2, d => Math.round(d) % 6 === 0, "#4c6479");
  const centre = new THREE.BufferGeometry();
  centre.setAttribute("position", new THREE.Float32BufferAttribute([0, .006, -H / 2, 0, .006, H / 2], 3));
  world.add(new THREE.LineSegments(centre, new THREE.LineBasicMaterial({color: "#5d7184"})));
  // The ground layer, a little above the floor lines.
  groundCanvas.width = (W + 2 * MARGIN) * PPU;
  groundCanvas.height = (H + 2 * MARGIN) * PPU;
  const layer = new THREE.Mesh(new THREE.PlaneGeometry(W + 2 * MARGIN, H + 2 * MARGIN),
    new THREE.MeshBasicMaterial({map: groundTexture, transparent: true, depthWrite: false}));
  layer.rotation.x = -Math.PI / 2;
  layer.position.y = .012;
  layer.renderOrder = 1;
  world.add(layer);
  // Boundary wall outside the arena, so the playable area keeps its true size.
  const wall = new THREE.MeshStandardMaterial({color: "#2a3846", roughness: .8});
  const rim = .45, tall = .5;
  for (const [w, d, x, z] of [[W + 2 * rim, rim, 0, -(H + rim) / 2], [W + 2 * rim, rim, 0, (H + rim) / 2],
                               [rim, H, -(W + rim) / 2, 0], [rim, H, (W + rim) / 2, 0]]) {
    const block = new THREE.Mesh(new THREE.BoxGeometry(w, tall, d), wall);
    block.position.set(x, tall / 2, z);
    block.receiveShadow = true;
    world.add(block);
  }
  // Covers fill exactly their collision rectangles.
  const cover = new THREE.MeshStandardMaterial({color: "#3c4b5b", roughness: .7});
  const edge = new THREE.LineBasicMaterial({color: "#8aa2b6"});
  for (const c of stage.cover || []) {
    const geometry = new THREE.BoxGeometry(c.width, COVER_HEIGHT, c.height);
    const block = new THREE.Mesh(geometry, cover);
    block.position.set(c.x, COVER_HEIGHT / 2, -c.y);
    block.castShadow = block.receiveShadow = true;
    block.add(new THREE.LineSegments(new THREE.EdgesGeometry(geometry), edge));
    world.add(block);
  }
  // Zone walls: four translucent red planes on the zone's edge, fading upward (an alpha map reads the green channel).
  const fade = document.createElement("canvas");
  fade.width = 4; fade.height = 64;
  const f = fade.getContext("2d"), g = f.createLinearGradient(0, 0, 0, 64);
  g.addColorStop(0, "#000"); g.addColorStop(.6, "#3a3a3a"); g.addColorStop(1, "#8c8c8c");
  f.fillStyle = g; f.fillRect(0, 0, 4, 64);
  const wallMaterial = new THREE.MeshBasicMaterial({color: FX.danger, alphaMap: new THREE.CanvasTexture(fade), transparent: true,
                                                   side: THREE.DoubleSide, depthWrite: false});
  for (let i = 0; i < 4; i++) {
    const plane = new THREE.Mesh(new THREE.PlaneGeometry(1, ZONE_WALL), wallMaterial);
    plane.position.y = ZONE_WALL / 2;
    plane.visible = false;
    world.add(plane);
    zoneWalls.push(plane);
  }
  // Packs: a green box with a cross (repair), a cyan hexagonal cell (shield).
  for (const pack of stage.pickups || []) {
    const model = new THREE.Group();
    if (pack.kind === "repair") {
      model.add(new THREE.Mesh(new THREE.BoxGeometry(.62, .42, .62), new THREE.MeshStandardMaterial({color: "#1d4a27", roughness: .5})));
      const glow = new THREE.MeshBasicMaterial({color: FX.repair});
      for (const [w, d] of [[.44, .13], [.13, .44]]) {
        const bar = new THREE.Mesh(new THREE.BoxGeometry(w, .44, d), glow);
        model.add(bar);
      }
    } else {
      model.add(new THREE.Mesh(new THREE.CylinderGeometry(.36, .36, .46, 6), new THREE.MeshStandardMaterial({color: "#18414c", roughness: .4})));
      const core = new THREE.Mesh(new THREE.CylinderGeometry(.16, .16, .5, 6), new THREE.MeshBasicMaterial({color: FX.shield}));
      model.add(core);
    }
    model.traverse(node => { if (node.isMesh) node.castShadow = true; });
    model.position.set(pack.x, .5, -pack.y);
    model.visible = false;
    world.add(model);
    packModels.push(model);
  }
}

/** A pooled effect object: the next unused one of `key`, made by `make` when there are too few. */
function take(key, make) {
  let pool = pools.get(key);
  if (!pool) pools.set(key, pool = {items: [], used: 0});
  if (pool.used === pool.items.length) { const made = make(); fx.add(made); pool.items.push(made); }
  const item = pool.items[pool.used++];
  item.visible = true;
  return item;
}

const glow = (color, opacity = 1) => new THREE.MeshBasicMaterial({color, transparent: true, opacity, depthWrite: false, blending: THREE.AdditiveBlending});
const SPHERE = new THREE.SphereGeometry(1, 16, 12);
const TUBE = new THREE.CylinderGeometry(.5, .5, 1, 8, 1, true);
const UP = new THREE.Vector3(0, 1, 0);
const v1 = new THREE.Vector3(), v2 = new THREE.Vector3();

/** Stretch a unit tube from a to b (three coordinates), `width` across. */
function tube(mesh, a, b, width) {
  v2.copy(b).sub(a);
  const length = v2.length();
  if (length < 1e-4) { mesh.visible = false; return; }
  mesh.position.copy(a).addScaledVector(v2, .5);
  mesh.quaternion.setFromUnitVectors(UP, v2.divideScalar(length));
  mesh.scale.set(width, length, width);
}
const at3 = (x, h, y, out = new THREE.Vector3()) => out.set(x, h, -y);

function ball(key, color, x, h, y, radius, opacity = 1) {
  const mesh = take(key, () => new THREE.Mesh(SPHERE, glow(color)));
  mesh.material.color.set(color);
  mesh.material.opacity = opacity;
  mesh.position.set(x, h, -y);
  mesh.scale.setScalar(Math.max(.001, radius));
  return mesh;
}

function streak(key, color, a, b, width, opacity = 1) {
  const mesh = take(key, () => new THREE.Mesh(TUBE, glow(color)));
  mesh.material.color.set(color);
  mesh.material.opacity = opacity;
  tube(mesh, a, b, width);
  return mesh;
}

const smokeTexture = (() => {
  const c = document.createElement("canvas");
  c.width = c.height = 64;
  const g = c.getContext("2d"), r = g.createRadialGradient(32, 32, 0, 32, 32, 32);
  r.addColorStop(0, "rgba(255,255,255,1)"); r.addColorStop(1, "rgba(255,255,255,0)");
  g.fillStyle = r; g.fillRect(0, 0, 64, 64);
  return new THREE.CanvasTexture(c);
})();

function puff(x, h, y, size, color, opacity) {
  const sprite = take("puff", () => new THREE.Sprite(new THREE.SpriteMaterial({map: smokeTexture, transparent: true, depthWrite: false})));
  sprite.material.color.set(color);
  sprite.material.opacity = opacity;
  sprite.position.set(x, h, -y);
  sprite.scale.setScalar(size);
}

// ---- Mechs ------------------------------------------------------------------------------------------------------------------

/** Each seat's skin key, or null: #skins=key,key,key,key (empty for none) when given, else the skin whose `match`
    word appears as a whole word in the seat's name (the longest such word wins). */
function skinsOf() {
  const given = keys.get("skins");
  if (given != null) return R.names.map((_, seat) => given.split(",")[seat]?.trim() || null).map(k => k && library.skins[k] ? k : null);
  const byWord = name => {
    let best = null, length = 0;
    const text = String(name || "").toLowerCase();
    for (const [key, skin] of Object.entries(library.skins)) for (const word of skin.match || []) {
      const at = new RegExp("(^|[^a-z0-9])" + word.replace(/[.*+?^${}()|[\]\\]/g, "\\$&") + "([^a-z0-9]|$)").test(text);
      if (at && word.length > length) { best = key; length = word.length; }
    }
    return best;
  };
  return R.names.map((name, seat) => (library.skins[R.keys?.[seat]] ? R.keys[seat] : null) || byWord(R.models?.[seat]) ||
                                      byWord(R.raw?.[seat]) || byWord(name));
}

/** One mech: the chassis, and each slot's part hung on its socket. `paint` is a team (0, 1) or "wreck". A live mech
    gets its own materials, to flash when hit. */
function assemble(loadout, paint, skin = null) {
  const chassis = library.parts.get("chassis-" + loadout.chassis)?.clone();
  if (!chassis) throw new Error("没有底盘模型：" + loadout.chassis);
  const slots = {};
  for (const [slot, socket] of Object.entries(SOCKET_OF)) {
    const node = chassis.getObjectByName(`chassis-${loadout.chassis}-socket-${socket}`);
    const part = library.parts.get(slot + "-" + loadout[slot]);
    if (part) { slots[slot] = part.clone(); node.add(slots[slot]); }
    else if (loadout[slot] && loadout[slot] !== "none") console.warn("no model for", slot, loadout[slot]);
    if (slot === "weapon") slots.weaponSocket = node;
  }
  // Moving pieces (build.py export_parts): the biped's legs, the hull's wheels, and track lugs laid along the belt.
  const named = rig => chassis.getObjectByName(`chassis-${loadout.chassis}-${rig}`);
  const rig = {chassis};
  if (loadout.chassis === "light") {
    rig.legs = ["L", "R"].map(tag => {
      const thigh = named("leg-thigh-" + tag), shin = named("leg-shin-" + tag), foot = named("leg-foot-" + tag);
      if (!thigh || !shin || !foot) return null;
      thigh.rotation.order = "ZYX";
      const hip = thigh.position.clone(), knee = shin.position.clone(), ankle = foot.position.clone();
      return {thigh, shin, foot, hip, L1: Math.hypot(knee.y, knee.z), L2: Math.hypot(ankle.y, ankle.z),
              t0: Math.atan2(knee.z, knee.y), s0: Math.atan2(ankle.z, ankle.y),
              rest: new THREE.Vector3(hip.x, hip.y + knee.y + ankle.y, hip.z + knee.z + ankle.z)};
    }).filter(Boolean);
  } else {
    const lug = library.parts.get(`chassis-${loadout.chassis}-lug`);
    const spec = lug?.userData?.belt ? JSON.parse(lug.userData.belt) : null;
    rig.wheels = [];
    chassis.traverse(node => {
      const m = /-(wheel|sprocket)-([LR])-(\d+)$/.exec(node.name);
      if (m && spec) rig.wheels.push({node, side: m[2], r: spec[m[1] + "s"][Number(m[3])] || .1});
    });
    if (spec) {
      // The belt as a closed path of Blender (y, z) points; three's (y, z) is Blender's (z, -y).
      const path = spec.belt;
      const lengths = path.map((p, i) => { const q = path[(i + 1) % path.length]; return Math.hypot(q[0] - p[0], q[1] - p[1]); });
      const total = lengths.reduce((a, b) => a + b, 0), count = Math.max(1, Math.round(total / spec.pitch));
      rig.belt = {path, lengths, total, lugs: []};
      for (const [side, x] of [["L", spec.x], ["R", -spec.x]]) for (let i = 0; i < count; i++) {
        const piece = lug.clone();
        piece.position.x = x;
        chassis.add(piece);
        rig.belt.lugs.push({piece, side, s: i * total / count});
      }
    }
  }
  const materials = [];
  chassis.traverse(node => {
    if (!node.isMesh) return;
    if (paint === "wreck") { node.material = library.wreck; return; }
    // A skin recolours by material name ("mech.<colour>"); without one the accent is the team colour.
    const colour = node.material.name.split(".")[1], tint = skin?.colors?.[colour];
    node.material = (node.material.name === "mech.team" && !tint ? library.team[paint] : node.material).clone();
    if (tint) {
      node.material.color.set(tint);
      if (node.material.emissiveIntensity > 0 && node.material.emissive.getHex()) node.material.emissive.set(tint);
    }
    node.material.userData.emissive = node.material.emissive.clone();
    node.material.userData.intensity = node.material.emissiveIntensity;
    materials.push(node.material);
  });
  const model = new THREE.Group();
  model.add(chassis);
  return {model, slots, materials, rig};
}

const wrap = a => Math.atan2(Math.sin(a), Math.cos(a));

/** Pose one biped leg so its ankle is at `goal` (chassis frame): two-bone IK in the leg's plane with the knee ahead,
    the foot kept level and tipped by `pitch`; sideways is a roll at the hip. */
function reach(leg, goal, pitch = 0) {
  const dy = goal.y - leg.hip.y, dz = goal.z - leg.hip.z;
  const dist = clamp(Math.hypot(dy, dz), Math.abs(leg.L1 - leg.L2) + 1e-3, leg.L1 + leg.L2 - 1e-3);
  const bend = Math.acos(clamp((leg.L1 ** 2 + dist ** 2 - leg.L2 ** 2) / (2 * leg.L1 * dist), -1, 1));
  const t = Math.atan2(dz, dy) - bend;
  const ky = leg.hip.y + leg.L1 * Math.cos(t), kz = leg.hip.z + leg.L1 * Math.sin(t);
  const s = Math.atan2(goal.z - kz, goal.y - ky);
  const thigh = wrap(t - leg.t0), shin = wrap(s - leg.s0);
  leg.thigh.rotation.set(thigh, 0, Math.atan2(goal.x - leg.rest.x, Math.max(.1, leg.hip.y - goal.y)));
  leg.shin.rotation.x = wrap(shin - thigh);
  leg.foot.rotation.x = -shin + pitch;
}

const goal = new THREE.Vector3();

/** Legs and tracks from the distance moved: the biped steps (a dash, lunge or hook pull leans it and trails its
    feet; standing, a slow breath), the hull's wheels and lugs run with each track and it rocks when it starts or
    stops. `fall` (0 to 1) folds a wreck down. */
function moveBody(seat, rig, T, fall = 0) {
  const m = R.motion[seat], spec = R.rules.parts?.chassis?.[R.loadouts[seat].chassis] || {speed: .2};
  const ahead = motionAt(m.ahead, T), side = motionAt(m.side, T), speed = Math.hypot(ahead, side);
  const lunges = R.rules.parts?.melee?.[R.loadouts[seat].melee]?.lunge_speed;
  const flying = !fall && Boolean(during(R.seats[seat].dash, T) || during(R.seats[seat].pulled, T) || (lunges && during(R.seats[seat].melee, T)));
  if (rig.legs) {
    const amp = fall || flying ? 0 : clamp(speed / (spec.speed * .5), 0, 1);
    const phase = motionAt(m.walk, T) / GAIT.cycle * Math.PI * 2;
    const dx = speed > 1e-4 ? side / speed : 0, dz = speed > 1e-4 ? ahead / speed : 1;
    const dip = fall ? .3 * fall
      : GAIT.dip * amp * (.5 - .5 * Math.cos(2 * phase)) + (amp < .05 ? .008 * (1 + Math.sin(T * .12)) : 0);
    rig.chassis.position.y = -dip;
    rig.chassis.rotation.x = flying ? .14 : 0;
    rig.legs.forEach((leg, i) => {
      const ph = phase + i * Math.PI, c = Math.cos(ph), up = Math.max(0, -Math.sin(ph));
      goal.copy(leg.rest);
      goal.y += dip;
      if (flying) { goal.z -= .2; goal.y += .12; }
      else {
        goal.x += dx * c * GAIT.reach * amp;
        goal.z += dz * c * GAIT.reach * amp;
        goal.y += up * GAIT.lift * amp;
      }
      if (fall) { goal.z += (i ? -.15 : .2) * fall; goal.x += (leg.rest.x > 0 ? .1 : -.1) * fall; }
      reach(leg, goal, flying ? -.3 : -up * .35 * amp);
    });
  }
  if (rig.wheels) {
    const run = {L: motionAt(m.left, T), R: motionAt(m.right, T)};
    for (const w of rig.wheels) w.node.rotation.x = run[w.side] / w.r;
    if (rig.belt) {
      const {path, lengths, total} = rig.belt;
      for (const lug of rig.belt.lugs) {
        let s = ((lug.s - run[lug.side]) % total + total) % total, j = 0;
        while (s > lengths[j] && j < lengths.length - 1) s -= lengths[j++];
        const [y0, z0] = path[j], [y1, z1] = path[(j + 1) % path.length], f = clamp(s / lengths[j], 0, 1);
        lug.piece.position.set(lug.piece.position.x, mix(z0, z1, f), -mix(y0, y1, f));
        lug.piece.rotation.x = Math.atan2(z1 - z0, y1 - y0);
      }
    }
    // Engine shudder at rest; it rocks back as it speeds up and forward as it slows.
    rig.chassis.position.y = fall ? -.12 * fall : .006 * Math.sin(T * 2.1);
    rig.chassis.rotation.x = fall ? 0 : clamp(-(motionAt(m.ahead, T + 2) - motionAt(m.ahead, T - 2)) * 2.5, -.06, .06);
  }
}

const seats = [];   // per seat: {root, model, tilt, slots, materials, wreck, shieldWall, barrier, thrust, glow, muzzle}

function placeMechs() {
  for (const s of seats) { world.remove(s.root); world.remove(s.wreck); }
  seats.length = 0;
  const skins = skinsOf();
  R.skins = skins;
  R.loadouts.forEach((loadout, seat) => {
    const team = R.teamOf[seat], t = TEAM[team], r = radiusOf(seat);
    const root = new THREE.Group(), tilt = new THREE.Group();
    const built = assemble(loadout, team, library.skins[skins[seat]]);
    tilt.add(built.model);
    root.add(tilt);
    // The front shield: a curved wall of the true radius and arc, in front of the mech (model +Z).
    const shield = R.rules.parts?.module?.shield || {range: 1.55, arc_cos: .45}, arc = Math.acos(shield.arc_cos);
    const shieldWall = new THREE.Mesh(new THREE.CylinderGeometry(shield.range, shield.range, 1.7, 24, 1, true, -arc, 2 * arc),
      new THREE.MeshBasicMaterial({color: FX.shield, transparent: true, opacity: .3, side: THREE.DoubleSide, depthWrite: false, blending: THREE.AdditiveBlending}));
    shieldWall.position.y = .85;
    shieldWall.visible = false;
    built.model.add(shieldWall);
    // The pack barrier: a hexagonal cell around the mech.
    const barrier = new THREE.Mesh(new THREE.CylinderGeometry(r + .28, r + .28, (HEAD[loadout.chassis] || 2) + .2, 6, 1, true),
      new THREE.MeshBasicMaterial({color: FX.shield, transparent: true, opacity: .16, side: THREE.DoubleSide, depthWrite: false, blending: THREE.AdditiveBlending}));
    barrier.position.y = ((HEAD[loadout.chassis] || 2) + .2) / 2;
    barrier.visible = false;
    root.add(barrier);
    // Dash thrust: a flame behind the mech.
    const thrust = new THREE.Mesh(new THREE.ConeGeometry(.28, 1, 12, 1, true), glow(t.main, .8));
    thrust.rotation.x = -Math.PI / 2;    // the cone's tip, +Y, points to model -Z (behind)
    thrust.visible = false;
    const flame = new THREE.Group();
    flame.position.set(0, .9, -r * .7);
    flame.add(thrust);
    built.model.add(flame);
    // Charge light and muzzle point ahead of the ranged weapon.
    const muzzle = new THREE.Object3D();
    muzzle.position.set(0, 0, 1.05);
    (built.slots.weaponSocket || built.model).add(muzzle);
    const chargeGlow = new THREE.Mesh(SPHERE, glow(FX.charge, .9));
    chargeGlow.visible = false;
    muzzle.add(chargeGlow);
    const wrecked = assemble(loadout, "wreck"), wreck = wrecked.model;
    wreck.visible = false;
    world.add(root, wreck);
    seats.push({root, tilt, model: built.model, slots: built.slots, materials: built.materials, rig: built.rig, wreck,
                wreckRig: wrecked.rig, shieldWall, barrier, thrust, flame, muzzle, chargeGlow});
  });
}

/** The melee part during a windup and just after the swing: drawn back, swept across the arc, the lance and the
    pile bunker thrust forward. The ranged part recoils after a shot. */
function animateParts(seat, s, m, T) {
  const melee = s.slots.melee, weapon = s.slots.weapon;
  if (melee) {
    let last = null;
    for (const e of R.seats[seat].swings) { if (e.tick > T) break; last = e; }
    const since = last ? T - last.tick : Infinity;
    const kind = m.windup?.kind || last?.kind || R.loadouts[seat].melee, spec = R.rules.parts?.melee?.[kind] || {arc_cos: .7, windup: 3};
    const arc = Math.acos(spec.arc_cos);
    let yaw = 0, push = 0;
    if (m.windup) {
      const f = clamp((T - m.windup.start) / Math.max(1, spec.windup || 1), 0, 1);
      if (kind === "lance" || kind === "pilebunker") push = -.15 * ease(f);
      else yaw = arc * .8 * ease(f);
    } else if (since < 9) {
      if (kind === "lance" || kind === "pilebunker") push = since < 4 ? .7 * Math.sin(since / 4 * Math.PI) : 0;
      else yaw = since < 3 ? arc * .8 - 1.6 * arc * ease(since / 3) : -arc * .8 * (1 - (since - 3) / 6);
    }
    melee.rotation.y = yaw;
    melee.position.z = push;
  }
  if (weapon) {
    const fired = lastOf(R.seats[seat].fired, T, e => e.kind === R.loadouts[seat].weapon);
    const since = fired ? T - fired.tick : Infinity;
    weapon.position.z = since < 4 ? -.22 * (1 - since / 4) : 0;
  }
}

function poseMechs(T, k, live) {
  seats.forEach((s, seat) => {
    const m = live[seat];
    s.root.visible = Boolean(m);
    const w = R.wrecks.find(w => w.seat === seat);
    s.wreck.visible = !m && Boolean(w) && T >= w.tick;
    if (s.wreck.visible) {
      // It folds down and slumps to one side over the first half second.
      const fall = ease((T - w.tick) / 14);
      s.wreck.position.set(w.x, 0, -w.y);
      s.wreck.rotation.order = "YXZ";   // turned to its aim, then tipped forward and to one side in its own frame
      s.wreck.rotation.set(.15 * fall, w.aim + Math.PI / 2, .3 * fall);
      moveBody(seat, s.wreckRig, w.tick, Math.max(fall, .001));
    }
    if (!m) return;
    // Hit shake and stagger wobble only move the picture, a few hundredths of a unit.
    const shake = m.hurtAgo < 6 ? Math.sin(T * 9) * (1 - m.hurtAgo / 6) * .06 : 0;
    s.root.position.set(m.at.x + shake, 0, -m.at.y);
    s.model.rotation.y = m.aim + Math.PI / 2;
    s.tilt.rotation.set(m.stagger ? Math.sin(T * 1.9) * .12 : 0, 0, m.stagger ? Math.cos(T * 1.9) * .12 : 0);
    const flash = m.hurtAgo < 2.5 ? 1 - m.hurtAgo / 2.5 : 0;
    for (const material of s.materials) {
      if (flash > 0) { material.emissive.set("#ffffff"); material.emissiveIntensity = .45 * flash; }
      else { material.emissive.copy(material.userData.emissive); material.emissiveIntensity = material.userData.intensity; }
    }
    animateParts(seat, s, m, T);
    moveBody(seat, s.rig, T);
    s.shieldWall.visible = Boolean(m.shield);
    if (m.shield) s.shieldWall.material.opacity = .32 * clamp(Math.min(T - m.shield.start, m.shield.end - T) / 2, 0, 1);
    const full = R.rules.pickups?.barrier || 30;
    s.barrier.visible = m.barrier > 0;
    if (m.barrier > 0) { s.barrier.material.opacity = .06 + .16 * clamp(m.barrier / full, 0, 1); s.barrier.rotation.y = T * .02; }
    s.thrust.visible = Boolean(m.dash);
    if (m.dash) { const len = 1.2 + .3 * Math.sin(T * 3); s.thrust.scale.set(1, len, 1); s.thrust.position.y = len / 2; }
    s.chargeGlow.visible = Boolean(m.charge);
    if (m.charge) s.chargeGlow.scale.setScalar(.08 + .2 * clamp((T - m.charge.start) / Math.max(1, m.charge.windup || 12), 0, 1));
  });
}

// ---- Shots and effects with height ---------------------------------------------------------------------------------------

function trail(id, T, n) {
  const out = [], tick = Math.floor(T);
  for (let t = tick; t >= tick - n; t--) {
    const found = R.geometry[t]?.s?.find(p => p[0] === id);
    if (!found) break;
    out.push([found[2], found[3]]);
  }
  return out;
}

/** Where a seat's hand is in the arena at T (three coordinates), for chains. */
const handOf = (seat, live) => live[seat] ? at3(live[seat].at.x, SHOT_HEIGHT, live[seat].at.y, new THREE.Vector3()) : null;

function shots(T, k, live) {
  const tick = Math.floor(T), f = T - tick;
  const sample = R.geometry[tick], next = R.geometry[tick + 1];
  const current = R.frames[k].shots || [];
  const velocity = new Map(current.map(p => [p.id, [p.vx || 0, p.vy || 0]]));
  const points = sample?.s || current.map(p => [p.id, p.kind, p.x, p.y]);
  const ahead = new Map((next?.s || []).map(p => [p[0], p]));
  const previous = new Map((R.geometry[tick - 1]?.s || []).map(p => [p[0], p]));
  for (const [id, kind, x, y] of points) {
    const target = ahead.get(id), old = previous.get(id);
    const wx = mix(x, target?.[2] ?? x, f), wy = mix(y, target?.[3] ?? y, f);
    const [vx, vy] = velocity.get(id) || [0, 0];
    const dx = target ? target[2] - x : old ? x - old[2] : vx;
    const dy = target ? target[3] - y : old ? y - old[3] : vy;
    const owner = R.owners.get(id), team = TEAM[R.teamOf[owner] ?? 0];
    if (kind === "grenade" || kind === "slowfield") {
      // The shell in flight on its arc from the thrower to the landing point (the sample is the landing point).
      const lob = R.lobs.get(id);
      if (!lob) continue;
      const p = clamp((T - lob.tick) / (lob.impact_tick - lob.tick), 0, 1);
      const lift = SHOT_HEIGHT + 4 * p * (1 - p) * (2.5 + .12 * Math.hypot(lob.x - lob.from_x, lob.y - lob.from_y));
      const bx = mix(lob.from_x, lob.x, p), by = mix(lob.from_y, lob.y, p);
      ball("lob", kind === "slowfield" ? FX.slow : FX.danger, bx, lift, by, .2);
      ball("lob-halo", team.main, bx, lift, by, .34, .35);
      continue;
    }
    if (kind === "hook") {
      const hand = owner == null ? null : handOf(owner, live);
      const head = at3(wx, SHOT_HEIGHT, wy, new THREE.Vector3());
      if (hand) streak("chain", FX.hook, hand, head, .07, .9);
      ball("hook", FX.hook, wx, SHOT_HEIGHT, wy, Math.max(.12, R.rules.parts?.module?.hook?.radius || .17));
      continue;
    }
    if (kind === "missile") {
      const path = trail(id, T, 10);
      path.forEach(([tx, ty], i) => puff(tx, SHOT_HEIGHT, ty, .3 + i * .08, "#bec6d0", .4 * (1 - i / path.length)));
      const body = take("missile", () => {
        const group = new THREE.Group();
        const shell = new THREE.Mesh(new THREE.CylinderGeometry(.09, .09, .5, 10), new THREE.MeshStandardMaterial({color: "#e6ebef", roughness: .5}));
        shell.rotation.x = Math.PI / 2;
        const nose = new THREE.Mesh(new THREE.ConeGeometry(.09, .16, 10), new THREE.MeshStandardMaterial({color: "#ff5d5d"}));
        nose.rotation.x = Math.PI / 2; nose.position.z = .33;
        const fire = new THREE.Mesh(SPHERE, glow("#ffcf7a"));
        fire.scale.setScalar(.12); fire.position.z = -.3;
        group.add(shell, nose, fire);
        return group;
      });
      body.position.set(wx, SHOT_HEIGHT, -wy);
      body.lookAt(wx + dx, SHOT_HEIGHT, -(wy + dy));
      continue;
    }
    const spec = R.rules.parts?.weapon?.[kind], radius = spec?.radius || .13;
    if (kind === "cannon") {
      const path = trail(id, T, 3);
      if (path.length > 1) streak("cannon-trail", team.main, at3(path.at(-1)[0], SHOT_HEIGHT, path.at(-1)[1], v1), at3(wx, SHOT_HEIGHT, wy, new THREE.Vector3()), radius * 2.4, .6);
      ball("cannon", "#fffbe0", wx, SHOT_HEIGHT, wy, Math.max(.16, radius * 1.2));
      ball("cannon-halo", team.main, wx, SHOT_HEIGHT, wy, Math.max(.3, radius * 2.2), .45);
      continue;
    }
    // Repeater and shotgun tracers: a streak along the last two ticks, the true radius at the head.
    const tail = 1.8;
    streak("tracer", team.main, at3(wx - dx * tail, SHOT_HEIGHT, wy - dy * tail, v1), at3(wx, SHOT_HEIGHT, wy, new THREE.Vector3()), radius * 1.1, .5);
    ball("tracer-head", team.light, wx, SHOT_HEIGHT, wy, Math.max(.07, radius));
  }
  // Hook pulls: a chain from the puller to the pulled mech.
  live.forEach((m, seat) => {
    if (!m?.pulled) return;
    const from = handOf(m.pulled.by, live), to = handOf(seat, live);
    if (from && to) streak("chain", FX.hook, from, to, .07, .9);
  });
}

function sceneEffects(T, live) {
  const first = latest(R.events, T - 1.2 * R.rate, e => e.tick) + 1;
  for (let i = first; i < R.events.length && R.events[i].tick <= T; i++) {
    const e = R.events[i], age = T - e.tick;
    if (e.type === "out") {
      const w = R.wrecks.find(x => x.seat === e.seat);
      if (w && age < 10) ball("boom", "#ffb070", w.x, 1, w.y, radiusOf(e.seat) * (1.2 + 1.4 * ease(age / 10)), 1 - age / 10);
      continue;
    }
    if (e.type === "fire" && e.kind === "laser" && age < 7 && Number.isFinite(e.x + e.y + e.to_x + e.to_y)) {
      const f = age / 7, team = TEAM[R.teamOf[e.seat] ?? 0];
      const a = at3(e.x, SHOT_HEIGHT, e.y, v1), b = at3(e.to_x, SHOT_HEIGHT, e.to_y, new THREE.Vector3());
      streak("beam", team.main, a, b, .32 * (1 - f) + .04, .7 * (1 - f));
      streak("beam-core", "#ffffff", a, b, .1 * (1 - f) + .02, 1 - f);
      ball("beam-end", "#ffffff", e.to_x, SHOT_HEIGHT, e.to_y, .22 * (1 - f) + .04, .9 * (1 - f));
      continue;
    }
    if (e.type === "fire" && age < 3 && ["repeater", "shotgun", "cannon"].includes(e.kind) && seats[e.seat]?.root.visible) {
      // Muzzle flash ahead of the weapon.
      const where = seats[e.seat].muzzle.getWorldPosition(v1);
      const flash = take("muzzle", () => new THREE.Mesh(SPHERE, glow("#fff6c8")));
      flash.position.copy(where);
      flash.material.opacity = 1 - age / 3;
      flash.scale.setScalar((e.kind === "cannon" ? .55 : .3) * (1 - age / 3) + .05);
      continue;
    }
    if (e.type === "blast" && age < 10 && Number.isFinite(e.x + e.y))
      ball("blast", "#ffcf9a", e.x, .5, e.y, e.radius * (.3 + .7 * ease(age / 6)), .8 * (1 - age / 10));
  }
  // Smoke rising from wrecks, looping with T.
  for (const w of R.wrecks) {
    if (w.tick > T) continue;
    const r = radiusOf(w.seat);
    for (let i = 0; i < 4; i++) {
      const f = ((T - w.tick) / 50 + i / 4) % 1;
      puff(w.x + Math.sin(f * 6 + i) * r * .3, .8 + f * 2.6, w.y, r * (.7 + 1.2 * f), "#7e848c", .45 * (1 - f));
    }
  }
}

function zoneScene(T) {
  const z = zoneAt(T);
  const on = Boolean(z?.started);
  zoneWalls.forEach(w => { w.visible = on; });
  if (!on) return;
  const [north, south, west, east] = zoneWalls;
  north.position.set(0, ZONE_WALL / 2, -z.h); north.scale.x = 2 * z.w; north.rotation.y = 0;
  south.position.set(0, ZONE_WALL / 2, z.h); south.scale.x = 2 * z.w; south.rotation.y = 0;
  west.position.set(-z.w, ZONE_WALL / 2, 0); west.scale.x = 2 * z.h; west.rotation.y = Math.PI / 2;
  east.position.set(z.w, ZONE_WALL / 2, 0); east.scale.x = 2 * z.h; east.rotation.y = Math.PI / 2;
}

function packScene(T) {
  R.packs.forEach((pack, i) => {
    const model = packModels[i];
    if (!model) return;
    model.visible = pack.spans.some(span => span.start <= T && T < span.end);
    model.position.y = .45 + Math.sin(T * .15) * .06;
    model.rotation.y = T * .03;
  });
}

// ---- Overlay: text and bars over the picture -------------------------------------------------------------------------------

const overlayCtx = overlay.getContext("2d");
const projected = new THREE.Vector3();
/** Screen point (CSS pixels) of an arena point at height h, or null behind the camera. */
function screen(x, h, y) {
  projected.set(x, h, -y).project(camera);
  if (projected.z > 1) return null;
  return {x: (projected.x + 1) / 2 * overlay.clientWidth, y: (1 - projected.y) / 2 * overlay.clientHeight};
}

/** HP (white: damage of the last 0.6 s) and energy bars and the seat chip over the head, the state word above them,
    the name at the feet. Sizes follow S, the screen pixels of one arena unit at the centre. */
function overhead(seat, m, T, k, S) {
  const t = TEAM[m.team], p = R.frames[k].players[seat];
  const top = screen(m.at.x, (HEAD[R.loadouts[seat].chassis] || 2) + .35, m.at.y);
  if (!top) return;
  const h = clamp(.16 * S, 4, 8), chip = h + 6, width = clamp(2.1 * S, 34, 96);
  const x = top.x, y = top.y - h - 6;
  const hp = hpAt(T, seat), ghost = hpAt(Math.max(0, T - 18), seat), max = Math.max(1, p.max_hp);
  const left = x - (width + chip + 2) / 2 + chip + 2;
  box(left - chip - 2, y - 1, chip, chip, t.main, "#060b10", 2, 1);
  ctx.font = `900 ${Math.round(chip * .82)}px ${MONO}`; ctx.textAlign = "center"; ctx.textBaseline = "middle";
  ctx.fillStyle = "#061018"; ctx.fillText(String(seat + 1), left - chip / 2 - 2, y - 1 + chip / 2 + .5);
  box(left - 1, y - 1, width + 2, h + 2 + 4, "#060b10d8", null, 2);
  box(left, y, width * clamp(ghost / max, 0, 1), h, "#ffffffa0", null, 1);
  box(left, y, width * clamp(hp / max, 0, 1), h, hp / max < .3 ? "#ff6b6b" : t.main, null, 1);
  box(left, y + h + 1.5, width * clamp((p.energy ?? 0) / Math.max(1, p.capacity || 1), 0, 1), 2.5, FX.energy, null, 1);
  if (m.barrier > 0) box(left, y - 3.5, width * clamp(m.barrier / max, 0, 1), 2.5, FX.shield, null, 1);
  const word = m.stagger ? ["失衡", FX.stagger] : m.charge ? ["蓄力", FX.charge] : m.windup ? ["前摇", bladeColor(m.windup.kind)] :
               m.slowed ? ["减速", FX.slow] : null;
  if (word) label(word[0], x, y - Math.max(10, .32 * S), word[1], Math.round(clamp(.42 * S, 11, 16)), 800);
  if (m.stagger) for (let i = 0; i < 3; i++) {
    const a = T * .45 + i * Math.PI * 2 / 3, rr = m.r * S * 1.1;
    star(x + Math.cos(a) * rr, top.y + h + Math.sin(a) * rr * .35, clamp(.15 * S, 4, 8), "#f1e3ff");
  }
  const foot = screen(m.at.x, 0, m.at.y - m.r - .25);
  if (foot && S >= 8) label([...R.names[seat]].slice(0, 16).join(""), foot.x, foot.y + 6, t.light, Math.round(clamp(.36 * S, 10, 14)), 700);
}

function overlayText(T, k, live, S) {
  // Lob countdowns over the landing point.
  for (const g of R.lobs.values()) {
    if (!(g.tick <= T && T < g.impact_tick)) continue;
    const at = screen(g.x, 0, g.y + g.radius + .5), slow = g.kind === "slowfield";
    if (at) label((slow ? "减速 " : "") + ((g.impact_tick - T) / R.rate).toFixed(1) + "s", at.x, at.y,
                  slow ? "#e3fff2" : "#ffe0e4", Math.round(clamp(.5 * S, 12, 19)), 900, slow ? "#032a1a" : "#2a0309");
  }
  // Seconds until the next pack, in the last five.
  for (const pack of R.packs) {
    if (pack.spans.some(span => span.start <= T && T < span.end)) continue;
    const due = pack.next.filter(n => n.from <= T && n.at > T).at(-1);
    const at = due && due.at - T < 5 * R.rate ? screen(pack.x, .1, pack.y) : null;
    if (at) label(String(Math.ceil((due.at - T) / R.rate)), at.x, at.y, pack.kind === "repair" ? FX.repair : FX.shield, Math.round(clamp(.42 * S, 11, 15)), 800);
  }
  // The zone announced in the last five seconds before it starts.
  const zone = R.rules.zone;
  if (zone && T <= zone.start_tick && zone.start_tick - T < 5 * R.rate) {
    const at = screen(0, ZONE_WALL, zone.height / 2);
    if (at) label("缩圈 " + ((zone.start_tick - T) / R.rate).toFixed(1) + "s", at.x, at.y, "#ffd0d6", Math.round(clamp(.5 * S, 13, 19)), 900, "#2a0309");
  }
  live.forEach((m, seat) => { if (m) overhead(seat, m, T, k, S); });
  for (const w of R.wrecks) {
    if (w.tick > T || S < 8) continue;
    const at = screen(w.x, 0, w.y - radiusOf(w.seat) - .25);
    if (at) label([...R.names[w.seat]].slice(0, 16).join("") + " · 已击毁", at.x, at.y + 6, "#8a96a3", Math.round(clamp(.34 * S, 10, 13)), 700);
  }
  // Event marks: sparks and damage numbers at the hit, energy drained, pack amounts, blocks.
  const first = latest(R.events, T - 1.2 * R.rate, e => e.tick) + 1;
  for (let i = first; i < R.events.length && R.events[i].tick <= T; i++) {
    const e = R.events[i], age = T - e.tick;
    if (!Number.isFinite(e.x + e.y)) continue;
    const at = screen(e.x, SHOT_HEIGHT, e.y);
    if (!at) continue;
    const {x, y} = at;
    if (e.type === "hit" && age < 24) {
      if (age < 8) {
        const f = age / 8;
        for (let j = 0; j < 6; j++) {
          const a = j * Math.PI / 3 + e.tick * .7, d1 = (.15 + f * .5) * S, d2 = (.3 + f * .8) * S;
          line(x + Math.cos(a) * d1, y + Math.sin(a) * d1, x + Math.cos(a) * d2, y + Math.sin(a) * d2, `rgba(255,240,200,${1 - f})`, 2);
        }
      }
      if (e.damage > 0) {
        // Numbers fan out to the side so hits landing together stay readable.
        const big = e.damage >= 25, rise = ease(age / 24) * (.9 * S + 14), side = [1, -1, 0][i % 3] * Math.max(16, .7 * S);
        ctx.globalAlpha = clamp((24 - age) / 8, 0, 1);
        label("-" + Math.round(e.damage), x + side * ease(age / 6), y - .5 * S - rise, big ? "#fff3a6" : "#ffffff",
              big ? Math.round(clamp(.6 * S, 15, 26)) : Math.round(clamp(.42 * S, 11, 17)), 900);
        ctx.globalAlpha = 1;
      }
      if (e.drained > 0) {
        ctx.globalAlpha = clamp((24 - age) / 8, 0, 1);
        label("-" + Math.round(e.drained) + " 能量", x, y + .5 * S + ease(age / 24) * (.6 * S + 10), FX.energy, Math.round(clamp(.38 * S, 11, 15)), 900);
        ctx.globalAlpha = 1;
      }
    } else if (e.type === "pickup" && age < 24) {
      const color = e.kind === "repair" ? FX.repair : FX.shield;
      ctx.globalAlpha = clamp((24 - age) / 8, 0, 1);
      label((e.kind === "repair" ? "+" : "盾 +") + Math.round(e.amount), x, y - .6 * S - ease(age / 24) * (.8 * S + 12), color, Math.round(clamp(.5 * S, 13, 20)), 900);
      ctx.globalAlpha = 1;
    } else if (e.type === "block" && age < 14) {
      ctx.globalAlpha = 1 - age / 14;
      label("格挡", x, y - .6 * S - age / 14 * 10, FX.shield, Math.round(clamp(.4 * S, 11, 16)), 800);
      ctx.globalAlpha = 1;
    }
  }
  if (!view.clean) killBanner(T);

}

/** A banner over the arena for two seconds after each destruction. */
function killBanner(T) {
  const outs = R.events.filter(e => e.type === "out" && e.tick <= T && T - e.tick < 2.2 * R.rate);
  outs.forEach((e, i) => {
    const age = T - e.tick, w = overlay.clientWidth;
    const victim = TEAM[R.teamOf[e.seat]], by = e.attacker != null ? TEAM[R.teamOf[e.attacker]] : null;
    const y = 26 + i * 34, slide = (1 - ease(age / 6)) * 30;
    ctx.globalAlpha = clamp(Math.min(.5 + age / 4, (2.2 * R.rate - age) / 8), 0, 1);
    ctx.font = `800 15px ${FONT}`;
    const killer = e.attacker != null ? R.names[e.attacker] : "", victimName = R.names[e.seat];
    const verb = e.attacker != null ? "  击毁  " : e.reason === "zone" ? " 倒在圈外" : " 被击毁";
    const wk = killer ? ctx.measureText(killer).width : 0, wv = ctx.measureText(verb).width, wn = ctx.measureText(victimName).width;
    const total = wk + wv + wn + 34, left = w / 2 - total / 2;
    box(left, y - 14 + slide, total, 28, "#0a0f15e6", "#ffffff30", 6, 1);
    box(left, y - 14 + slide, 4, 28, by ? by.main : victim.main, null, 2);
    ctx.textAlign = "left"; ctx.textBaseline = "middle";
    let cx = left + 17;
    if (killer) { ctx.fillStyle = by.main; ctx.fillText(killer, cx, y + slide); cx += wk; }
    ctx.fillStyle = "#ffffff"; ctx.fillText(verb, cx, y + slide); cx += wv;
    ctx.fillStyle = victim.main; ctx.fillText(victimName, cx, y + slide);
    ctx.globalAlpha = 1;
  });
}

function drawOverlay(T, k, live) {
  ctx = overlayCtx;
  const dpr = devicePixelRatio || 1;
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, overlay.clientWidth, overlay.clientHeight);
  const a = screen(0, 0, 0), b = screen(1, 0, 0);
  const S = a && b ? Math.hypot(b.x - a.x, b.y - a.y) : 20;
  overlayText(T, k, live, S);
}

// ---- One picture ----------------------------------------------------------------------------------------------------------

function draw() {
  const T = view.T, k = latest(R.times, T, t => t);
  const live = states(T, k);
  for (const pool of pools.values()) pool.used = 0;
  poseMechs(T, k, live);
  scene.updateMatrixWorld();
  drawGround(T, live);
  zoneScene(T);
  packScene(T);
  shots(T, k, live);
  sceneEffects(T, live);
  for (const pool of pools.values()) for (let i = pool.used; i < pool.items.length; i++) pool.items[i].visible = false;
  renderer.render(scene, camera);
  drawOverlay(T, k, live);
}

const esc = value => String(value).replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));
const clock = t => { const secs = Math.max(0, Math.ceil(t / R.rate)); return Math.floor(secs / 60) + ":" + String(secs % 60).padStart(2, "0"); };
let boardMarkup = "", feedAt = null;

/** One card per mech, by team: seat, skin swatch, name and mech name, hit points (white: lost in the last 0.6 s),
    energy, the states that matter now, the loadout. */
function roster(T, k) {
  const cells = ["", ""];
  R.frames[k].players.forEach((p, seat) => {
    const loadout = R.loadouts[seat], out = T >= R.outAt[seat], t = TEAM[R.teamOf[seat]];
    const hp = out ? 0 : hpAt(T, seat), max = Math.max(1, p.max_hp), ghost = out ? 0 : hpAt(Math.max(0, T - 18), seat);
    const next = R.frames[k + 1]?.players[seat], states = [];
    if (out) states.push(["已击毁", "#8a96a3"]);
    else {
      if (timed(seat, "stagger", T, k)) states.push(["失衡", "var(--stagger)"]);
      if (["cannon", "laser"].includes(loadout.weapon) && timed(seat, "charge", T, k)) states.push(["蓄力", "var(--charge)"]);
      if (timed(seat, "melee", T, k)) states.push(["前摇", bladeColor(loadout.melee)]);
      if (timed(seat, "shield", T, k)) states.push(["护盾", "var(--shield)"]);
      if (timed(seat, "dash", T, k)) states.push(["冲刺", t.main]);
      if (during(R.seats[seat].pulled, T)) states.push(["被钩", "var(--hook)"]);
      if ((p.slow || 0) > 0 || (next?.slow || 0) > 0) states.push(["减速", "var(--slow)"]);
      const barrier = T > R.times[k] && next ? next.barrier || 0 : p.barrier || 0;
      if (barrier > 0) states.push(["盾 " + Math.ceil(barrier), "var(--shield)"]);
      const z = zoneAt(T), at = position(T, k, seat);
      if (z?.started && at && (Math.abs(at.x) > z.w || Math.abs(at.y) > z.h)) states.push(["圈外", "var(--danger)"]);
    }
    const skin = library.skins[R.skins?.[seat]];
    const swatch = skin ? `<i class="swatch" style="background:linear-gradient(${skin.colors.armor} 55%, ${skin.colors.team} 55%)" title="${esc(skin.name)}"></i>` : "";
    const gear = [loadout.chassis, loadout.weapon, loadout.melee, loadout.module, loadout.booster, loadout.generator]
      .filter(id => id && id !== "none").map(id => `<li>${esc(NAMES[id] || id)}</li>`).join("");
    const energy = out ? 0 : clamp((p.energy ?? 0) / Math.max(1, p.capacity || 1), 0, 1);
    cells[R.teamOf[seat]] += `<article class="mech${out ? " out" : ""}" data-seat="${seat}" style="--c:${t.main}">
      <div class="line"><span class="seat">${seat + 1}</span>${swatch}<strong>${esc(R.names[seat])}</strong>${R.mechNames[seat] && keys.get("anon") !== "1" ? `<span class="mech-name">「${esc(R.mechNames[seat])}」</span>` : ""}
        <span class="hp">${Math.ceil(hp)}<small>/${Math.round(max)}</small></span></div>
      <div class="track${hp / max < .3 ? " low" : ""}"><b style="width:${(clamp(ghost / max, 0, 1) * 100).toFixed(1)}%"></b><i style="width:${(clamp(hp / max, 0, 1) * 100).toFixed(1)}%"></i></div>
      <div class="track energy"><i style="width:${(energy * 100).toFixed(1)}%"></i></div>
      <span class="states">${states.map(([text, color]) => `<em style="--k:${color}">${text}</em>`).join("")}</span>
      <ul class="parts">${gear}</ul>
    </article>`;
  });
  return cells.map((contents, team) => `<div class="team">${contents}</div>`).join("");
}

function describe(e) {
  const name = i => `<b class="who t${R.teamOf[i] ?? 0}">${esc(R.names[i] || "机甲")}</b>`;
  if (e.type === "out") return e.attacker != null ? name(e.attacker) + " 击毁 " + name(e.seat) : name(e.seat) + (e.reason === "zone" ? " 倒在圈外" : " 被击毁");
  if (e.type === "pickup") return name(e.seat) + (e.kind === "repair" ? " 拿到修理包 +" : " 拿到护盾包 +") + Math.round(e.amount);
  if (e.type === "field") return name(e.seat) + " 的减速领域落地";
  if (e.type === "fire" && e.kind === "slowfield") return name(e.seat) + " 投出减速领域";
  if (e.type === "fire" && e.kind === "grenade") return name(e.seat) + " 发射榴弹";
  if (e.type === "charge") return name(e.seat) + " 开始蓄力";
  if (e.type === "swing") return name(e.seat) + " 挥出" + (NAMES[e.kind] || "近战");
  if (e.type === "blast") return name(e.seat) + " 的榴弹引爆";
  if (e.type === "stagger") return name(e.attacker) + " 打出失衡 · " + name(e.target);
  if (e.type === "hook") return name(e.attacker) + " 钩中 " + name(e.target);
  if (e.type === "block") return name(e.target) + " 举盾挡下 " + name(e.attacker) + " 的攻击";
  return name(e.attacker) + " 命中 " + name(e.target) + `<span class="dmg">${Math.round(e.damage)}</span>`;
}
const TAGS = {out: "击毁", hit: "命中", hook: "钩爪", block: "格挡", charge: "蓄力", stagger: "失衡", swing: "近战", blast: "爆炸", fire: "投掷",
              pickup: "补给", field: "领域"};

function tickSounds(k) {
  const list = [...(R.byTick.get(k) || [])];
  if (k === R.rules.zone?.start_tick) list.push({type: "zone", tick: k});
  const half = GAIT.cycle / 2;
  R.loadouts.forEach((loadout, seat) => {
    const walk = R.motion[seat].walk;
    if (loadout.chassis === "light" && k > 0 && k < walk.length && Math.floor(walk[k] / half) > Math.floor(walk[k - 1] / half))
      list.push({type: "step", seat, tick: k});
  });
  return list;
}

  function load(replay, reset, human) {
    const skins = R?.skins;
    R = index(replay);
    R.motion = motion();
    R.byTick = new Map();
    for (const e of R.events) (R.byTick.get(e.tick) || R.byTick.set(e.tick, []).get(e.tick)).push(e);
    if (reset) {
      if (human) keys.set('seat','0'); else keys.delete('seat');
      if (Array.isArray(replay.header.skinKeys)) keys.set('skins', replay.header.skinKeys.join(','));
      else keys.delete('skins');
      R.keys = R.names.map(n=>n==='豆包'?'doubao':n==='混元'?'hy':null);
      arena(R.stage);
      placeMechs();
    } else R.skins = skins;
  }
  return {
    load, world, camera, renderer, tickSounds, describe, tags:TAGS,
    get replay(){ return R },
    pose(tick){ view.T=clamp(tick,0,R.end); draw(); },
    roster(tick){ return roster(tick,latest(R.times,tick,t=>t)) },
    state(){ return {tick:view.T,skins:R?.skins,triangles:renderer.info.render.triangles,
      actors:seats.map(s=>({visible:s.root.visible,walk:s.rig.legs?.length||0,wheels:s.rig.wheels?.length||0}))}; }
  };
}
