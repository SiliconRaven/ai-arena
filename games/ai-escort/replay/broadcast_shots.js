// Camera cuts are selected once from recorded match time. Playback and seeking only sample the plan.
import { seatNames, teamStyles } from './team_style.js';
// Team names follow the team's colour (橙队 / 紫队 / 绿队 …); players go by their roster name when there is one.
let teams = teamStyles(null).map((s) => s.name);
let names = seatNames(null);
const GROUND = 0, CARRIED = 1, CART = 2, CHARGER = 3;
const HOLD = 3.4, PRE_ROLL = 1.0, IDLE_CUT = 8.5, TRANSITION = 1.2;
const clamp = (x, lo, hi) => Math.min(hi, Math.max(lo, x));
const mix = (a, b, t) => a + (b - a) * t;
const clock = (e) => e.k ?? e.kind;
const previewTitles = {steal: '电池争夺', pickup: '电池现场', charge: '充电桩', install: '推车近景',
  powerOut: '车载电量', lead: '推进实况', escortKill: '护送交锋', finish: '终点前', timeout: '终场前'};

function lastIndexAt(items, time, key) {
  let lo = 0, hi = items.length;
  while (lo < hi) {
    const mid = Math.floor((lo + hi) / 2);
    if (items[mid][key] <= time) lo = mid + 1;
    else hi = mid;
  }
  return Math.max(0, lo - 1);
}

function leaders(frame) {
  const best = Math.max(...frame.c.map(cart => cart[2]));
  return teams.map((_, t) => t).filter(t => best - frame.c[t][2] <= 1e-6);
}

function shot(at, kind, team, pid, title, detail, focus, zoom, priority) {
  return {at, kind, team, pid, title, detail, focus, zoom, priority};
}

const cart = id => ({type: 'c', id});
const cell = (x, y) => ({x, y});
const battery = id => ({type: 'b', id});
const seat = pid => names[pid];
const percent = n => `${Math.round(n * 10) / 10}%`;

function stealShot(replay, event) {
  const {frames, tick_rate: rate} = replay;
  const i = lastIndexAt(frames, event.t, 't');
  const before = frames[i], after = frames[i + 1];
  const source = /stole T([0-2]) (cart|charging) battery/.exec(event.msg ?? '');
  let detail = source ? `${teams[Number(source[1])]}的${source[2] === 'cart' ? '车载电池' : '桩上电池'}被取走` : '敌方电池被取走';
  let pid = -1, focus = cell(event.x, event.y);

  // The event is logged during a tick; the two surrounding snapshots are its before/after states.
  // Attribute only when one visible channel, source location and subsequent carrier all agree.
  if (after && before.t <= event.t && event.t < after.t && after.t - before.t <= (replay.decision_ticks ?? 1)) {
    const matches = [];
    for (let id = 0; id < before.b.length; ++id) {
      const old = before.b[id], next = after.b[id];
      if ((old[3] !== CART && old[3] !== CHARGER) || next[3] !== CARRIED) continue;
      const owner = old[3] === CART ? old[4] : before.ch?.[old[4]]?.[1];
      if (!teams[owner] || owner === event.team || Math.floor(next[4] / 4) !== event.team) continue;
      if (source && (owner !== Number(source[1]) || (old[3] === CART) !== (source[2] === 'cart'))) continue;
      if (Math.hypot(old[0] - event.x, old[1] - event.y) > 0.65
          || Math.hypot(next[0] - event.x, next[1] - event.y) > 3) continue;
      const target = old[3] === CART ? old[4] : 10 + old[4];
      const channelers = before.p.map((p, index) =>
        Math.floor(index / 4) === event.team && p[5] && p[17] > 0 && p[18] === target ? index : -1
      ).filter(index => index >= 0);
      if (channelers.length === 1 && channelers[0] === next[4] && after.p[next[4]]?.[11] === id) {
        matches.push({id, pid: next[4], owner, object: old[3] === CART ? '推车' : '充电桩'});
      }
    }
    if (matches.length === 1) {
      const m = matches[0];
      pid = m.pid;
      focus = battery(m.id);
      detail = m.object === '充电桩' ? `${seat(pid)}从桩上取走${teams[m.owner]}电池`
        : `${seat(pid)}从${teams[m.owner]}推车取走电池`;
    }
  }
  const cut = shot(event.t / rate, 'steal', event.team, pid, `${teams[event.team]}偷电得手`, detail, focus, 2.45, 80);
  if (source) cut.site = {x:event.x, y:event.y, label:source[2] === 'cart' ? '取电时的车位' : '取电桩'};
  return cut;
}

