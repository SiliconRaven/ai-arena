// Molotov fire: flame tongues that lick upwards (camera-facing quads with a procedural flame shader, one
// instanced draw for every flame on the map), a scorched patch with a glowing rim marking the burning area,
// and the thrown bottle as a bottle with a burning rag. Animation follows replay time, so a paused replay
// shows still flames and nothing is redrawn.
import * as THREE from 'three';

const MAX_FLAMES = 160;

const flameVert = `
attribute float aSeed;
varying vec2 vUv;
varying float vSeed;
void main() {
  vUv = uv; vSeed = aSeed;
  vec3 center = (modelMatrix * instanceMatrix * vec4(0.0, 0.0, 0.0, 1.0)).xyz;
  float sx = length(instanceMatrix[0].xyz), sy = length(instanceMatrix[1].xyz);
  vec3 right = vec3(viewMatrix[0][0], viewMatrix[1][0], viewMatrix[2][0]);
  // Lean between world up and screen up so tongues rise on screen from a high camera too.
  vec3 camUp = vec3(viewMatrix[0][1], viewMatrix[1][1], viewMatrix[2][1]);
  vec3 up = normalize(mix(vec3(0.0, 1.0, 0.0), camUp, 0.55));
  vec3 wp = center + right * position.x * sx + up * position.y * sy;
  gl_Position = projectionMatrix * viewMatrix * vec4(wp, 1.0);
}`;

const flameFrag = `
uniform float uTime;
varying vec2 vUv;
varying float vSeed;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}
float fbm(vec2 p) { return 0.55 * noise(p) + 0.3 * noise(p * 2.1) + 0.15 * noise(p * 4.3); }
void main() {
  float t = uTime * 1.9 + vSeed * 11.0;
  float y = vUv.y;
  float cx = (vUv.x - 0.5) * 2.0;
  // Rising noise eats into a body that is wide at the base and narrows upwards: several tongues per quad.
  float n = fbm(vec2(vUv.x * 3.2 + vSeed * 13.0, y * 2.6 - t)) * 0.68
          + fbm(vec2(vUv.x * 7.0 - vSeed * 7.0, y * 5.2 - t * 1.7)) * 0.32;
  float bend = (fbm(vec2(y * 1.5 - t * 0.6, vSeed * 5.0)) - 0.5) * 0.5 * y;
  float shape = 1.0 - pow(abs(cx + bend) / (1.02 - y * 0.62), 2.0);
  shape *= smoothstep(0.0, 0.07, y);
  float I = shape * (1.18 - y) - (n - 0.32) * (0.38 + y * 0.95);
  if (I < 0.05) discard;
  vec3 col = mix(vec3(0.72, 0.09, 0.02), vec3(0.98, 0.34, 0.03), smoothstep(0.05, 0.28, I));
  col = mix(col, vec3(1.0, 0.62, 0.10), smoothstep(0.28, 0.5, I));
  col = mix(col, vec3(1.0, 0.86, 0.36), smoothstep(0.52, 0.74, I));
  col = mix(col, vec3(1.0, 0.96, 0.78), smoothstep(0.78, 0.98, I));
  gl_FragColor = vec4(col, smoothstep(0.05, 0.2, I) * 0.96);
}`;

function radialTexture(stops) {
  const c = document.createElement('canvas'); c.width = c.height = 128;
  const g = c.getContext('2d');
  const grd = g.createRadialGradient(64, 64, 0, 64, 64, 64);
  for (const [o, col] of stops) grd.addColorStop(o, col);
  g.fillStyle = grd; g.fillRect(0, 0, 128, 128);
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  return tex;
}

export class FireFx {
  constructor(parent) {
    this.group = new THREE.Group();
    parent.add(this.group);
    const quad = new THREE.PlaneGeometry(1, 1);
    quad.translate(0, 0.5, 0);
    this.uniforms = { uTime: { value: 0 } };
    this.flames = new THREE.InstancedMesh(quad, new THREE.ShaderMaterial({
      uniforms: this.uniforms, vertexShader: flameVert, fragmentShader: flameFrag,
      transparent: true, depthWrite: false, side: THREE.DoubleSide,
    }), MAX_FLAMES);
    this.seeds = new THREE.InstancedBufferAttribute(new Float32Array(MAX_FLAMES), 1);
    this.flames.geometry.setAttribute('aSeed', this.seeds);
    this.flames.frustumCulled = false;
    this.flames.renderOrder = 3;
    this.group.add(this.flames);

    // Ground: soot in the middle, a hot orange rim at the edge of the burning area.
    this.scorchTex = radialTexture([[0, 'rgba(40,18,8,0.78)'], [0.62, 'rgba(70,28,10,0.55)'], [0.84, 'rgba(255,110,20,0.75)'], [0.93, 'rgba(255,170,60,0.5)'], [1, 'rgba(255,120,0,0)']]);
    this.glowTex = radialTexture([[0, 'rgba(255,200,90,0.55)'], [0.5, 'rgba(255,120,30,0.28)'], [1, 'rgba(255,80,0,0)']]);
    this.discGeo = new THREE.PlaneGeometry(2, 2);
    this.discGeo.rotateX(-Math.PI / 2);
    this.pools = [];
    // Thrown bottle: brown glass with a cork and a rag.
    this.bottles = [];
    this.bottleGeo = new THREE.CylinderGeometry(0.085, 0.1, 0.28, 8);
    this.neckGeo = new THREE.CylinderGeometry(0.04, 0.06, 0.12, 8);
    this.neckGeo.translate(0, 0.2, 0);
    this.glassMat = new THREE.MeshLambertMaterial({ color: '#8a4b14', emissive: '#3a1a04' });
    this.ragMat = new THREE.MeshLambertMaterial({ color: '#efe3c8' });
    this._m = new THREE.Matrix4();
    this._q = new THREE.Quaternion();
    this._s = new THREE.Vector3();
    this._p = new THREE.Vector3();
  }

