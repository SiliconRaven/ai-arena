// Team colours follow who the team is (user, 2026-12-05): the GPT team is green, the Claude team orange and
// the Gemini team purple, whatever engine index they play at. A replay with no AI team (sparring tiers,
// starter) keeps the index colours orange, white, purple. Next to an AI team, a sparring team takes a neutral
// white or grey, never a colour that reads as another AI (user, 2026-12-08). Pure: no DOM, no three.js.

const PALETTE = {
  orange: { hex: '#ff7a1a', text: '#ffffff', cast: '#ff9a4d', side: '橙' },
  white: { hex: '#f5f7fa', text: '#1e293b', cast: '#f8fafc', side: '白' },
  purple: { hex: '#9b5cff', text: '#ffffff', cast: '#b88cff', side: '紫' },
  green: { hex: '#22c55e', text: '#052e16', cast: '#4ade80', side: '绿' },
  grey: { hex: '#94a3b8', text: '#0f172a', cast: '#cbd5e1', side: '灰' },
};
const BY_AI = { claude: 'orange', gemini: 'purple', gpt: 'green' };
const BY_INDEX = ['orange', 'white', 'purple'];

function aiIn(text) {
  const s = String(text ?? '');
  if (/claude|anthropic/i.test(s)) return 'claude';
  if (/gemini|google|\bagy\b|antigravity/i.test(s)) return 'gemini';
  if (/\bgpt|openai|\bcodex\b/i.test(s)) return 'gpt';
  return null;
}

// Which AI a team is: its name first, else what its seats' models and harnesses agree on.
export function teamAi(replay, t) {
  const named = aiIn(replay?.teams?.[t]?.name);
  if (named) return named;
  const votes = (replay?.seats || []).filter((s) => s?.team === t)
    .map((s) => aiIn(s.model) || aiIn(s.harness)).filter(Boolean);
  return votes.length && votes.every((v) => v === votes[0]) ? votes[0] : null;
}

const SPARRING_RE = /陪练|sparring|stand-?in|tier\d|starter|style:/i;

// A team of official sparring bots: its name says so, or every seat of it does.
export function isSparringTeam(replay, t) {
  if (SPARRING_RE.test(String(replay?.teams?.[t]?.name ?? ''))) return true;
  const seats = (replay?.seats || []).filter((s) => s?.team === t);
  return seats.length > 0 && seats.every((s) => SPARRING_RE.test(`${s.label ?? ''} ${s.entrant ?? ''} ${s.character ?? ''}`));
}

export function teamStyles(replay) {
  const ais = [0, 1, 2].map((t) => teamAi(replay, t));
  const keys = ais.map((ai, t) => (ai && ais.indexOf(ai) === t ? BY_AI[ai] : null));
  if (keys.some(Boolean)) {
    for (let t = 0; t < 3; t++) {
      if (!keys[t] && isSparringTeam(replay, t)) keys[t] = ['white', 'grey'].find((k) => !keys.includes(k)) ?? null;
    }
  }
  // Other teams keep their index colour when it is free, then take the first colour nobody uses.
  for (let t = 0; t < 3; t++) if (!keys[t] && !keys.includes(BY_INDEX[t])) keys[t] = BY_INDEX[t];
  for (let t = 0; t < 3; t++) if (!keys[t]) keys[t] = ['orange', 'white', 'purple', 'green'].find((k) => !keys.includes(k));
  return keys.map((key, t) => ({ ...PALETTE[key], key, ai: keys[t] === BY_AI[ais[t]] ? ais[t] : null, name: PALETTE[key].side + '队' }));
}

// Display name per seat: the roster label, or the team and slot when there is none; a label two seats share
// gets the position added.
export function seatNames(seats, styles = BY_INDEX.map((k) => PALETTE[k])) {
  const names = new Array(12).fill('');
  for (const seat of Array.isArray(seats) ? seats : []) {
    if (Number.isInteger(seat?.seat) && seat.seat >= 0 && seat.seat < 12 && typeof seat.label === 'string') {
      names[seat.seat] = seat.label.trim();
    }
  }
  return names.map((name, pid) => {
    const position = styles[Math.floor(pid / 4)].side + '队' + (pid % 4 + 1) + '号位';
    if (!name) return position;
    return names.indexOf(name) === names.lastIndexOf(name) ? name : name + '（' + position + '）';
  });
}

// An event line as parts: plain strings, { pid } for a player and { team } for a team.
const HOW = { bare: '射倒', melee: '戳倒', molotov: '烧倒', blast: '炸倒', dragon_piercer: '龙矢击倒' };
export function eventParts(ev) {
  const msg = String(ev?.msg ?? '');
  const kind = ev?.k ?? ev?.kind;
  const player = (t, p) => ({ pid: Number(t) * 4 + Number(p) });
  let m;
  if ((kind === 'kill' || kind === 'ff_kill') && (m = /^T(\d)P(\d)(?: \+A\(P(\d)\))? (?:\[(\w+)\]|FF\((\w+)\)) T(\d)P(\d)/.exec(msg))) {
    const parts = [player(m[1], m[2])];
    if (m[3] !== undefined) parts.push('（助攻 ', player(m[1], m[3]), '）');
    if (m[5]) parts.push(' 误伤队友 ', player(m[6], m[7]));
    else parts.push(` ${HOW[m[4]] ?? '击倒'} `, player(m[6], m[7]));
    return parts;
  }
  if ((m = /^T(\d) molotov fire!/.exec(msg))) return [{ team: +m[1] }, ' 扔出燃烧瓶'];
  if ((m = /^T(\d) charging/.exec(msg))) return [{ team: +m[1] }, ' 开始充电'];
  if ((m = /^T(\d) stole T(\d) (cart|charging) battery/.exec(msg))) {
    return [{ team: +m[1] }, ' 偷走 ', { team: +m[2] }, m[3] === 'cart' ? ' 的车载电池' : ' 的桩上电池'];
  }
  if ((m = /^T(\d) drone shot down/.exec(msg))) return [{ team: +m[1] }, ' 的无人机被击落'];
  if ((m = /^T(\d) reached ([\d.]+)%/.exec(msg))) return [{ team: +m[1] }, ` 推到 ${m[2]}%`];
  if ((m = /^Battery ([\d.]+)% charged/.exec(msg))) return [`电池充满 ${m[1]}%`];
  // Anything else: names for the codes, the rest as written.
  const parts = [];
  let last = 0;
  for (const x of msg.matchAll(/T(\d)P(\d)|\bT(\d)\b/g)) {
    if (x.index > last) parts.push(msg.slice(last, x.index));
    parts.push(x[3] !== undefined ? { team: +x[3] } : player(x[1], x[2]));
    last = x.index + x[0].length;
  }
  if (last < msg.length) parts.push(msg.slice(last));
  return parts;
}
