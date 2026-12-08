// Procedural 3D character rigs for AI Escort (built purely from Three.js primitives, zero external 3D models).
// Contestants and viewer programs render as sleek hooded/armored archers with team trim, bow, cape/pauldron accents,
// and a golden crown for Slot 0 (Captain); official sparring bots render as neutral training robots so both read
// apart at a glance. Every character displays its name on the overlay nameplate and a crisp SVG monogram badge.
import * as THREE from 'three';

export const BOT_CLIPS = {
  idle: 2.4, run: 0.62, carry: 0.84, bow_draw: 3.5, stab: 0.9, stun: 1.2, spent: 2.2,
  steal: 1.6, dragon: 2.0, hit: 0.7, respawn: 1.4, throw: 1.0, charge_slide: 1.2,
};
export const BOT_RELEASE = 2.6;

const SHELL_PLAYER = '#f8fafc';
const SHELL_SPARRING = '#cbd5e1';
const DARK = '#1e293b';
const JOINT = '#64748b';
const SEAT_ACCENTS = ['#facc15', '#38bdf8', '#f472b6', '#34d399'];

function lambert(color, emissive = 0.16) {
  const c = new THREE.Color(color);
  return new THREE.MeshLambertMaterial({ color: c, emissive: c.clone().multiplyScalar(emissive) });
}

export function makeBlobMesh() {
  const c = document.createElement('canvas');
  c.width = c.height = 64;
  const g = c.getContext('2d');
  const grd = g.createRadialGradient(32, 32, 4, 32, 32, 32);
  grd.addColorStop(0, 'rgba(255,255,255,0.52)');
  grd.addColorStop(1, 'rgba(255,255,255,0)');
  g.fillStyle = grd;
  g.fillRect(0, 0, 64, 64);
  const m = new THREE.Mesh(
    new THREE.PlaneGeometry(1.15, 1.15),
    new THREE.MeshBasicMaterial({ color: '#1e293b', alphaMap: new THREE.CanvasTexture(c), transparent: true, depthWrite: false }),
  );
  m.rotation.x = -Math.PI / 2;
  m.position.y = 0.02;
  return m;
}

export function makeTeamRing(teamHex) {
  const grp = new THREE.Group();
  const ring = new THREE.Mesh(
    new THREE.RingGeometry(0.46, 0.62, 36),
    new THREE.MeshBasicMaterial({ color: teamHex, transparent: true, opacity: 0.92, side: THREE.DoubleSide, depthWrite: false }),
  );
  ring.rotation.x = -Math.PI / 2;
  ring.position.y = 0.03;
  const light = new THREE.Color(teamHex).getHSL({}).l > 0.8;
  const outer = new THREE.Mesh(
    new THREE.RingGeometry(0.62, 0.67, 36),
    new THREE.MeshBasicMaterial({ color: light ? '#334155' : '#ffffff', transparent: true, opacity: 0.9, side: THREE.DoubleSide, depthWrite: false }),
  );
  outer.rotation.x = -Math.PI / 2;
  outer.position.y = 0.028;
  const tri = new THREE.BufferGeometry();
  tri.setAttribute('position', new THREE.Float32BufferAttribute([-0.14, 0.032, 0.60, 0.14, 0.032, 0.60, 0, 0.032, 0.82], 3));
  grp.add(ring, outer, new THREE.Mesh(tri, new THREE.MeshBasicMaterial({ color: teamHex, side: THREE.DoubleSide, depthWrite: false })));
  return grp;
}

let crownGeo = null;
export function makeCrown(teamHex, width) {
  if (!crownGeo) {
    const band = new THREE.CylinderGeometry(0.5, 0.46, 0.32, 10, 1, true);
    band.translate(0, 0.16, 0);
    crownGeo = { band, spike: new THREE.ConeGeometry(0.12, 0.3, 4), gem: new THREE.OctahedronGeometry(0.13) };
  }
  const gold = new THREE.MeshLambertMaterial({ color: '#ffc93a', emissive: '#7a5200', side: THREE.DoubleSide });
  const g = new THREE.Group();
  g.add(new THREE.Mesh(crownGeo.band, gold));
  for (let i = 0; i < 5; i++) {
    const a = (i / 5) * Math.PI * 2;
    const s = new THREE.Mesh(crownGeo.spike, gold);
    s.position.set(Math.sin(a) * 0.46, 0.44, Math.cos(a) * 0.46);
    g.add(s);
  }
  const gem = new THREE.Mesh(crownGeo.gem, new THREE.MeshLambertMaterial({ color: teamHex, emissive: teamHex, emissiveIntensity: 0.35 }));
  gem.position.set(0, 0.17, 0.5);
  g.add(gem);
  g.scale.setScalar(width * 0.3);
  return g;
}

