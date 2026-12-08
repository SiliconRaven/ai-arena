// Players' team chat, reworded for viewers (user, 2026-12-05: "把选手的话翻译成更容易让人听懂的，比如2号弓手直接叫名字").
// The teams' codebooks write numbers their own way: player, battery and charger numbers, team indices and grid
// cells. This turns the forms used in match-01 into names and places; anything it does not recognise stays as
// written. Pure: no DOM.
//
// Conventions, read from the codebooks the teams submitted:
// - Claude seats encode battery, charger and target as number + 1, 0 = none ("电池=4(编号+1)", "我认领或扛着电池 1 号").
// - Gemini seats: "集火号N" is player + 1 (0 = none); "主桩N" is a charger 0–2 (3 = automatic); "T{n}" a team 0–2
//   (3 = none); battery, charger and team numbers in the other lines count from 0.
// - GPT seats count from 0 ("全局 6 号弓手" is player 6, "认领 3 号电池" the centre battery).
// - Battery 0–2 starts in team 0–2's cart, battery 3 is the centre battery. Chargers are shown 1–3, as in the captions.
// - Grid cells outside the map (63 for "none") and (0, 0) threats are dropped.

const DIRS = ['东', '东南', '南', '西南', '西', '西北', '北', '东北'];

// ctx: { names: 12 seat names, teams: 3 team names, map: replay.map, seatMap: replay.seat_map }
export function chatContext(replay, names, teams) {
  return { names, teams, map: replay?.map ?? null, seatMap: replay?.seat_map ?? [0, 1, 2] };
}

function segDist(px, py, ax, ay, bx, by) {
  const dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
  const t = l2 ? Math.max(0, Math.min(1, ((px - ax) * dx + (py - ay) * dy) / l2)) : 0;
  return Math.hypot(px - (ax + dx * t), py - (ay + dy * t));
}

// A grid cell as a place viewers can find: a charger, the centre, a base, a team's track, else a side of the map.
export function placeName(x, y, ctx) {
  const m = ctx.map;
  if (!m) return `(${x}, ${y})`;
  const px = x + 0.5, py = y + 0.5;
  const cx = (m.center_battery?.[0] ?? m.width / 2), cy = (m.center_battery?.[1] ?? m.height / 2);
  let best = null;
  const offer = (d, limit, name) => { if (d <= limit && (!best || d / limit < best.k)) best = { k: d / limit, name }; };
  (m.chargers || []).forEach(([hx, hy], i) => offer(Math.hypot(px - hx, py - hy), 5, `${i + 1}号桩`));
  offer(Math.hypot(px - cx, py - cy), 6, '中央');
  for (let t = 0; t < 3; t++) {
    const seat = ctx.seatMap?.[t] ?? t;
    const base = m.bases?.[seat];
    if (base) offer(Math.hypot(px - base[0], py - base[1]), 6, `${ctx.teams[t]}基地`);
    const track = m.tracks?.[seat] || [];
    for (let i = 1; i < track.length; i++) offer(segDist(px, py, ...track[i - 1], ...track[i]), 2.5, `${ctx.teams[t]}车道`);
  }
  if (best) return best.name;
  const a = Math.atan2(py - cy, px - cx);            // y grows southwards on the map
  return `地图${DIRS[((Math.round(a / (Math.PI / 4)) % 8) + 8) % 8]}侧`;
}

