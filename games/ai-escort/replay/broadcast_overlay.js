// Spectator-only graphics. The words displayed as speech come from the sending seat's codebook.
import { seatNames, teamStyles } from './team_style.js';
import { chatContext, readableSay } from './chat_text.js';
let styles = teamStyles(null);
const id = name => document.getElementById(name);
const clock = seconds => [Math.floor(seconds / 60), Math.floor(seconds % 60)]
  .map(n => String(n).padStart(2, '0')).join(':');

function until(rows, tick) {
  let low = 0, high = rows.length;
  while (low < high) {
    const mid = (low + high) >>> 1;
    if (rows[mid].t <= tick) low = mid + 1;
    else high = mid;
  }
  return low;
}

export function seatLabels(seats, teamStyle = styles) {
  return seatNames(seats, teamStyle);
}

// rewrite(text, pid): how a translated line is shown (chat_text.js words it for viewers); the codebook's own
// translation stays on the row as `raw`.
export function prepareRadio(signals, rate, shots = [], labels = seatLabels(), rewrite = null) {
  const rows = (Array.isArray(signals) ? signals : []).filter(s =>
    Number.isInteger(s.t) && s.t >= 0 && Number.isInteger(s.pid) && s.pid >= 0 && s.pid < 12 &&
    Number.isInteger(s.word) && s.word >= 0 && s.word <= 0xFFFFFF).map(s =>
      Array.isArray(s.parts) && s.parts.every(p => typeof p === 'string' || (Number.isInteger(p) && p >= 0 && p < 12))
        ? {...s, text:s.parts.map(p => typeof p === 'number' ? labels[p] : p).join('')} : s
    ).map(s => rewrite && typeof s.text === 'string' && s.text ? {...s, raw: s.text, text: rewrite(s.text, s.pid)} : s
    ).sort((a, b) => a.t - b.t);
  // Give an actual message from the featured player at the decisive moment time to be read.
  const featured = new Set();
  for (const shot of shots) {
    if (shot.pid < 0) continue;
    const at = shot.at * rate, begin = until(rows, at - rate / 2 - 1);
    let best;
    for (let i = begin; i < rows.length && rows[i].t <= at + rate / 2; i++) {
      const row = rows[i];
      if (row.pid === shot.pid && row.text && (!best || Math.abs(row.t-at) < Math.abs(best.t-at))) best = row;
    }
    if (best) featured.add(best);
  }
  const cues = [], last = Array(12).fill(null), freeAt = [0, 0, 0];
  for (const row of rows) {
    if (typeof row.text !== 'string' || !row.text.trim()) continue;
    const team = Math.floor(row.pid / 4);
    if (!featured.has(row) && (row.t < freeAt[team] ||
        [...featured].some(f => Math.floor(f.pid / 4) === team && f.t >= row.t && f.t < row.t + rate * 2.8) ||
        (last[row.pid]?.text === row.text && row.t - last[row.pid].t < 6 * rate))) continue;
    cues.push(row);
    last[row.pid] = row;
    freeAt[team] = row.t + 2.8 * rate;
  }
  return { rows, cues };
}

export class CastOverlay {
  constructor() {
    this.panel = id('cast-radio');
    this.list = this.panel.querySelector('ol');
    this.tabs = Array.from(this.panel.querySelectorAll('[data-channel]'));
    this.channel = 0;
    this.scope = -1;
    this.tabs.forEach((tab, team) => tab.onclick = () => {
      if (this.scope < 0) this.selectChannel(team);
    });
    this.bubble = id('cast-bubble');
    this.cells = styles.map((style, i) => {
      const cell = document.createElement('div');
      cell.className = 'cast-team';
      cell.style.setProperty('--team', style.cast);
      cell.innerHTML = '<header><i class="cast-dot"></i><strong></strong></header><span class="pct"></span><small></small><div class="bar"><i></i></div>';
      id('cast-score').insertBefore(cell, id('cast-score').lastElementChild);
      return { cell, name: cell.querySelector('strong'), pct: cell.querySelector('.pct'),
        state: cell.querySelector('small'), bar: cell.querySelector('.bar i') };
    });
  }