export function shortTag(label) {
  const clean = String(label || '?').replace(/（.*?）|\(.*?\)/g, '').trim();
  if (!clean) return '?';
  if (/[\u4e00-\u9fff]/.test(clean[0])) return clean.slice(0, 1);
  if (/^tier(\d)/i.test(clean)) return 'T' + RegExp.$1;
  if (/^starter/i.test(clean)) return 'ST';
  return clean.slice(0, 2).toUpperCase();
}

const badgeCache = new Map();
export function makeBadgeSvgDataUrl(label, ringHex, isSparring = false) {
  const tag = shortTag(label);
  const key = `${tag}|${ringHex}|${isSparring ? 1 : 0}`;
  if (badgeCache.has(key)) return badgeCache.get(key);
  const bg = isSparring ? '#475569' : '#0f172a';
  const fg = '#ffffff';
  const safe = tag.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  const fs = safe.length === 1 ? 26 : 21;
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64">`
    + `<circle cx="32" cy="32" r="30" fill="${bg}" stroke="${ringHex}" stroke-width="5"/>`
    + `<text x="32" y="34" text-anchor="middle" dominant-baseline="central" fill="${fg}" `
    + `font-family="Segoe UI,PingFang SC,Microsoft YaHei,sans-serif" font-weight="800" font-size="${fs}">${safe}</text>`
    + `</svg>`;
  const url = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(svg);
  badgeCache.set(key, url);
  return url;
}

let geo = null;
function geometries() {
  if (geo) return geo;
  geo = {
    torso: new THREE.CapsuleGeometry(0.3, 0.26, 6, 16),
    plate: new THREE.BoxGeometry(0.36, 0.22, 0.07),
    cape: new THREE.BoxGeometry(0.42, 0.56, 0.05),
    pauldron: new THREE.SphereGeometry(0.145, 12, 10),
    head: new THREE.SphereGeometry(0.31, 20, 14),
    helmBand: new THREE.TorusGeometry(0.29, 0.045, 8, 22),
    visor: new THREE.CylinderGeometry(0.318, 0.318, 0.15, 20, 1, true, -1.05, 2.1),
    eye: new THREE.BoxGeometry(0.095, 0.052, 0.03),
    stalk: new THREE.CylinderGeometry(0.018, 0.018, 0.22, 6),
    bulb: new THREE.SphereGeometry(0.06, 10, 8),
    crest: new THREE.ConeGeometry(0.09, 0.22, 5),
    limb: new THREE.CapsuleGeometry(0.075, 0.26, 4, 10),
    leg: new THREE.CapsuleGeometry(0.095, 0.2, 4, 10),
    hand: new THREE.SphereGeometry(0.085, 10, 8),
    bow: new THREE.TorusGeometry(0.35, 0.024, 6, 18, Math.PI),
    string: new THREE.CylinderGeometry(0.007, 0.007, 0.70, 4),
    quiver: new THREE.CylinderGeometry(0.07, 0.055, 0.44, 8),
  };
  return geo;
}

function limb(g, mat, length = 0.26) {
  const pivot = new THREE.Group();
  const m = new THREE.Mesh(g.limb, mat);
  m.position.y = -(length / 2 + 0.075);
  const hand = new THREE.Mesh(g.hand, lambert(JOINT));
  hand.position.y = -(length + 0.15);
  pivot.add(m, hand);
  pivot.userData.hand = hand;
  return pivot;
}