function findMoments(replay, rate) {
  const {frames} = replay;
  const moments = [];
  let previousLeader = -1;
  for (let i = 1; i < frames.length; ++i) {
    const before = frames[i - 1], now = frames[i], at = now.t / rate;
    for (let id = 0; id < now.b.length; ++id) {
      const old = before.b[id], b = now.b[id];
      if (b[3] === old[3] && b[4] === old[4]) continue;
      const focus = battery(id);
      if (b[3] === CARRIED) {
        const pid = b[4], t = Math.floor(pid / 4);
        const owner = old[3] === CART ? old[4] : old[3] === CHARGER ? before.ch?.[old[4]]?.[1] : undefined;
        let action = '持有电池';
        if (old[3] === GROUND) action = '捡起电池';
        else if (owner === t) action = old[3] === CHARGER ? '从桩上取电' : '从车上取电';
        moments.push(shot(at, 'pickup', t, pid, `${teams[t]}${action}`,
          `${pid % 4 + 1}号位 · 电量 ${percent(b[2])}`, focus, 2.3, 42));
      } else if (b[3] === CHARGER) {
        const t = now.ch?.[b[4]]?.[1] ?? (old[3] === CARRIED ? Math.floor(old[4] / 4) : -1);
        if (teams[t]) moments.push(shot(at, 'charge', t, -1, `${teams[t]}开始充电`,
          `电池已接入 ${b[4] + 1} 号桩`, cell(b[0], b[1]), 2.1, 50));
      } else if (b[3] === CART) {
        const t = b[4];
        const action = before.c[t][3] >= 0 ? '更换车载电池' : '装车供电';
        moments.push(shot(at, 'install', t, -1, `${teams[t]}${action}`,
          `车载电量 ${percent(b[2])}，推车进度 ${percent(now.c[t][2])}`, cart(t), 2.25, 68));
      }
    }
    for (let t = 0; t < now.c.length; ++t) {
      const c = now.c[t];
      if (before.c[t][2] < 90 && c[2] >= 90) {
        moments.push(shot(at, 'lead', t, -1, `${teams[t]}逼近终点`,
          `推车进度 ${percent(c[2])}`, cart(t), 2.25, 70));
      }
      if (before.c[t][4] && !c[4] && c[3] >= 0 && now.b[c[3]][2] <= 0) {
        moments.push(shot(at, 'powerOut', t, -1, `${teams[t]}推车断电`,
          `车载电池耗尽，停在 ${percent(c[2])}`, cart(t), 2.15, 47));
      }
    }
    const ahead = leaders(now);
    if (ahead.length === 1) {
      const t = ahead[0];
      if (previousLeader >= 0 && previousLeader !== t) {
        moments.push(shot(at, 'lead', t, -1, `${teams[t]}取得领先`,
          `推进至 ${percent(now.c[t][2])}`, cart(t), 2.0, 58));
      }
      previousLeader = t;
    }
  }

  for (const e of replay.events ?? []) {
    const kind = clock(e);
    const at = e.t / rate;
    if (kind === 'battery_steal') {
      moments.push(stealShot(replay, e));
    } else if (kind === 'kill') {
      // Only a confirmed carrier or a player actually channeling a steal gets a combat cut.
      const victim = /T([0-2])P([0-3])$/.exec(e.msg ?? '');
      if (!victim) continue;
      const pid = Number(victim[1]) * 4 + Number(victim[2]);
      const p = frames[lastIndexAt(frames, e.t, 't')].p[pid];
      if (!p?.[5] || (p[11] < 0 && !(p[17] > 0)) || Math.hypot(p[0] - e.x, p[1] - e.y) > 3) continue;
      const what = p[11] >= 0 ? '持电队员' : '偷电队员';
      moments.push(shot(at, 'escortKill', e.team, -1, `${what}被击倒`,
        `${teams[e.team]}击倒${seat(pid)}`, cell(e.x, e.y), 2.4, 33));
    }
  }
  return moments;
}

function idleShot(replay, at, n) {
  const f = replay.frames[lastIndexAt(replay.frames, at * replay.tick_rate, 't')];
  const first = (Math.abs(Math.trunc(replay.seed ?? 0)) % 3 + n) % 3;
  for (let k = 0; k < 3; ++k) {
    const t = (first + k) % 3;
    const id = f.b.findIndex(b => b[3] === CARRIED && Math.floor(b[4] / 4) === t);
    if (id >= 0) {
      const pid = f.b[id][4];
      return shot(at, 'transport', t, pid, `${teams[t]}运电`,
        `${seat(pid)}持有电池`, battery(id), 2.25, 0);
    }
  }
  return shot(at, 'field', first, -1, `${teams[first]}推车`,
    `推进进度 ${percent(f.c[first][2])}`, cart(first), 1.65, 0);
}