  _pool(i) {
    while (this.pools.length <= i) {
      const scorch = new THREE.Mesh(this.discGeo, new THREE.MeshBasicMaterial({ map: this.scorchTex, transparent: true, depthWrite: false }));
      const glow = new THREE.Mesh(this.discGeo, new THREE.MeshBasicMaterial({ map: this.glowTex, transparent: true, depthWrite: false, blending: THREE.AdditiveBlending }));
      scorch.renderOrder = 1; glow.renderOrder = 2;
      this.group.add(scorch, glow);
      this.pools.push({ scorch, glow });
    }
    return this.pools[i];
  }

  _bottle(i) {
    while (this.bottles.length <= i) {
      const g = new THREE.Group();
      const body = new THREE.Mesh(this.bottleGeo, this.glassMat);
      const neck = new THREE.Mesh(this.neckGeo, this.ragMat);
      g.add(body, neck);
      this.group.add(g);
      this.bottles.push(g);
    }
    return this.bottles[i];
  }

  _flame(n, x, y, z, w, h, seed) {
    if (n >= MAX_FLAMES) return n;
    this._p.set(x, y, z); this._s.set(w, h, 1);
    this._m.compose(this._p, this._q, this._s);
    this.flames.setMatrixAt(n, this._m);
    this.seeds.array[n] = seed;
    return n + 1;
  }

  // pools: replay `fire` rows [team,x,y,radius,ttl,max_ttl]; flights: `mf` rows [team,sx,sy,tx,ty,elapsed,total].
  update(pools, flights, sec) {
    this.uniforms.uTime.value = sec;
    let n = 0;
    pools.forEach((fp, i) => {
      const [, x, z, r, ttl, maxTtl] = fp;
      const life = maxTtl ? ttl / maxTtl : Math.min(1, ttl / 20);
      // Flare up in the first moments, die down over the last fifth.
      const grow = Math.min(1, (1 - life) * 8 + 0.35);
      const fade = Math.min(1, life * 5);
      const k = grow * fade;
      const pool = this._pool(i);
      pool.scorch.visible = pool.glow.visible = true;
      pool.scorch.position.set(x, 0.05, z);
      pool.scorch.scale.setScalar(r * 1.06);
      pool.scorch.material.opacity = Math.min(1, 0.4 + life * 1.5);
      const flick = 0.85 + 0.15 * Math.sin(sec * 13 + i * 2.1) * Math.sin(sec * 7.3 + i);
      pool.glow.position.set(x, 0.07, z);
      pool.glow.scale.setScalar(r * 1.25);
      pool.glow.material.opacity = k * flick;
      // Overlapping blazes spread over the area (sunflower spiral), taller towards the middle.
      const count = Math.max(5, Math.min(22, Math.round(r * r * 1.5)));
      const seed0 = (x * 12.9898 + z * 78.233) % 1;
      for (let j = 0; j < count; j++) {
        const rr = r * 0.8 * Math.sqrt((j + 0.5) / count);
        const a = j * 2.39996 + seed0 * 6.28;
        const centre = 1 - rr / r;
        const h = (1.0 + 1.0 * centre) * (0.8 + 0.45 * ((j * 0.618 + seed0) % 1)) * k;
        if (h < 0.05) continue;
        n = this._flame(n, x + Math.cos(a) * rr, 0.02, z + Math.sin(a) * rr, h * 0.95, h, seed0 + j * 0.173);
      }
    });
    for (let i = pools.length; i < this.pools.length; i++) this.pools[i].scorch.visible = this.pools[i].glow.visible = false;

    flights.forEach((mf, i) => {
      const frac = Math.max(0, Math.min(1, mf[5] / Math.max(1, mf[6])));
      const x = mf[1] + (mf[3] - mf[1]) * frac, z = mf[2] + (mf[4] - mf[2]) * frac;
      const y = 0.85 + Math.sin(Math.PI * frac) * 3.8;
      const b = this._bottle(i);
      b.visible = true;
      b.position.set(x, y, z);
      b.rotation.set(sec * 9 + i, 0, sec * 6);
      n = this._flame(n, x, y + 0.12, z, 0.32, 0.5, 0.31 + i * 0.7);
    });
    for (let i = flights.length; i < this.bottles.length; i++) this.bottles[i].visible = false;

    this.flames.count = n;
    this.flames.instanceMatrix.needsUpdate = true;
    this.seeds.needsUpdate = true;
  }
}