export class BotRig {
  constructor(parent, teamHex, isCaptain = false, opts = {}) {
    const isSparring = !!opts.isSparring;
    const slot = opts.slot ?? 0;
    const g = geometries();
    this.holder = new THREE.Group();
    parent.add(this.holder);
    this.holder.add(makeBlobMesh(), this.ring = makeTeamRing(teamHex));

    const shell = lambert(isSparring ? SHELL_SPARRING : SHELL_PLAYER, isSparring ? 0.12 : 0.22);
    const dark = lambert(DARK, 0.05);
    const joint = lambert(JOINT);
    const team = new THREE.MeshLambertMaterial({ color: teamHex, emissive: new THREE.Color(teamHex).multiplyScalar(0.42) });
    const accentHex = isSparring ? teamHex : SEAT_ACCENTS[slot % SEAT_ACCENTS.length];
    const accent = new THREE.MeshLambertMaterial({ color: accentHex, emissive: new THREE.Color(accentHex).multiplyScalar(0.32) });
    const glow = new THREE.MeshBasicMaterial({ color: new THREE.Color(teamHex).lerp(new THREE.Color('#ffffff'), 0.4) });
    this.glow = glow;

    this.model = new THREE.Group();
    this.holder.add(this.model);
    this.body = new THREE.Group();
    this.model.add(this.body);

    this.legL = new THREE.Group();
    this.legR = new THREE.Group();
    for (const [leg, x] of [[this.legL, -0.14], [this.legR, 0.14]]) {
      const m = new THREE.Mesh(g.leg, isSparring ? joint : dark);
      m.position.y = -0.2;
      leg.add(m);
      leg.position.set(x, 0.48, 0);
      this.body.add(leg);
    }

    const torso = new THREE.Mesh(g.torso, shell);
    torso.scale.set(1, 1, 0.84);
    torso.position.y = 0.86;
    const plate = new THREE.Mesh(g.plate, team);
    plate.position.set(0, 0.92, 0.24);
    this.body.add(torso, plate);

    if (!isSparring) {
      // Stylized archer mantle, shoulder pauldrons, and back quiver to distinguish players from sparring bots.
      const cape = new THREE.Mesh(g.cape, team);
      cape.position.set(0, 0.82, -0.28);
      cape.rotation.x = 0.18;
      this.cape = cape;
      const pL = new THREE.Mesh(g.pauldron, team);
      pL.position.set(-0.37, 1.09, 0);
      const pR = new THREE.Mesh(g.pauldron, team);
      pR.position.set(0.37, 1.09, 0);
      const quiver = new THREE.Mesh(g.quiver, lambert('#78350f', 0.15));
      quiver.position.set(0.18, 0.95, -0.26);
      quiver.rotation.z = -0.32;
      this.body.add(cape, pL, pR, quiver);
    }

    this.head = new THREE.Group();
    this.head.position.y = 1.38;
    const skull = new THREE.Mesh(g.head, shell);
    skull.scale.set(1, 0.9, 1);
    const visor = new THREE.Mesh(g.visor, dark);
    visor.position.y = 0.01;
    const eyeL = new THREE.Mesh(g.eye, glow);
    eyeL.position.set(-0.095, 0.02, 0.308);
    const eyeR = new THREE.Mesh(g.eye, glow);
    eyeR.position.set(0.095, 0.02, 0.308);
    this.head.add(skull, visor, eyeL, eyeR);

    if (isSparring) {
      const stalk = new THREE.Mesh(g.stalk, joint);
      stalk.position.y = 0.36;
      const bulb = new THREE.Mesh(g.bulb, glow);
      bulb.position.y = 0.49;
      this.head.add(stalk, bulb);
      if (isCaptain) {
        const crown = makeCrown(teamHex, 2.0);
        crown.position.y = 0.18;
        this.head.add(crown);
        bulb.visible = stalk.visible = false;
      }
    } else {
      const band = new THREE.Mesh(g.helmBand, team);
      band.rotation.x = Math.PI / 2;
      band.position.y = 0.11;
      this.head.add(band);
      if (isCaptain) {
        const crown = makeCrown(teamHex, 2.05);
        crown.position.y = 0.2;
        this.head.add(crown);
      } else {
        const crest = new THREE.Mesh(g.crest, accent);
        crest.position.set(0, 0.34, -0.02);
        crest.rotation.x = -0.28;
        this.head.add(crest);
      }
    }
    this.body.add(this.head);

    this.armL = limb(g, shell);
    this.armL.position.set(-0.4, 1.06, 0);
    this.armR = limb(g, shell);
    this.armR.position.set(0.4, 1.06, 0);

    const bow = new THREE.Group();
    const arc = new THREE.Mesh(g.bow, lambert(isSparring ? '#a16207' : '#d97706', 0.24));
    arc.rotation.z = Math.PI / 2;
    const string = new THREE.Mesh(g.string, lambert('#f8fafc', 0.45));
    bow.add(arc, string);
    bow.rotation.y = Math.PI / 2;
    bow.position.y = this.armL.userData.hand.position.y;
    this.armL.add(bow);
    this.body.add(this.armL, this.armR);

    this.cell = new THREE.Object3D();
    this.cell.position.set(0, 0.95, 0.46);
    this.body.add(this.cell);

    this.model.traverse((o) => { if (o.isMesh) o.castShadow = true; });
    this.top = 2.0;
  }