// Plan shots use seconds for start/end/at. "at" is the recorded moment; a cut can begin slightly earlier.
export function buildBroadcast(replay) {
  const styles = teamStyles(replay);
  teams = styles.map((s) => s.name);
  names = seatNames(replay.seats, styles);
  const {frames, tick_rate: rate} = replay;
  const last = frames.at(-1), duration = last.t / rate;
  const center = cell(replay.map.width / 2, replay.map.height / 2);
  const opening = shot(0, 'opening', -1, -1, '先把车推到 100%', '三队各有一辆车，中央还有一块电池可抢。', center, 0.94, 0);
  opening.start = 0;
  const shots = [opening];
  const events = findMoments(replay, rate);
  const endEvent = (replay.events ?? []).find(e => clock(e) === 'match_end');
  const top = leaders(last), finish = last.c[top[0]][2] >= 100;
  if (endEvent || finish) {
    const t = top.length === 1 ? top[0] : -1;
    const title = finish ? (t >= 0 ? `${teams[t]}冲线` : '同时冲线') : '时间到';
    const result = t >= 0 ? `${teams[t]}第一，进度 ${percent(last.c[t][2])}`
      : `${top.map(id => teams[id]).join('、')}并列第一`;
    const final = shot(duration, finish ? 'finish' : 'timeout', t, -1, title, result,
      t >= 0 ? cart(t) : center, t >= 0 ? 2 : 1, 100);
    final.start = Math.max(Math.min(duration, 3.5), duration - 3.8);
    shots.push(final);
  }

  // Reserve the decisive plays first so nearby lower-priority moments never displace a steal or finish.
  const startOfPlay = Math.min(duration, 3.5);
  for (const m of events.sort((a, b) => b.priority - a.priority || a.at - b.at)) {
    m.start = Math.max(startOfPlay, m.at - PRE_ROLL);
    if (m.at < startOfPlay || m.start > duration - HOLD
        || shots.some(s => Math.abs(m.start - s.start) < HOLD)) continue;
    shots.push(m);
  }
  shots.sort((a, b) => a.start - b.start);
  const scheduled = [];
  let n = 0;
  for (let i = 0; i < shots.length; ++i) {
    const s = shots[i], until = shots[i + 1]?.start ?? duration;
    scheduled.push(s);
    let at = s.kind === 'opening' ? startOfPlay : s.start + IDLE_CUT;
    while (at > s.start && until - at >= HOLD) {
      const cut = idleShot(replay, at, n++);
      cut.start = at;
      scheduled.push(cut);
      at += IDLE_CUT;
    }
  }
  scheduled.forEach((s, i) => { s.end = scheduled[i + 1]?.start ?? duration; });
  return {shots: scheduled, duration, frames, rate};
}

function target(plan, s, sec) {
  if (!s.focus.type) return s.focus;
  const tick = sec * plan.rate;
  const i = lastIndexAt(plan.frames, tick, 't'), f = plan.frames[i], g = plan.frames[i + 1] ?? f;
  const a = f[s.focus.type][s.focus.id], b = g[s.focus.type][s.focus.id];
  const u = clamp((tick - f.t) / (g.t - f.t || 1), 0, 1);
  return cell(mix(a[0], b[0], u), mix(a[1], b[1], u));
}

export function broadcastAt(plan, seconds) {
  const t = clamp(seconds, 0, plan.duration);
  const index = lastIndexAt(plan.shots, t, 'start');
  const s = plan.shots[index];
  const dest = target(plan, s, t);
  let {x, y} = dest, zoom = s.zoom;
  if (index && t - s.start < TRANSITION) {
    const prev = plan.shots[index - 1];
    const from = target(plan, prev, t);
    const u = clamp((t - s.start) / TRANSITION, 0, 1), ease = u * u * (3 - 2 * u);
    x = mix(from.x, x, ease); y = mix(from.y, y, ease); zoom = mix(prev.zoom, zoom, ease);
  }
  // Pre-roll can frame the play, but must not announce the outcome before it happens.
  if (t < s.at) {
    return {...s, index, x, y, zoom, title: previewTitles[s.kind], detail: '', team: -1, pid: -1};
  }
  if (s.kind !== 'field' && s.kind !== 'transport') return {...s, index, x, y, zoom};
  const now = plan.frames[lastIndexAt(plan.frames, t * plan.rate, 't')];
  if (s.kind === 'field') {
    return {...s, index, x, y, zoom, detail: `推进进度 ${percent(now.c[s.team][2])}`};
  }
  const b = now.b[s.focus.id];
  if (b[3] === CARRIED) {
    const team = Math.floor(b[4] / 4);
    return {...s, index, x, y, zoom, team, pid: b[4], title: `${teams[team]}运电`,
      detail: `${b[4] % 4 + 1}号位 · 电量 ${percent(b[2])}`};
  }
  const team = b[3] === CART ? b[4] : b[3] === CHARGER ? now.ch?.[b[4]]?.[1] ?? -1 : -1;
  const title = b[3] === CART ? '电池已装车' : b[3] === CHARGER ? '电池在充电桩' : '地面电池';
  return {...s, index, x, y, zoom, team, pid: -1, title, detail: `电量 ${percent(b[2])}`};
}