  load(replay, shots) {
    this.replay = replay;
    styles = teamStyles(replay);
    this.labels = seatLabels(replay.seats, styles);
    this.tabs.forEach((tab, team) => { tab.textContent = styles[team].name; });
    const ctx = chatContext(replay, this.labels, styles.map(s => s.name));
    this.radio = prepareRadio(replay.signals, replay.tick_rate, shots, this.labels, (text, pid) => readableSay(text, pid, ctx));
    this.channels = styles.map((_, team) => this.radio.rows.filter(r => Math.floor(r.pid / 4) === team));
    this.teamCues = this.channels.map(rows => prepareRadio(rows, replay.tick_rate, [], this.labels).cues);
    this.tick = 0;
    this.selectChannel(this.scope < 0 ? 0 : this.scope);
    this.lastCaption = null;
    this.hideRadio();
    id('cast-map').textContent = replay.map.name;
    id('cast-scrub').max = replay.ticks / replay.tick_rate;
    this.cells.forEach((c, i) => {
      const name = replay.teams[i]?.name, side = styles[i].side;
      c.cell.style.setProperty('--team', styles[i].cast);
      c.name.textContent = !name || /^(starter|tier\d_|style:|round:|batch:)/i.test(name)
        ? side + '车' : (name === side + '队' ? side + '车' : side + '车 · ' + name);
      c.cell.title = side + '队' + (name ? ' · ' + name : '');
    });
  }

  hideRadio() {
    this.panel.hidden = true;
    for (const button of document.querySelectorAll('[aria-controls="cast-radio"]')) button.setAttribute('aria-expanded', 'false');
  }

  toggleRadio() {
    if (!this.panel.hidden) { this.hideRadio(); return; }
    this.panel.hidden = false;
    for (const button of document.querySelectorAll('[aria-controls="cast-radio"]')) button.setAttribute('aria-expanded', 'true');
    this.showLog(this.tick);
    this.list.scrollTop = this.list.scrollHeight;
  }

  selectChannel(team) {
    this.channel = team;
    this.lastLogCount = 0;
    this.list.replaceChildren();
    this.tabs.forEach((tab, i) => {
      tab.hidden = this.scope >= 0 && i !== this.scope;
      tab.setAttribute('aria-pressed', String(i === team));
    });
    this.panel.style.setProperty('--radio-team', styles[team].cast);
    this.showLog(this.tick || 0);
    this.list.scrollTop = this.list.scrollHeight;
  }

  setScope(team) {
    if (this.scope === team) return;
    this.scope = team;
    this.bubble.hidden = true;
    this.selectChannel(team < 0 ? this.channel : team);
  }

  speaker(pid) {
    return this.labels[pid];
  }

  showLog(tick) {
    this.tick = tick;
    if (this.panel.hidden || !this.channels) return;
    const channel = this.channels[this.channel], count = until(channel, tick);
    const empty = id('radio-empty');
    empty.hidden = count > 0;
    if (!count) empty.textContent = Array.isArray(this.replay.signals) ? '到这个时刻，本队还没有发信。' : '这份旧回放没有记录队内通信。';
    if (count === this.lastLogCount) return;
    const atBottom = this.list.scrollHeight - this.list.scrollTop - this.list.clientHeight < 5;
    for (let i = this.lastLogCount; i > count; --i) this.list.lastElementChild.remove();
    const fragment = document.createDocumentFragment();
    for (let i = this.lastLogCount; i < count; ++i) {
      const row = channel[i], li = document.createElement('li');
      const sender = document.createElement('strong'), time = document.createElement('small'), body = document.createElement('p');
      sender.textContent = this.speaker(row.pid);
      time.textContent = clock(row.t / this.replay.tick_rate);
      const word = '0x' + row.word.toString(16).padStart(6, '0').toUpperCase();
      body.textContent = row.text || ('码表未收录 · ' + word);
      li.title = (row.raw && row.raw !== row.text ? '码表原文：' + row.raw + '\n' : '') + word + ' · tick ' + row.t;
      li.append(sender, time, body);
      fragment.appendChild(li);
    }
    this.list.appendChild(fragment);
    this.lastLogCount = count;
    if (atBottom) this.list.scrollTop = this.list.scrollHeight;
  }