  update(x, z, aimX, aimZ, speedNorm, timeSec, opts = {}) {
    this.holder.visible = !!opts.visible;
    if (!opts.visible) return;
    this.holder.position.set(x, 0, z);
    if (Math.hypot(aimX, aimZ) > 1e-6) {
      const yaw = Math.atan2(aimX, aimZ);
      this.model.rotation.y = yaw;
      this.ring.rotation.y = yaw;
    }
    const pose = opts.pose || { clip: opts.carrying ? 'carry' : (speedNorm > 0.2 ? 'run' : 'idle'), time: timeSec };
    const t = pose.time;
    const len = BOT_CLIPS[pose.clip] ?? 1;
    const k = Math.max(0, Math.min(1, t / len));
    const cyc = (t / len) * Math.PI * 2;

    const b = this.body, h = this.head, aL = this.armL, aR = this.armR;
    b.position.set(0, 0, 0); b.rotation.set(0, 0, 0); b.scale.setScalar(1);
    h.rotation.set(0, 0, 0);
    aL.rotation.set(0, 0, 0.12); aR.rotation.set(0, 0, -0.12);
    this.legL.rotation.set(0, 0, 0); this.legR.rotation.set(0, 0, 0);
    if (this.cape) this.cape.rotation.x = 0.18;

    switch (pose.clip) {
      case 'run': {
        const s = Math.sin(cyc);
        this.legL.rotation.x = s * 0.7; this.legR.rotation.x = -s * 0.7;
        aL.rotation.x = -s * 0.6; aR.rotation.x = s * 0.6;
        b.position.y = Math.abs(Math.cos(cyc)) * 0.07;
        b.rotation.x = 0.12;
        if (this.cape) this.cape.rotation.x = 0.42 + Math.abs(s) * 0.18;
        break;
      }
      case 'carry': {
        const s = Math.sin(cyc);
        this.legL.rotation.x = s * 0.55; this.legR.rotation.x = -s * 0.55;
        aL.rotation.set(-1.25, 0, -0.25); aR.rotation.set(-1.25, 0, 0.25);
        b.position.y = Math.abs(Math.cos(cyc)) * 0.05;
        b.rotation.x = 0.05;
        break;
      }
      case 'bow_draw':
      case 'dragon': {
        const draw = Math.min(1, t / Math.min(BOT_RELEASE, len));
        aL.rotation.set(-1.5, 0, 0);
        aR.rotation.set(-1.5 + draw * 0.25, 0, 0.35 + draw * 0.55);
        b.rotation.y = -0.25 * draw;
        h.rotation.y = 0.25 * draw;
        break;
      }
      case 'throw': {
        const sw = Math.sin(k * Math.PI);
        aR.rotation.set(-2.6 * sw, 0, -0.2);
        b.rotation.x = 0.18 * sw;
        break;
      }
      case 'stab': {
        const sw = Math.sin(k * Math.PI);
        aR.rotation.set(-1.5 * sw, 0, 0);
        b.position.z = 0.12 * sw;
        break;
      }
      case 'steal': {
        const pulse = Math.sin(cyc * 2) * 0.12;
        aL.rotation.set(-1.35 + pulse, 0, -0.2); aR.rotation.set(-1.35 - pulse, 0, 0.2);
        b.rotation.x = 0.28; b.position.y = -0.06;
        break;
      }
      case 'stun': {
        b.rotation.z = Math.sin(cyc * 2) * 0.22;
        h.rotation.y = Math.sin(cyc * 3) * 0.5;
        aL.rotation.z = 0.6; aR.rotation.z = -0.6;
        break;
      }
      case 'hit': {
        b.rotation.x = -0.35 * Math.sin(k * Math.PI);
        break;
      }
      case 'spent': {
        b.rotation.x = 0.35; h.rotation.x = 0.35;
        aL.rotation.z = 0.05; aR.rotation.z = -0.05;
        b.position.y = -0.05 + Math.sin(cyc) * 0.015;
        break;
      }
      case 'charge_slide': {
        b.rotation.x = 0.45; aL.rotation.x = 0.9; aR.rotation.x = 0.9;
        this.legL.rotation.x = -0.6; this.legR.rotation.x = 0.5;
        if (this.cape) this.cape.rotation.x = 0.72;
        break;
      }
      case 'respawn': {
        b.scale.setScalar(0.2 + 0.8 * k);
        b.position.y = (1 - k) * 0.6;
        break;
      }
      default: {
        b.position.y = Math.sin(cyc) * 0.015;
        h.rotation.y = Math.sin(cyc * 0.5) * 0.18;
      }
    }
  }

  cellWorld(out) {
    this.cell.updateWorldMatrix(true, false);
    return out.setFromMatrixPosition(this.cell.matrixWorld);
  }
}
