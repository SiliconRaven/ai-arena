// Minimap: the arena seen from straight above (north up), each player drawn as a clean monogram token
// in a ring of their team colour, plus carts, loose batteries and the camera frustum footprint.
import { shortTag } from './bot_rig.js';

function headSprite(label, ring, px, isSparring) {
  const c = document.createElement('canvas');
  c.width = c.height = px;
  const g = c.getContext('2d');
  const r = px / 2, w = Math.max(2, px * 0.14);
  g.fillStyle = ring;
  g.beginPath(); g.arc(r, r, r, 0, Math.PI * 2); g.fill();
  g.fillStyle = isSparring ? '#475569' : '#0f172a';
  g.beginPath(); g.arc(r, r, r - w, 0, Math.PI * 2); g.fill();
  g.strokeStyle = 'rgba(15,23,42,0.75)';
  g.lineWidth = Math.max(1, px * 0.04);
  g.beginPath(); g.arc(r, r, r - g.lineWidth / 2, 0, Math.PI * 2); g.stroke();
  const tag = shortTag(label);
  g.fillStyle = '#ffffff';
  g.font = `800 ${Math.round(px * (tag.length === 1 ? 0.44 : 0.35))}px "Segoe UI","PingFang SC","Microsoft YaHei",sans-serif`;
  g.textAlign = 'center';
  g.textBaseline = 'middle';
  g.fillText(tag, r, r + 0.5);
  return c;
}

export class Minimap {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d');
    this.ground = null;
    this.heads = [];
    this.labels = [];
    this.sparring = [];
  }

  _size() {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const css = this.canvas.clientWidth || 200;
    const px = Math.round(css * dpr);
    if (this.canvas.width !== px) { this.canvas.width = this.canvas.height = px; this.ground = null; }
    return { px, dpr };
  }

  async load(replay, hex, labels, sparringFlags = []) {
    this.replay = replay;
    this.hex = hex;
    this.labels = labels || [];
    this.sparring = sparringFlags;
    this.ground = null;
    this.heads = [];
  }

  _paintGround(px) {
    const m = this.replay.map, W = m.width, H = m.height;
    const c = document.createElement('canvas');
    c.width = c.height = px;
    const g = c.getContext('2d');
    const s = px / Math.max(W, H), ox = (px - W * s) / 2, oy = (px - H * s) / 2;
    this.scale = s; this.ox = ox; this.oy = oy;
    const outside = this.replay.outside;
    for (let y = 0; y < H; y++) {
      const row = m.rows[y];
      for (let x = 0; x < W; x++) {
        if (outside?.[y * W + x]) continue;
        const ch = row[x];
        g.fillStyle = ch === '#' ? '#3b4656' : ch === 'G' ? '#7dd3fc' : '#d3dce5';
        g.fillRect(ox + x * s, oy + y * s, s + 0.6, s + 0.6);
      }
    }
    g.lineCap = 'round'; g.lineJoin = 'round';
    for (let t = 0; t < 3; t++) {
      const seatIdx = this.replay.seat_map?.[t] ?? t;
      const track = m.tracks?.[seatIdx];
      if (track?.length) {
        g.strokeStyle = 'rgba(15,23,42,0.55)'; g.lineWidth = s * 1.3;
        g.beginPath(); track.forEach(([x, y], i) => (i ? g.lineTo : g.moveTo).call(g, ox + x * s, oy + y * s)); g.stroke();
        g.strokeStyle = this.hex[t]; g.lineWidth = s * 0.8;
        g.beginPath(); track.forEach(([x, y], i) => (i ? g.lineTo : g.moveTo).call(g, ox + x * s, oy + y * s)); g.stroke();
      }
      const base = m.bases?.[seatIdx];
      if (base) {
        g.fillStyle = this.hex[t]; g.globalAlpha = 0.45;
        g.beginPath(); g.arc(ox + base[0] * s, oy + base[1] * s, 2.5 * s, 0, Math.PI * 2); g.fill();
        g.globalAlpha = 1;
      }
    }
    for (const [x, y] of m.chargers || []) {
      g.strokeStyle = '#0ea5e9'; g.lineWidth = Math.max(1.5, s * 0.5);
      g.beginPath(); g.arc(ox + x * s, oy + y * s, 1.5 * s, 0, Math.PI * 2); g.stroke();
    }
    this.ground = c;
  }

  draw(players, carts, batteries, view) {
    if (!this.replay || this.canvas.offsetParent === null) return;
    const { px, dpr } = this._size();
    if (!this.ground) this._paintGround(px);
    const g = this.ctx, s = this.scale, ox = this.ox, oy = this.oy;
    const at = (x, y) => [ox + x * s, oy + y * s];
    g.clearRect(0, 0, px, px);
    g.drawImage(this.ground, 0, 0);
    if (view) {
      g.strokeStyle = 'rgba(255,255,255,0.9)'; g.lineWidth = 1.5 * dpr;
      g.fillStyle = 'rgba(255,255,255,0.12)';
      g.beginPath(); view.forEach(([x, y], i) => (i ? g.lineTo : g.moveTo).call(g, ...at(x, y))); g.closePath();
      g.fill(); g.stroke();
    }
    for (const b of batteries) {
      const [x, y] = at(b.x, b.y);
      g.fillStyle = '#facc15'; g.strokeStyle = '#713f12'; g.lineWidth = dpr;
      g.beginPath(); g.arc(x, y, 3 * dpr, 0, Math.PI * 2); g.fill(); g.stroke();
    }
    for (const c of carts) {
      const [x, y] = at(c.x, c.y), r = 4.5 * dpr;
      g.fillStyle = this.hex[c.team]; g.strokeStyle = '#0f172a'; g.lineWidth = 1.5 * dpr;
      g.beginPath(); g.roundRect(x - r, y - r, 2 * r, 2 * r, 2 * dpr); g.fill(); g.stroke();
    }
    const headPx = Math.round(Math.max(18, px * 0.115));
    if (this.heads.length !== 12 || this.heads[0]?.width !== headPx) {
      this.heads = Array.from({ length: 12 }, (_, i) =>
        headSprite(this.labels[i] || `P${i}`, this.hex[Math.floor(i / 4)], headPx, !!this.sparring[i]));
    }
    for (const p of players) {
      if (!p.show) continue;
      const [x, y] = at(p.x, p.y);
      g.globalAlpha = p.dim ? 0.45 : 1;
      if (p.carrying) {
        g.fillStyle = 'rgba(250,204,21,0.85)';
        g.beginPath(); g.arc(x, y, headPx * 0.68, 0, Math.PI * 2); g.fill();
      }
      g.drawImage(this.heads[p.seat], x - headPx / 2, y - headPx / 2);
      g.globalAlpha = 1;
    }
  }
}
