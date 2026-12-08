// Which character sits in which seat, and which clip a player shows at replay time `sec` (and how far into
// it). Pure: it reads only the recorded frames, so the same moment always gets the same pose, whichever way
// the replay is scrubbed.
//
// p: [x,y,aimx,aimy,hp,alive,stamina,lv,charge,coat,medkit,bat,stun,dp_stage,dp_ax,dp_ay,exhausted,
//     steal_ticks,steal_target,melee,nocked]
// clips: { name: duration seconds }; release: when bow_draw lets the arrow go.

import { isSparringTeam } from './team_style.js';

export const CHARACTERS = ['astra', 'deepseek', 'fable', 'gemini', 'gemini_carbon', 'glm', 'kimi', 'minimax', 'opus', 'qwen', 'sol', 'stepfun'];
// Official sparring bots (tier policies, the starter, stand-in teammates) are drawn as one neutral robot
// (bot_rig.js), never as a contestant's character; several seats may share it.
export const SPARRING = 'sparring';
const SPARRING_RE = /陪练|sparring|stand-?in|^tier\d|^starter|^style:/i;

// Seats that name no known character: the formal match-01 lineup (team 0, 1, 2 × slot 0–3).
export const DEFAULT_LINEUP = ['fable', 'opus', 'qwen', 'minimax', 'gemini', 'gemini_carbon', 'kimi', 'deepseek', 'astra', 'sol', 'stepfun', 'glm'];
const ALIAS = {
  step: 'stepfun', 'step娘': 'stepfun', carbon: 'gemini_carbon', 'gemini-carbon': 'gemini_carbon', gemini_s: 'gemini_carbon',
  neon: 'gemini', claude: 'opus', 'white-dragon': 'astra', '白龙娘': 'astra',
};

function keyOf(text) {
  if (!text || typeof text !== 'string') return null;
  const t = text.trim().toLowerCase();
  if (SPARRING_RE.test(t)) return SPARRING;
  if (CHARACTERS.includes(t)) return t;
  if (ALIAS[t]) return ALIAS[t];
  const head = t.split(/[\s_\-·:/]+/)[0];
  if (CHARACTERS.includes(head)) return head;
  return ALIAS[head] || null;
}

// One character per seat: the replay's explicit `character`, else its display label, else the default
// lineup, never giving two seats the same character while another is unused. A seat that names nobody on a
// sparring team (replays with no seat table name their teams `tier3_strong` and the like) is the robot.
export function lineupFor(seats, teams) {
  const bySeat = new Map((seats || []).map((s) => [s.seat, s]));
  const squad = { seats: seats || [], teams: teams || [] };
  const sparringTeam = [0, 1, 2].map((t) => isSparringTeam(squad, t));
  const out = new Array(12).fill(null);
  const used = new Set();
  for (let i = 0; i < 12; i++) {
    const s = bySeat.get(i);
    if (s?.character === 'player') { out[i] = 'player'; continue; }
    const k = keyOf(s?.character) || keyOf(s?.label) || keyOf(s?.entrant);
    if (k === SPARRING || (!k && sparringTeam[Math.floor(i / 4)])) out[i] = SPARRING;
    else if (k && !used.has(k)) { out[i] = k; used.add(k); }
  }
  for (let i = 0; i < 12; i++) {
    if (out[i]) continue;
    const k = !used.has(DEFAULT_LINEUP[i]) ? DEFAULT_LINEUP[i] : CHARACTERS.find((c) => !used.has(c)) || DEFAULT_LINEUP[i];
    out[i] = k; used.add(k);
  }
  return out;
}

const MAX_BACK = 120;   // frames looked back for the start of a state (24 s at 5 frames/s)

export function poseFor(replay, idx, sec, pid, clips, release = 2.6) {
  const frames = replay.frames, rate = replay.tick_rate;
  const p = frames[idx].p[pid];
  const team = Math.floor(pid / 4);
  const dur = (n) => clips[n] ?? 1;
  const at = (k) => frames[k].t / rate;
  // Seconds since the unbroken run of frames ending at idx that all satisfy `pred` began.
  const since = (pred) => {
    let k = idx;
    while (k > 0 && idx - k < MAX_BACK && pred(frames[k - 1].p[pid], frames[k - 1])) k--;
    return Math.max(0, sec - at(k));
  };
  // The latest frame index k <= idx, no older than `window` s, where pred(k) holds; -1 if none.
  const latest = (window, pred) => {
    for (let k = idx; k >= 0 && sec - at(k) <= window; k--) if (pred(k)) return k;
    return -1;
  };
  const loop = (clip, t) => ({ clip, time: ((t % dur(clip)) + dur(clip)) % dur(clip) });
  const once = (clip, t) => ({ clip, time: Math.max(0, Math.min(t, dur(clip) - 1e-3)) });
  const phase = (pid * 0.37) % 1;   // so a crowd does not walk in step

  if (p[12]) return loop('stun', since((q) => q[12]));
  if (p[13] > 0) return once('dragon', since((q) => q[13] > 0));
  if (p[19]) return once('stab', since((q) => q[19]));
  if (p[16]) return loop('spent', since((q) => q[16]));
  if (p[17] > 0) return loop('steal', since((q) => q[17] > 0));

  // Back on their feet after dying.
  const dead = latest(dur('respawn'), (k) => !frames[k].p[pid][5]);
  if (dead >= 0 && dead < idx) return once('respawn', sec - at(dead + 1));

  // Slide-step (including MH charge-slide while aiming!): a fresh afterimage of this team behind the player.
  const sliding = (q, f) => (f.af || []).some((a) => a[0] === team && a[3] >= 5 && Math.hypot(a[1] - q[0], a[2] - q[1]) < 3.4);
  if (sliding(p, frames[idx])) return once('charge_slide', since(sliding));

  const aiming = (q) => q[11] < 0 && (q[7] > 0 || q[8] > 0);
  const hold = Math.max(0, release - 0.06);
  if (aiming(p)) return once('bow_draw', Math.min(hold, since(aiming)));

  // Hurt: hp dropped a moment ago.
  const hurt = latest(dur('hit'), (k) => k > 0 && frames[k].p[pid][4] < frames[k - 1].p[pid][4] - 0.5);
  if (hurt >= 0) return once('hit', sec - at(hurt));

  // The arrow just left: the rest of bow_draw from the release.
  const drawn = latest(dur('bow_draw') - hold, (k) => aiming(frames[k].p[pid]));
  if (drawn >= 0 && drawn < idx && p[11] < 0) return once('bow_draw', hold + sec - at(drawn + 1));

  // Threw a molotov: a fresh bottle of this team that left from where the player stands.
  let thrown = -1;
  latest(dur('throw'), (k) => (frames[k].mf || []).some((m) => {
    const ok = m[0] === team && m[5] <= replay.decision_ticks && Math.hypot(m[1] - p[0], m[2] - p[1]) < 1.2;
    if (ok) thrown = (frames[k].t - m[5]) / rate;
    return ok;
  }));
  if (thrown >= 0) return once('throw', sec - thrown + 0.25);

  if (p[11] >= 0) return loop('carry', sec + phase * dur('carry'));
  const f1 = frames[Math.min(frames.length - 1, idx + 1)];
  const q1 = f1.p[pid][0] === null ? p : f1.p[pid];
  const dt = Math.max(1e-6, (f1.t - frames[idx].t) / rate);
  if (Math.hypot(q1[0] - p[0], q1[1] - p[1]) / dt > 0.6) return loop('run', sec + phase * dur('run'));
  return loop('idle', sec + phase * dur('idle'));
}
