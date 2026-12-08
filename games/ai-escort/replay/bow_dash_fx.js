// High-visibility bow charge, arrow flight, shot tracer, and MH slide-step effects for 45-deg bright arenas.
// Pure with respect to replay frames and curTime: scrubbing or deterministic capture always produces the same frame.
import * as THREE from 'three';

const CHARGE_CORE = ['', '#ffffff', '#facc15', '#ff2d20'];

function makeStreakTexture() {
  const c = document.createElement('canvas');
  c.width = 128;
  c.height = 32;
  const g = c.getContext('2d');
  // x=0 tail (transparent) -> x=1 head (solid opaque)
  const h = g.createLinearGradient(0, 0, 128, 0);
  h.addColorStop(0.0, 'rgba(255,255,255,0)');
  h.addColorStop(0.25, 'rgba(255,255,255,0.45)');
  h.addColorStop(0.75, 'rgba(255,255,255,0.96)');
  h.addColorStop(1.0, 'rgba(255,255,255,1)');
  g.fillStyle = h;
  g.fillRect(0, 0, 128, 32);
  g.globalCompositeOperation = 'destination-in';
  const v = g.createLinearGradient(0, 0, 0, 32);
  v.addColorStop(0.0, 'rgba(255,255,255,0)');
  v.addColorStop(0.22, 'rgba(255,255,255,1)');
  v.addColorStop(0.78, 'rgba(255,255,255,1)');
  v.addColorStop(1.0, 'rgba(255,255,255,0)');
  g.fillStyle = v;
  g.fillRect(0, 0, 128, 32);
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

function makeStarTexture() {
  const c = document.createElement('canvas');
  c.width = 64;
  c.height = 64;
  const g = c.getContext('2d');
  const r = g.createRadialGradient(32, 32, 1, 32, 32, 30);
  r.addColorStop(0.0, 'rgba(255,255,255,1)');
  r.addColorStop(0.35, 'rgba(255,248,196,0.95)');
  r.addColorStop(0.72, 'rgba(255,180,40,0.42)');
  r.addColorStop(1.0, 'rgba(255,120,0,0)');
  g.fillStyle = r;
  g.fillRect(0, 0, 64, 64);
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

// Raycast against solid '#' and glass 'G' walls (arrows and aim lines stop at both).
function rayDist(map, ox, oz, dx, dz, maxDist) {
  const len = Math.hypot(dx, dz);
  if (!map || !map.grid || len < 1e-6) return maxDist;
  const ux = dx / len, uz = dz / len;
  const step = 0.28;
  const W = map.width, H = map.height, grid = map.grid;
  for (let d = 0.35; d < maxDist; d += step) {
    const gx = Math.floor(ox + ux * d);
    const gz = Math.floor(oz + uz * d);
    if (gx < 0 || gx >= W || gz < 0 || gz >= H) return d;
    const ch = grid[gz][gx];
    if (ch === '#' || ch === 'G') return d;
  }
  return maxDist;
}

// Double-crossed horizontal+vertical streak plane along +Z from z=-1 (tail, u=0) to z=0 (head, u=1).
function makeCrossStreakGeo() {
  const positions = new Float32Array([
    -0.5, 0, -1,   0.5, 0, -1,   0.5, 0, 0,
    -0.5, 0, -1,   0.5, 0,  0,  -0.5, 0, 0,
    0, -0.5, -1,   0, 0.5, -1,   0, 0.5, 0,
    0, -0.5, -1,   0, 0.5,  0,   0, -0.5, 0,
  ]);
  const uvs = new Float32Array([
    0, 0,  0, 1,  1, 1,
    0, 0,  1, 1,  1, 0,
    0, 0,  0, 1,  1, 1,
    0, 0,  1, 1,  1, 0,
  ]);
  const geo = new THREE.BufferGeometry();
  geo.setAttribute('position', new THREE.BufferAttribute(positions, 3));
  geo.setAttribute('uv', new THREE.BufferAttribute(uvs, 2));
  return geo;
}

function makeFlatRibbonGeo() {
  const fpos = new Float32Array([
    -0.5, 0, -1,   0.5, 0, -1,   0.5, 0, 0,
    -0.5, 0, -1,   0.5, 0,  0,  -0.5, 0, 0,
  ]);
  const fuv = new Float32Array([
    0, 0,  0, 1,  1, 1,
    0, 0,  1, 1,  1, 0,
  ]);
  const geo = new THREE.BufferGeometry();
  geo.setAttribute('position', new THREE.BufferAttribute(fpos, 3));
  geo.setAttribute('uv', new THREE.BufferAttribute(fuv, 2));
  return geo;
}

export class BowDashFx {
  constructor() {
    this.streakTex = makeStreakTexture();
    this.starTex = makeStarTexture();
    this.streakGeo = makeCrossStreakGeo();
    this.flatRibbonGeo = makeFlatRibbonGeo();
    // Sleek glowing arrow shaft + sharp triangular tip + fletching fins along +Z
    this.shaftGeo = new THREE.CylinderGeometry(0.06, 0.08, 1.35, 6);
    this.shaftGeo.rotateX(Math.PI / 2);
    this.tipGeo = new THREE.ConeGeometry(0.22, 0.56, 6);
    this.tipGeo.rotateX(Math.PI / 2);
    this.tipGeo.translate(0, 0, 0.82);
    this.ringDarkGeo = new THREE.RingGeometry(0.66, 1.02, 32);
    this.ringDarkGeo.rotateX(-Math.PI / 2);
    this.ringInnerGeo = new THREE.RingGeometry(0.72, 0.96, 32);
    this.ringInnerGeo.rotateX(-Math.PI / 2);
    this.burstRingGeo = new THREE.RingGeometry(0.74, 1.04, 28);
    this.burstRingGeo.rotateX(-Math.PI / 2);
    this.ghostBodyGeo = new THREE.CylinderGeometry(0.26, 0.36, 1.05, 10);
    this.ghostHeadGeo = new THREE.SphereGeometry(0.32, 10, 8);
    this.ghostHeadGeo.translate(0, 0.68, 0);
    this.starGeo = new THREE.PlaneGeometry(1, 1);
  }

  addChargeVisual(fxGroup, { px, pz, ax, az, lv, teamHex, map, curTime, inVision, camera }) {
    if (lv <= 0) return;
    const visMul = inVision ? 1.0 : 0.35;
    const pulse = lv === 3 ? (0.8 + 0.2 * Math.sin(curTime * 22)) : (0.86 + 0.14 * Math.sin(curTime * 12));
    const ringScale = 0.92 + lv * 0.15;

    // 1. High-contrast double charge ring underfoot
    const darkRing = new THREE.Mesh(this.ringDarkGeo, new THREE.MeshBasicMaterial({
      color: '#0f172a', transparent: true, opacity: 0.65 * visMul, side: THREE.DoubleSide, depthWrite: false,
    }));
    darkRing.scale.setScalar(ringScale);
    darkRing.position.set(px, 0.055, pz);
    fxGroup.add(darkRing);

    const innerRing = new THREE.Mesh(this.ringInnerGeo, new THREE.MeshBasicMaterial({
      color: CHARGE_CORE[lv] || '#ffffff', transparent: true, opacity: 0.96 * pulse * visMul,
      side: THREE.DoubleSide, depthWrite: false,
    }));
    innerRing.scale.setScalar(ringScale);
    innerRing.position.set(px, 0.072, pz);
    fxGroup.add(innerRing);

    // 2. Forward aim telegraph beam stopped cleanly at walls
    const aimLen = Math.hypot(ax, az);
    if (aimLen < 1e-5) return;
    const ux = ax / aimLen, uz = az / aimLen;
    const maxLen = lv === 3 ? 11.5 : (lv === 2 ? 7.5 : 4.2);
    const dist = rayDist(map, px, pz, ux, uz, maxLen);
    const yaw = Math.atan2(ux, uz);
    const lineStart = 0.55;
    const lineLen = Math.max(0.5, dist - lineStart);
    const endX = px + ux * (lineStart + lineLen);
    const endZ = pz + uz * (lineStart + lineLen);

    const beamCol = lv === 3 ? '#ff2d20' : (lv === 2 ? '#f59e0b' : teamHex);
    const beamW = lv === 3 ? 0.28 : (lv === 2 ? 0.20 : 0.13);

    // Subtle dark backing under Lv2/Lv3 aim line so bright grass never washes it out
    if (lv >= 2) {
      const back = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
        color: '#0f172a', map: this.streakTex, transparent: true,
        opacity: (lv === 3 ? 0.45 : 0.3) * visMul, side: THREE.DoubleSide, depthWrite: false,
      }));
      back.position.set(px + ux * lineStart, 0.80, pz + uz * lineStart);
      back.rotation.y = yaw + Math.PI;
      back.scale.set(beamW * 1.45, 1, lineLen);
      fxGroup.add(back);
    }

    const beam = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
      color: beamCol, map: this.streakTex, transparent: true,
      opacity: (lv === 3 ? 0.92 * pulse : (lv === 2 ? 0.78 : 0.52)) * visMul,
      side: THREE.DoubleSide, depthWrite: false,
    }));
    beam.position.set(px + ux * lineStart, 0.86, pz + uz * lineStart);
    beam.rotation.y = yaw + Math.PI;
    beam.scale.set(beamW, 1, lineLen);
    beam.renderOrder = 4;
    fxGroup.add(beam);

    // Bright white center laser core for Lv3 kill-shot warning
    if (lv === 3) {
      const core = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
        color: '#ffffff', map: this.streakTex, transparent: true,
        opacity: 0.92 * pulse * visMul, side: THREE.DoubleSide, depthWrite: false,
      }));
      core.position.set(px + ux * lineStart, 0.89, pz + uz * lineStart);
      core.rotation.y = yaw + Math.PI;
      core.scale.set(0.09, 1, lineLen * 0.88);
      core.renderOrder = 5;
      fxGroup.add(core);
    }

    // 3. Glowing bow-tip charge star (Lv2/Lv3)
    if (lv >= 2) {
      const star = new THREE.Mesh(this.starGeo, new THREE.MeshBasicMaterial({
        color: CHARGE_CORE[lv], map: this.starTex, transparent: true,
        opacity: (lv === 3 ? 1.0 : 0.85) * pulse * visMul,
        depthWrite: false,
      }));
      const tipDist = 0.72;
      star.position.set(px + ux * tipDist, 1.02, pz + uz * tipDist);
      const sz = lv === 3 ? (1.1 + 0.25 * Math.sin(curTime * 24)) : 0.72;
      star.scale.setScalar(sz);
      if (camera) star.quaternion.copy(camera.quaternion);
      star.renderOrder = 6;
      fxGroup.add(star);
    }
  }

  addArrows(fxGroup, { f0, f1, fPrev, alpha, map, teamHexList, coatColors, camera }) {
    const dtTicks = Math.max(0, (f1.t - f0.t) * alpha);
    const activeArrows = f0.ar || [];

    for (const ar of activeArrows) {
      // ar: [team, coat, lv, x, y, vx_per_tick, vy_per_tick]
      const team = ar[0], coat = ar[1], lv = Math.max(1, ar[2] || 1);
      const isDragon = coat === 9;
      const vx = ar[5] || 0, vy = ar[6] || 0;
      const vmag = Math.hypot(vx, vy);
      const ux = vmag > 1e-6 ? vx / vmag : 0;
      const uz = vmag > 1e-6 ? vy / vmag : 1;

      // Smoothly interpolate forward along velocity, clamped at walls
      const maxAdv = vmag * dtTicks;
      const adv = maxAdv > 1e-4 ? Math.min(maxAdv, Math.max(0, rayDist(map, ar[3], ar[4], ux, uz, maxAdv) - 0.1)) : 0;
      const ax = ar[3] + ux * adv;
      const az = ar[4] + uz * adv;
      const yaw = Math.atan2(ux, uz);
      const ay = isDragon ? 1.02 : 0.96;

      const teamCol = teamHexList[team] || '#f59e0b';
      const mainCol = isDragon
        ? '#ff1744'
        : (coat > 0 ? (coatColors[coat] || teamCol) : (lv === 3 ? '#ff2d20' : (lv === 2 ? '#f59e0b' : teamCol)));
      const tailLen = isDragon ? 8.5 : (lv === 3 ? 6.6 : (lv === 2 ? 4.8 : 3.2));
      const tailW = isDragon ? 0.95 : (lv === 3 ? 0.68 : (lv === 2 ? 0.50 : 0.36));
      const shaftScale = isDragon ? 2.2 : (lv === 3 ? 1.45 : (lv === 2 ? 1.2 : 1.0));

      // 1. Soft dark shadow on ground for clear 3D elevation & readability on bright terrain
      const gndShadow = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
        color: '#0f172a', map: this.streakTex, transparent: true, opacity: 0.34,
        side: THREE.DoubleSide, depthWrite: false,
      }));
      gndShadow.position.set(ax, 0.06, az);
      gndShadow.rotation.y = yaw;
      gndShadow.scale.set(tailW * 0.9, 1, tailLen * 0.9);
      fxGroup.add(gndShadow);

      // 2. Vibrant cross-plane energy tail (team / charge color)
      const outerTrail = new THREE.Mesh(this.streakGeo, new THREE.MeshBasicMaterial({
        color: mainCol, map: this.streakTex, transparent: true, opacity: isDragon ? 0.98 : 0.94,
        side: THREE.DoubleSide, depthWrite: false,
      }));
      outerTrail.position.set(ax, ay, az);
      outerTrail.rotation.y = yaw;
      outerTrail.scale.set(tailW, tailW, tailLen);
      outerTrail.renderOrder = 4;
      fxGroup.add(outerTrail);

      // 3. Hot white inner energy core streak
      const coreTrail = new THREE.Mesh(this.streakGeo, new THREE.MeshBasicMaterial({
        color: '#ffffff', map: this.streakTex, transparent: true, opacity: 0.98,
        side: THREE.DoubleSide, depthWrite: false,
      }));
      coreTrail.position.set(ax, ay + 0.01, az);
      coreTrail.rotation.y = yaw;
      coreTrail.scale.set(tailW * 0.44, tailW * 0.44, tailLen * 0.78);
      coreTrail.renderOrder = 5;
      fxGroup.add(coreTrail);

      // 4. Crisp bright-white arrow shaft + bold colored arrowhead (no black casing!)
      const shaft = new THREE.Mesh(this.shaftGeo, new THREE.MeshBasicMaterial({ color: '#ffffff' }));
      shaft.position.set(ax, ay, az);
      shaft.rotation.y = yaw;
      shaft.scale.set(shaftScale, shaftScale, shaftScale);
      shaft.renderOrder = 6;
      fxGroup.add(shaft);

      const tip = new THREE.Mesh(this.tipGeo, new THREE.MeshBasicMaterial({ color: mainCol }));
      tip.position.set(ax, ay, az);
      tip.rotation.y = yaw;
      tip.scale.setScalar(shaftScale * 1.15);
      tip.renderOrder = 6;
      fxGroup.add(tip);

      // 5. Glowing nose spark on every Lv2+ arrow (stronger on Lv3 & Dragon)
      if (lv >= 2 || isDragon) {
        const glow = new THREE.Mesh(this.starGeo, new THREE.MeshBasicMaterial({
          color: isDragon ? '#ff1744' : '#ffffff', map: this.starTex, transparent: true,
          opacity: lv >= 3 || isDragon ? 0.96 : 0.72, depthWrite: false,
        }));
        glow.position.set(ax + ux * 0.7, ay, az + uz * 0.7);
        glow.scale.setScalar(isDragon ? 1.6 : (lv === 3 ? 1.05 : 0.65));
        if (camera) glow.quaternion.copy(camera.quaternion);
        glow.renderOrder = 7;
        fxGroup.add(glow);
      }
    }

    // 6. Release muzzle flash & ghost tracer for fast/point-blank arrows that completed between sample frames
    if (fPrev && fPrev !== f0) {
      const fade = Math.max(0, 1 - alpha * 0.92);
      if (fade > 0.05) {
        for (let i = 0; i < 12; i++) {
          const pp = fPrev.p[i], p0 = f0.p[i];
          if (!pp || !p0 || !pp[5] || !p0[5]) continue;
          const prevLv = pp[7] || 0;
          const curLv = p0[7] || 0;
          if (prevLv > 0 && curLv === 0 && !p0[12] && !p0[16] && p0[11] < 0) {
            const team = Math.floor(i / 4);
            const teamCol = teamHexList[team] || '#ffffff';
            const ux = pp[2], uz = pp[3];
            const ulen = Math.hypot(ux, uz);
            if (ulen < 1e-5) continue;
            const nx = ux / ulen, nz = uz / ulen;
            const yaw = Math.atan2(nx, nz);

            const spark = new THREE.Mesh(this.starGeo, new THREE.MeshBasicMaterial({
              color: CHARGE_CORE[prevLv] || '#ffffff', map: this.starTex, transparent: true,
              opacity: 0.95 * fade, depthWrite: false,
            }));
            spark.position.set(pp[0] + nx * 0.75, 0.98, pp[1] + nz * 0.75);
            spark.scale.setScalar((0.85 + prevLv * 0.25) * (0.75 + 0.45 * (1 - fade)));
            if (camera) spark.quaternion.copy(camera.quaternion);
            spark.renderOrder = 7;
            fxGroup.add(spark);

            const hasLive = activeArrows.some((a) => a[0] === team && Math.hypot(a[3] - pp[0], a[4] - pp[1]) < 9.5);
            if (!hasLive) {
              const range = prevLv === 3 ? 12.5 : (prevLv === 2 ? 9.5 : 6.8);
              let dist = rayDist(map, pp[0], pp[1], nx, nz, range);
              for (let j = 0; j < 12; j++) {
                if (Math.floor(j / 4) === team) continue;
                const ep = fPrev.p[j];
                if (!ep || !ep[5]) continue;
                const ex = ep[0] - pp[0], ez = ep[1] - pp[1];
                const proj = ex * nx + ez * nz;
                if (proj > 0.3 && proj < dist) {
                  const perp = Math.abs(ex * (-nz) + ez * nx);
                  if (perp < 0.75) dist = proj;
                }
              }
              const tracerLen = Math.max(0.9, dist - 0.4);
              const tx = pp[0] + nx * (0.4 + tracerLen);
              const tz = pp[1] + nz * (0.4 + tracerLen);
              const col = prevLv === 3 ? '#ff2d20' : (prevLv === 2 ? '#f59e0b' : teamCol);
              const tracer = new THREE.Mesh(this.streakGeo, new THREE.MeshBasicMaterial({
                color: col, map: this.streakTex, transparent: true, opacity: 0.88 * fade,
                side: THREE.DoubleSide, depthWrite: false,
              }));
              tracer.position.set(tx, 0.94, tz);
              tracer.rotation.y = yaw;
              tracer.scale.set(0.36 + prevLv * 0.1, 0.36 + prevLv * 0.1, tracerLen);
              tracer.renderOrder = 4;
              fxGroup.add(tracer);

              const tracerCore = new THREE.Mesh(this.streakGeo, new THREE.MeshBasicMaterial({
                color: '#ffffff', map: this.streakTex, transparent: true, opacity: 0.92 * fade,
                side: THREE.DoubleSide, depthWrite: false,
              }));
              tracerCore.position.set(tx, 0.95, tz);
              tracerCore.rotation.y = yaw;
              tracerCore.scale.set(0.14 + prevLv * 0.04, 0.14 + prevLv * 0.04, tracerLen * 0.85);
              tracerCore.renderOrder = 5;
              fxGroup.add(tracerCore);
            }
          }
        }
      }
    }
  }

  addDashVisuals(fxGroup, { f0, f1, fPrev, alpha, teamHexList, lerp }) {
    const afters = f0.af || [];
    if (!afters.length) return;

    const pPos = [];
    for (let i = 0; i < 12; i++) {
      const p0 = f0.p[i], p1 = f1.p[i][0] === null ? p0 : f1.p[i];
      pPos.push({
        team: Math.floor(i / 4),
        alive: !!p0[5],
        x: lerp(p0[0], p1[0], alpha),
        z: lerp(p0[1], p1[1], alpha),
        lv: p0[7] || 0,
        prevLv: fPrev?.p?.[i]?.[7] || 0,
      });
    }

    const linkedPlayers = new Set();

    for (const af of afters) {
      // af: [team, x, y, ttl]
      const team = af[0], ax = af[1], az = af[2], ttl = af[3];
      const life = Math.max(0.12, Math.min(1, ttl / 8));
      const teamCol = teamHexList[team] || '#fde047';

      // 1. Stylized golden + team-colored afterimage silhouette
      const outerBody = new THREE.Mesh(this.ghostBodyGeo, new THREE.MeshBasicMaterial({
        color: teamCol, transparent: true, opacity: life * 0.62, depthWrite: false,
      }));
      outerBody.position.set(ax, 0.55, az);
      outerBody.scale.setScalar(1.16);
      fxGroup.add(outerBody);

      const innerBody = new THREE.Mesh(this.ghostBodyGeo, new THREE.MeshBasicMaterial({
        color: '#fef08a', transparent: true, opacity: life * 0.78, depthWrite: false,
      }));
      innerBody.position.set(ax, 0.55, az);
      innerBody.scale.set(0.78, 0.96, 0.78);
      fxGroup.add(innerBody);

      const head = new THREE.Mesh(this.ghostHeadGeo, new THREE.MeshBasicMaterial({
        color: '#fef9c3', transparent: true, opacity: life * 0.8, depthWrite: false,
      }));
      head.position.set(ax, 0.55, az);
      fxGroup.add(head);

      // 2. Ground burst shockwave ring at the start of the slide-step
      const expand = 1.05 + (1 - life) * 1.25;
      const ringDark = new THREE.Mesh(this.burstRingGeo, new THREE.MeshBasicMaterial({
        color: '#0f172a', transparent: true, opacity: life * 0.45, side: THREE.DoubleSide, depthWrite: false,
      }));
      ringDark.position.set(ax, 0.055, az);
      ringDark.scale.setScalar(expand * 1.05);
      fxGroup.add(ringDark);

      const ringGold = new THREE.Mesh(this.burstRingGeo, new THREE.MeshBasicMaterial({
        color: '#fde047', transparent: true, opacity: life * 0.95, side: THREE.DoubleSide, depthWrite: false,
      }));
      ringGold.position.set(ax, 0.075, az);
      ringGold.scale.setScalar(expand);
      fxGroup.add(ringGold);

      // 3. Connect afterimage to the sliding teammate with bold speed-streak ribbons
      if (ttl >= 2) {
        let bestIdx = -1, bestDist = 4.2;
        for (let i = 0; i < 12; i++) {
          const pp = pPos[i];
          if (!pp.alive || pp.team !== team) continue;
          const d = Math.hypot(pp.x - ax, pp.z - az);
          if (d >= 0.3 && d < bestDist) {
            bestDist = d;
            bestIdx = i;
          }
        }
        if (bestIdx >= 0) {
          const pp = pPos[bestIdx];
          const dx = pp.x - ax, dz = pp.z - az;
          const yaw = Math.atan2(dx, dz);

          const darkBand = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
            color: '#0f172a', map: this.streakTex, transparent: true, opacity: life * 0.45,
            side: THREE.DoubleSide, depthWrite: false,
          }));
          darkBand.position.set(pp.x, 0.08, pp.z);
          darkBand.rotation.y = yaw;
          darkBand.scale.set(1.45, 1, bestDist);
          fxGroup.add(darkBand);

          const groundBand = new THREE.Mesh(this.flatRibbonGeo, new THREE.MeshBasicMaterial({
            color: '#fde047', map: this.streakTex, transparent: true, opacity: life * 0.92,
            side: THREE.DoubleSide, depthWrite: false,
          }));
          groundBand.position.set(pp.x, 0.115, pp.z);
          groundBand.rotation.y = yaw;
          groundBand.scale.set(1.12, 1, bestDist);
          groundBand.renderOrder = 3;
          fxGroup.add(groundBand);

          // 3 parallel waist-height speed lines (center white, flanking team color)
          const perpX = Math.cos(yaw), perpZ = -Math.sin(yaw);
          for (const [off, col, w, h] of [
            [0, '#ffffff', 0.28, 0.68],
            [-0.46, teamCol, 0.20, 0.52],
            [0.46, teamCol, 0.20, 0.52],
          ]) {
            const line = new THREE.Mesh(this.streakGeo, new THREE.MeshBasicMaterial({
              color: col, map: this.streakTex, transparent: true, opacity: life * 0.95,
              side: THREE.DoubleSide, depthWrite: false,
            }));
            line.position.set(pp.x + perpX * off, h, pp.z + perpZ * off);
            line.rotation.y = yaw;
            line.scale.set(w, w, bestDist * 1.08);
            line.renderOrder = 4;
            fxGroup.add(line);
          }

          // Charge level-up burst ring when a slide-step jumps charge tier
          if (!linkedPlayers.has(bestIdx) && pp.lv > pp.prevLv && pp.lv >= 2) {
            linkedPlayers.add(bestIdx);
            const upRing = new THREE.Mesh(this.burstRingGeo, new THREE.MeshBasicMaterial({
              color: CHARGE_CORE[pp.lv] || '#ff2d20', transparent: true, opacity: life * 0.98,
              side: THREE.DoubleSide, depthWrite: false,
            }));
            upRing.position.set(pp.x, 0.15, pp.z);
            upRing.scale.setScalar(1.35 + (1 - life) * 0.75);
            upRing.renderOrder = 5;
            fxGroup.add(upRing);
          }
        }
      }
    }
  }
}