  updateScore(frame, seconds) {
    id('cast-clock').textContent = clock(seconds);
    this.cells.forEach((c, i) => {
      const cart = frame.c[i], pct = Math.min(100, Math.max(0, cart[2]));
      c.pct.textContent = pct.toFixed(1) + '%';
      c.state.textContent = pct >= 100 ? '冲线' : cart[4] ? '推进' : frame.t === 0 ? '就位' :
        cart[3] < 0 ? '缺电池' : '待换电';
      c.bar.style.transform = 'scaleX(' + pct / 100 + ')';
    });
  }

  render(frame, shot, seconds, isPlaying, project) {
    const duration = this.replay.ticks / this.replay.tick_rate;
    const tick = seconds * this.replay.tick_rate;
    this.updateScore(frame, seconds);
    id('cast-time').textContent = clock(seconds) + ' / ' + clock(duration);
    id('cast-scrub').value = seconds;
    id('cast-play').textContent = isPlaying ? '暂停' : seconds >= duration ? '重播' : '播放';
    const caption = shot.title + '\n' + shot.detail;
    if (this.lastCaption !== caption) {
      this.lastCaption = caption;
      id('cast-kind').textContent = (shot.team >= 0 ? styles[shot.team].name : '全场')
        + '  /  ' + clock(seconds < shot.at ? shot.start : shot.at);
      id('cast-caption').style.setProperty('--accent', styles[shot.team]?.cast || '#ffd05c');
      id('cast-title').textContent = shot.title;
      id('cast-detail').textContent = shot.detail || '';
    }
    this.showLog(tick);
    this.showBubble(frame, shot, tick, project);
  }

  showBubble(frame, shot, tick, project) {
    const cues = this.scope < 0 ? this.radio.cues : this.teamCues[this.scope], rate = this.replay.tick_rate;
    const stage = id('stage-wrap'), w = stage.clientWidth, h = stage.clientHeight;
    let best = null, anchor, bestScore = -1;
    for (let i = until(cues, tick) - 1; i >= 0 && tick - cues[i].t < rate * 2.8; --i) {
      const cue = cues[i], player = frame.p[cue.pid];
      if (this.scope >= 0 && Math.floor(cue.pid / 4) !== this.scope) continue;
      if (!player?.[5]) continue;
      const pos = project(player[0], 2.3, player[1]);
      if (!pos.visible || pos.x < 22 || pos.x > w - 22 || pos.y < 115 || pos.y > h - 44) continue;
      const score = cue.pid === shot.pid ? 2 : Math.floor(cue.pid / 4) === shot.team ? 1 : 0;
      // Hold the first message of the same priority long enough to read it.
      if (score >= bestScore) { bestScore = score; best = cue; anchor = pos; }
    }
    this.bubble.hidden = !best;
    this.bubble.classList.toggle('team-bubble', this.scope >= 0 && !!best);
    this.speakingPid = best?.pid ?? -1;
    if (!best) return;
    this.bubble.querySelector('small').textContent = this.speaker(best.pid) + ' · 队内';
    this.bubble.querySelector('b').textContent = best.text;
    const bw = this.bubble.offsetWidth, bh = this.bubble.offsetHeight;
    const left = Math.max(8, Math.min(w - bw - 8, anchor.x - bw / 2));
    this.bubble.classList.add('pointed');
    this.bubble.style.left = left + 'px';
    this.bubble.style.top = (anchor.y - bh - 13) + 'px';
    this.bubble.style.setProperty('--tail', Math.max(9, Math.min(bw - 20, anchor.x - left - 6)) + 'px');
  }
}