export function readableSay(text, pid, ctx) {
  if (typeof text !== 'string' || !text) return text;
  const W = ctx.map?.width ?? 60, H = ctx.map?.height ?? 60;
  const name = (i) => (i >= 0 && i < 12 ? ctx.names[i] : `${i} 号`);
  const team = (t) => ctx.teams[t] ?? `${t} 队`;
  const battery = (b) => (b === 3 ? '中央电池' : b >= 0 && b < 3 ? `${team(b)}的电池` : `${b} 号电池`);
  const charger = (c) => `${c + 1}号桩`;
  const place = (x, y) => (x >= W || y >= H ? null : placeName(x, y, ctx));
  let s = text.trim();

  // The sender's own label in front ("Opus：", "Slot3：") — the bubble already names them.
  const own = (ctx.names[pid] || '').toLowerCase();
  s = s.replace(/^([^：:\s]{1,16})[：:]\s*/, (all, who) => (who.toLowerCase() === own || /^slot\s*\d$/i.test(who) ? '' : all));

  // Claude seats: number + 1, 0 = none.
  const plan = (b, c, t) => {
    const items = [];
    if (b > 0) items.push(`负责${battery(b - 1)}`);
    if (c > 0) items.push(`去${charger(c - 1)}`);
    if (t > 0) items.push(`打 ${name(t - 1)}`);
    return items.length ? '我' + items.join('，') + '。' : '待命。';
  };
  s = s.replace(/电池=(\d+)\(编号\+1\)\s*桩=(\d+)\(编号\+1\)\s*攻击=(\d+)\(pid\+1\)。?/, (_, b, c, t) => plan(+b, +c, +t));
  s = s.replace(/电池(\d+)\s*桩(\d+)\s*目标(\d+)（均为编号\+1，0=无）/, (_, b, c, t) => plan(+b, +c, +t));
  s = s.replace(/我认领或扛着电池 (\d+) 号/, (all, b) => (+b > 0 ? `我认领或扛着${battery(+b - 1)}` : all));
  s = s.replace(/我要去 (\d+) 号充电桩/, (all, c) => (+c > 0 ? `我要去${charger(+c - 1)}` : all));

  // GPT and Gemini seats: engine numbers from 0.
  s = s.replace(/全局\s*(\d+)\s*号弓手/g, (_, p) => ` ${name(+p)} `);
  s = s.replace(/[，,]?\s*集火号\s*(\d+)/g, (all, p) => (+p > 0 ? `${all.startsWith('，') || all.startsWith(',') ? '，' : ''}集火 ${name(+p - 1)}` : ''));
  s = s.replace(/[，,]\s*无人机模式\s*\d+/g, '');
  s = s.replace(/[，,]?\s*主桩\s*(\d)/g, (all, c) => (+c < 3 ? all.replace(/主桩\s*\d/, `主桩是${charger(+c)}`) : ''));
  s = s.replace(/[，,]\s*压制T3(?!\d)/g, '');
  s = s.replace(/\s*充电桩\s*#\s*(\d)\s*/g, (_, c) => charger(+c));
  s = s.replace(/\s*(\d)\s*号充电桩/g, (_, c) => charger(+c));
  s = s.replace(/\s*中央\s*3\s*号电池/g, '中央电池');
  s = s.replace(/\s*电池\s*#\s*(\d)/g, (_, b) => battery(+b));
  s = s.replace(/\s*(\d)\s*号电池/g, (_, b) => battery(+b));
  s = s.replace(/\s*敌队\s*(\d)\s*车/g, (_, t) => `${team(+t)}推车`);
  s = s.replace(/\s*(\d)\s*队推车/g, (_, t) => `${team(+t)}推车`);
  s = s.replace(/(?<![A-Za-z])T([0-2])(?!P?\d)/g, (_, t) => team(+t));

  // Grid cells as places.
  s = s.replace(/[；;，,]?\s*警觉格\((\d+),\s*(\d+)\)/g, (_, x, y) => { const p = place(+x, +y); return p ? `；留意${p}` : ''; });
  s = s.replace(/[，,]\s*威胁在\s*\((\d+),\s*(\d+)\)/g, (_, x, y) => {
    const p = +x || +y ? place(+x, +y) : null;
    return p ? `，威胁在${p}` : '';
  });
  s = s.replace(/位置\s*\((\d+),\s*(\d+)\)/g, (all, x, y) => { const p = place(+x, +y); return p ? `位置在${p}` : all; });
  return s.replace(/[：:]\s*[。！]?$/, '。').replace(/([！？。；，])[，,。；]+/g, '$1').replace(/\s+([，。！；）])/g, '$1').replace(/([（：])\s+/g, '$1').replace(/\s{2,}/g, ' ').trim();
}
