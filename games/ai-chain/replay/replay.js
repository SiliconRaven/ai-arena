import * as T from 'three';
import { OrbitControls } from 'OrbitControls';
const TEAM_PALETTE = [
  { fill: '#e11d48', hex: 0xe11d48, light: 0xfda4af, name: '红方' },
  { fill: '#0284c7', hex: 0x0284c7, light: 0x7dd3fc, name: '蓝方' },
  { fill: '#d97706', hex: 0xd97706, light: 0xfcd34d, name: '金方' },
  { fill: '#16a34a', hex: 0x16a34a, light: 0x86efac, name: '绿方' },
  { fill: '#9333ea', hex: 0x9333ea, light: 0xd8b4fe, name: '紫方' },
  { fill: '#0d9488', hex: 0x0d9488, light: 0x5eead4, name: '青方' }
];

const EVENT_META = {
  ball_hit: { label: '重锤命中', color: '#ff9e2c', hex: 0xff9e2c },
  wall_hit: { label: '撞墙重伤', color: '#bb66ff', hex: 0xbb66ff },
  ball_clash: { label: '重锤对撞', color: '#38bdf8', hex: 0x38bdf8 },
  ball_embed: { label: '铁球嵌入', color: '#eab308', hex: 0xeab308 },
  ball_extract: { label: '拔锤成功', color: '#22d3ee', hex: 0x22d3ee },
  extract_interrupt: { label: '拔锤打断', color: '#f43f5e', hex: 0xf43f5e },
  pillar_collapse: { label: '石柱崩塌', color: '#94a3b8', hex: 0x94a3b8, timeline: false },
  wall_collapse: { label: '石墙崩塌', color: '#94a3b8', hex: 0x94a3b8, timeline: false },
  ko: { label: '淘汰出局', color: '#ef4444', hex: 0xef4444 }
};

const CAUSE_LABELS = {
  cliff_ko: '被击坠崖',
  self_cliff: '自甩坠崖',
  ball_ko: '重锤击杀',
  wall_ko: '压墙秒杀',
  slam_ko: '击飞撞墙',
  self_wall: '自撞淘汰'
};

const CHAIN_LINKS = 28;
const TRAIL_STEPS = 10;
const SLIP_PUFFS = 6;
const FX_SLOTS = 24;
const FX_SPARKS = 12;
const FX_PUFFS = 6;
const BALL_AIR_Y = 1.15;
const BALL_GROUND_Y = 0.36;
const BALL_PILLAR_Y = 1.25;
const VICTORY_ZOOM_DURATION = 0.9;
const VICTORY_ORBIT_SPEED = 0.28;
const VICTORY_DIST_H = 5.4;
const VICTORY_HEIGHT = 3.55;
const VICTORY_TARGET_Y = 1.28;
const VICTORY_SPARKLES = 28;

function ballHeightForEmbed(embed) {
  if (embed === 'ground') return BALL_GROUND_Y;
  if (embed === 'pillar' || embed === 'wall') return BALL_PILLAR_Y;
  return BALL_AIR_Y;
}

function readBallZ(p) {
  if (!p || typeof p !== 'object') return null;
  const raw = p.bz ?? p.b?.z ?? p.ball_z;
  if (raw === undefined || raw === null) return null;
  const num = Number(raw);
  return Number.isFinite(num) ? num : null;
}

function ballRenderY(embed, bz) {
  if (bz === null || bz === undefined || !Number.isFinite(bz)) {
    return ballHeightForEmbed(embed);
  }
  if (embed === 'ground') return clamp(bz + 0.36, 0.24, 0.56);
  if (embed === 'pillar' || embed === 'wall') return clamp(bz + 0.38, 0.72, 1.65);
  return bz + 0.38;
}

function computeCollapseJag(x, z) {
  const ang = Math.atan2(z, x);
  return (
    0.18 * Math.sin(ang * 9.0 + 1.3) +
    0.10 * Math.sin(ang * 19.0 - 0.7) +
    0.06 * Math.cos(ang * 31.0 + 2.1)
  );
}

function closestPointOnSegment2D(px, pz, x1, z1, x2, z2) {
  const dx = x2 - x1;
  const dz = z2 - z1;
  const lenSq = dx * dx + dz * dz;
  if (lenSq <= 1e-8) return { x: x1, z: z1 };
  const t = clamp(((px - x1) * dx + (pz - z1) * dz) / lenSq, 0, 1);
  return { x: x1 + dx * t, z: z1 + dz * t };
}

// ---------------------------------------------------------------------------
// 6 Hand-Painted Stylized Tabletop Diorama Biomes (+ Full Legacy Aliases)
// ---------------------------------------------------------------------------

const MAP_ID_TO_THEME = {
  // 6 New Stylized Tabletop Diorama Maps
  ember_caldera: 'ember_caldera',
  twin_bastions: 'emerald_coast',
  emerald_coast: 'emerald_coast',
  jade_sinkholes: 'jade_garden',
  jade_garden: 'jade_garden',
  frost_fissure: 'frost_fissure',
  sun_colosseum: 'sun_colosseum',
  astral_well: 'astral_well',
  // Legacy multi-island & single-island map IDs (cup-01 & cup-02 compatibility)
  sky_hub: 'emerald_coast',
  ruined_bastion: 'emerald_coast',
  twin_citadels: 'ember_caldera',
  ring_archipelago: 'jade_garden',
  tri_mesa: 'sun_colosseum',
  frost_cross: 'frost_fissure',
  jade_terraces: 'jade_garden',
  desert_colosseum: 'sun_colosseum',
  astral_citadel: 'astral_well',
  classic: 'emerald_coast',
  fortress: 'ember_caldera',
  crossroads: 'jade_garden',
  colosseum: 'sun_colosseum',
  pinball: 'frost_fissure',
  citadel: 'jade_garden',
  canyon: 'sun_colosseum',
  observatory: 'astral_well'
};

const THEME_ALIASES = {
  // Legacy theme keys -> 6 diorama biomes
  sky_shire: 'emerald_coast',
  sky_sanctuary: 'emerald_coast',
  sunlit_ruins: 'emerald_coast',
  volcanic_keep: 'ember_caldera',
  volcanic_bastion: 'ember_caldera',
  sakura_shrine: 'jade_garden',
  sakura_courtyard: 'jade_garden',
  mesa_canyon: 'sun_colosseum',
  red_canyon: 'sun_colosseum',
  frost_glacier: 'frost_fissure',
  frost_citadel: 'frost_fissure',
  jade_temple: 'jade_garden',
  jade_ruins: 'jade_garden',
  desert_oasis: 'sun_colosseum',
  desert_colosseum: 'sun_colosseum',
  astral_end: 'astral_well',
  astral_observatory: 'astral_well'
};

const THEMES = {
  ember_caldera: {
    key: 'ember_caldera',
    name: '熔炉环坑',
    biome: 'ember_caldera',
    shaderMode: 0,
    exposure: 1.08,
    stageCssBg: 'linear-gradient(180deg, #1b101d 0%, #4b1d28 48%, #c2552b 100%)',
    sky: {
      stops: ['#190e1c', '#451c27', '#9c3b24', '#e07a38'],
      sunGlow: { x: 0.72, y: 0.62, r: 0.46, color: 'rgba(255, 162, 74, 0.56)' },
      horizonMist: 'rgba(228, 108, 48, 0.32)'
    },
    fog: { color: 0x4b2124, near: 42, far: 135 },
    lights: {
      hemiSky: 0xffe6d0,
      hemiGround: 0x8f3a22,
      hemiIntensity: 1.18,
      sunColor: 0xffd7ad,
      sunIntensity: 1.95,
      sunPos: [-18, 28, 16],
      rimColor: 0xff7b29,
      rimIntensity: 0.78,
      rimPos: [18, 10, -18],
      pitLightColor: 0xff6b1f,
      pitLightIntensity: 3.4,
      pitLightDistance: 12.5
    },
    hazard: {
      fogColor: 0x3d2224,
      pitRimColor: 0xff8533,
      pitRimEmissive: 0xff4d00,
      contactColor: 0xff9b3d,
      contactAdditive: true,
      contactOpacity: 0.68
    },
    floor: {
      style: 'ember_caldera',
      stops: ['#a59688', '#98897c', '#897a6e', '#786a5f'],
      ringStroke: 'rgba(66, 52, 46, 0.26)',
      spokeStroke: 'rgba(72, 56, 48, 0.20)',
      emblemStroke: 'rgba(218, 108, 38, 0.66)',
      emblemSoft: 'rgba(242, 168, 76, 0.34)',
      borderOuter: 'rgba(236, 114, 42, 0.66)',
      borderInner: 'rgba(84, 62, 52, 0.48)',
      islandColors: [0xa49587, 0x97887b, 0x897a6e, 0x796b60],
      rimBorderColor: 0xff9a48,
      slabEdgeTint: 0x5c473e,
      slabLipColor: 0x4f4340,
      slabRockMid: 0x382f32,
      slabRockDeep: 0x1e171b,
      coreLipColor: 0x625550,
      spireColor: 0x2e2629,
      crackTint: 0xffa65c,
      crackEmissive: 0xff4d12,
      rimCalm: 0xf97316,
      rimActiveA: 0xff5412,
      rimActiveB: 0xffe066,
      pebbleColors: [0x6e625a, 0xff6b24, 0x362e32],
      roughness: 0.87,
      metalness: 0.04
    },
    bridge: {
      style: 'ember',
      curbColor: 0x312b34,
      postColor: 0x403845,
      beamColor: 0x221d26,
      pierColor: 0x241e27,
      lanternColor: 0xffd269,
      lanternEmissive: 0xff5a00,
      roughness: 0.72,
      metalness: 0.24
    },
    pillar: {
      style: 'basalt',
      plinth: 0x2a252e,
      shaft: 0x3b3540,
      trim: 0xff6e24,
      trimEmissive: 0xff4500,
      trimEmissiveIntensity: 1.15,
      cap: 0x524a59,
      rockRoot: 0x221d26,
      roughness: 0.76,
      metalness: 0.16,
      footprintCalm: 0xa64d28,
      footprintCrack: 0xff6a1f
    },
    wall: {
      style: 'basalt',
      plinth: 0x29242d,
      body: 0x3d3743,
      trim: 0xff6e24,
      trimEmissive: 0xff4500,
      trimEmissiveIntensity: 1.15,
      cap: 0x544b5c,
      lanternColor: 0xffd166,
      lanternEmissive: 0xff5400,
      rockRoot: 0x201b24,
      roughness: 0.76,
      metalness: 0.16,
      footprintCalm: 0xa64d28,
      footprintCrack: 0xff6a1f
    },
    atmosphere: {
      particles: { type: 'embers', count: 52, colors: [0xff7426, 0xffae38, 0xffe478], size: 0.12 }
    },
    fx: {
      debris: [0x443e49, 0xff6b24, 0x625766, 0x29232c],
      dust: [0x6e5456, 0x9c624d]
    }
  },

  emerald_coast: {
    key: 'emerald_coast',
    name: '双屿断桥',
    biome: 'emerald_coast',
    shaderMode: 1,
    exposure: 1.06,
    stageCssBg: 'linear-gradient(180deg, #2a86c8 0%, #6ac2eb 54%, #c6eef8 100%)',
    sky: {
      stops: ['#267ec4', '#5db8e8', '#a8e2f6', '#d8f4fc'],
      sunGlow: { x: 0.24, y: 0.26, r: 0.38, color: 'rgba(255, 250, 224, 0.72)' },
      horizonMist: 'rgba(208, 245, 248, 0.48)'
    },
    fog: { color: 0x99d9e8, near: 46, far: 145 },
    lights: {
      hemiSky: 0xfffdf6,
      hemiGround: 0x4caea8,
      hemiIntensity: 1.28,
      sunColor: 0xfff5dc,
      sunIntensity: 1.88,
      sunPos: [-20, 32, 16],
      rimColor: 0x5eead4,
      rimIntensity: 0.50,
      rimPos: [20, 12, -18],
      pitLightColor: 0x38d9c8,
      pitLightIntensity: 2.0,
      pitLightDistance: 11.0
    },
    hazard: {
      fogColor: 0x48a8b8,
      pitRimColor: 0x8ef5e8,
      pitRimEmissive: 0x14b8a6,
      contactColor: 0xe6fffd,
      contactAdditive: false,
      contactOpacity: 0.62
    },
    floor: {
      style: 'emerald_coast',
      stops: ['#e8dec4', '#dfd2b3', '#d3c29e', '#c4b18a'],
      ringStroke: 'rgba(128, 108, 74, 0.24)',
      spokeStroke: 'rgba(116, 104, 72, 0.20)',
      emblemStroke: 'rgba(196, 114, 62, 0.68)',
      emblemSoft: 'rgba(92, 162, 104, 0.36)',
      borderOuter: 'rgba(198, 120, 68, 0.66)',
      borderInner: 'rgba(84, 134, 88, 0.48)',
      islandColors: [0xe6dcc2, 0xddd0b0, 0xd0bf9b, 0xc1ae87],
      rimBorderColor: 0xf4dfb0,
      slabEdgeTint: 0x9e8f72,
      slabLipColor: 0xa69474,
      slabRockMid: 0x847660,
      slabRockDeep: 0x5c5346,
      coreLipColor: 0xb09d7c,
      spireColor: 0x7a6e5a,
      crackTint: 0xf6bc78,
      crackEmissive: 0xd97706,
      rimCalm: 0x2dd4bf,
      rimActiveA: 0xea580c,
      rimActiveB: 0xfef08a,
      pebbleColors: [0xe5dac0, 0x6ea862, 0xc26e46, 0x8d806a],
      roughness: 0.85,
      metalness: 0.04
    },
    bridge: {
      style: 'coastal',
      curbColor: 0xc2704a,
      postColor: 0xdcccb0,
      beamColor: 0x7b563a,
      pierColor: 0x7a6d5c,
      lanternColor: 0xfff0b2,
      lanternEmissive: 0xf59e0b,
      roughness: 0.82,
      metalness: 0.05
    },
    pillar: {
      style: 'coastal_ruin',
      plinth: 0xb6a488,
      shaft: 0xe7dcc2,
      trim: 0xc86a42,
      trimEmissive: 0x5c240e,
      trimEmissiveIntensity: 0.14,
      cap: 0xf2e9d4,
      moss: 0x6ba05a,
      rockRoot: 0x766a58,
      roughness: 0.82,
      metalness: 0.05,
      footprintCalm: 0x6c8c62,
      footprintCrack: 0xd97706
    },
    wall: {
      style: 'coastal_ruin',
      plinth: 0xb4a286,
      body: 0xe9dec4,
      trim: 0xc86a42,
      trimEmissive: 0x5c240e,
      trimEmissiveIntensity: 0.14,
      cap: 0xf3ead6,
      moss: 0x6ba05a,
      lanternColor: 0xfff0a8,
      lanternEmissive: 0xf59e0b,
      rockRoot: 0x746856,
      roughness: 0.82,
      metalness: 0.05,
      footprintCalm: 0x6c8c62,
      footprintCrack: 0xd97706
    },
    atmosphere: {
      particles: { type: 'leaves', count: 44, colors: [0x9be07a, 0xfde68a, 0xffffff, 0xfdba74], size: 0.14 }
    },
    fx: {
      debris: [0xe6dbc0, 0x6ea65e, 0xc46840, 0x827662],
      dust: [0xf4ebd6, 0xded0b2]
    }
  },

  jade_garden: {
    key: 'jade_garden',
    name: '翠玉天坑',
    biome: 'jade_garden',
    shaderMode: 2,
    exposure: 1.08,
    stageCssBg: 'linear-gradient(180deg, #1b3d42 0%, #3a7c76 52%, #b6dfd2 100%)',
    sky: {
      stops: ['#1a3c42', '#347470', '#86c2b4', '#d8ead6'],
      sunGlow: { x: 0.72, y: 0.36, r: 0.44, color: 'rgba(255, 232, 178, 0.56)' },
      horizonMist: 'rgba(164, 224, 208, 0.42)'
    },
    fog: { color: 0x5ba398, near: 44, far: 140 },
    lights: {
      hemiSky: 0xfff8e6,
      hemiGround: 0x3b8575,
      hemiIntensity: 1.24,
      sunColor: 0xffeac2,
      sunIntensity: 1.78,
      sunPos: [-18, 30, 16],
      rimColor: 0x34d399,
      rimIntensity: 0.62,
      rimPos: [20, 12, -18],
      pitLightColor: 0x2ee6b4,
      pitLightIntensity: 3.1,
      pitLightDistance: 12.0
    },
    hazard: {
      fogColor: 0x265c56,
      pitRimColor: 0x5ef2c8,
      pitRimEmissive: 0x10b981,
      contactColor: 0x6ee7c7,
      contactAdditive: true,
      contactOpacity: 0.56
    },
    floor: {
      style: 'jade_garden',
      stops: ['#cfdcd0', '#bed0c0', '#abc1ae', '#97b09b'],
      ringStroke: 'rgba(42, 114, 88, 0.26)',
      spokeStroke: 'rgba(54, 106, 86, 0.22)',
      emblemStroke: 'rgba(24, 168, 124, 0.72)',
      emblemSoft: 'rgba(104, 212, 174, 0.38)',
      borderOuter: 'rgba(32, 162, 122, 0.68)',
      borderInner: 'rgba(66, 98, 84, 0.48)',
      islandColors: [0xcfdcd0, 0xbecfc0, 0xa9bfa9, 0x95ad99],
      rimBorderColor: 0x86efca,
      slabEdgeTint: 0x527a66,
      slabLipColor: 0x546e62,
      slabRockMid: 0x425950,
      slabRockDeep: 0x293b35,
      coreLipColor: 0x6e8c7c,
      spireColor: 0x3d544c,
      crackTint: 0x74e8be,
      crackEmissive: 0x10b981,
      rimCalm: 0x2dd4bf,
      rimActiveA: 0x10b981,
      rimActiveB: 0x99f6e4,
      pebbleColors: [0xbccbc0, 0x2eb888, 0x5d7569],
      roughness: 0.80,
      metalness: 0.06
    },
    bridge: {
      style: 'jade',
      curbColor: 0x587467,
      postColor: 0x728f80,
      beamColor: 0x3d544a,
      pierColor: 0x3b5248,
      lanternColor: 0xffe9a6,
      lanternEmissive: 0xf59e0b,
      roughness: 0.76,
      metalness: 0.08
    },
    pillar: {
      style: 'jade_screen',
      plinth: 0x687e71,
      shaft: 0xadbca9,
      trim: 0x22c492,
      trimEmissive: 0x0d8a64,
      trimEmissiveIntensity: 0.68,
      cap: 0x354d46,
      lanternColor: 0xffebb0,
      lanternEmissive: 0xf59e0b,
      rockRoot: 0x3e544b,
      roughness: 0.76,
      metalness: 0.08,
      footprintCalm: 0x3c7662,
      footprintCrack: 0x10b981
    },
    wall: {
      style: 'jade_screen',
      plinth: 0x647a6d,
      body: 0xb1c0ad,
      trim: 0x24c694,
      trimEmissive: 0x0d8a64,
      trimEmissiveIntensity: 0.72,
      cap: 0x324a44,
      lanternColor: 0xffebb0,
      lanternEmissive: 0xf59e0b,
      rockRoot: 0x3c5249,
      roughness: 0.76,
      metalness: 0.08,
      footprintCalm: 0x3c7662,
      footprintCrack: 0x10b981
    },
    atmosphere: {
      particles: { type: 'fireflies', count: 52, colors: [0x6ee7b7, 0xfef08a, 0x34d399], size: 0.13 }
    },
    fx: {
      debris: [0xbed0c0, 0x22ba88, 0x7c9484, 0x4b6258],
      dust: [0xd6ebe0, 0xb2ccbe]
    }
  },

  frost_fissure: {
    key: 'frost_fissure',
    name: '霜裂冰原',
    biome: 'frost_fissure',
    shaderMode: 3,
    exposure: 1.05,
    stageCssBg: 'linear-gradient(180deg, #0f2144 0%, #1d4e78 50%, #6ac8dc 100%)',
    sky: {
      stops: ['#0d1e3e', '#1b4972', '#3a86a8', '#8ad6e4'],
      aurora: true,
      horizonMist: 'rgba(156, 232, 248, 0.34)'
    },
    fog: { color: 0x3d7d9c, near: 46, far: 145 },
    lights: {
      hemiSky: 0xedfaff,
      hemiGround: 0x4c78a6,
      hemiIntensity: 1.24,
      sunColor: 0xf2faff,
      sunIntensity: 1.72,
      sunPos: [-20, 32, 16],
      rimColor: 0x7c8cf8,
      rimIntensity: 0.64,
      rimPos: [20, 14, -18],
      pitLightColor: 0x4ce8ff,
      pitLightIntensity: 3.0,
      pitLightDistance: 12.0
    },
    hazard: {
      fogColor: 0x1f496e,
      pitRimColor: 0x66f0ff,
      pitRimEmissive: 0x06b6d4,
      contactColor: 0x7ee8ff,
      contactAdditive: true,
      contactOpacity: 0.58
    },
    floor: {
      style: 'frost_fissure',
      stops: ['#e4f4fc', '#d1eaf8', '#b8def2', '#9ecde8'],
      ringStroke: 'rgba(58, 138, 186, 0.24)',
      spokeStroke: 'rgba(72, 152, 200, 0.20)',
      emblemStroke: 'rgba(34, 182, 224, 0.68)',
      emblemSoft: 'rgba(124, 140, 248, 0.38)',
      borderOuter: 'rgba(56, 180, 224, 0.68)',
      borderInner: 'rgba(84, 128, 162, 0.44)',
      islandColors: [0xe2f3fc, 0xcfe8f6, 0xb5dcf0, 0x9acae4],
      rimBorderColor: 0x84f2ff,
      slabEdgeTint: 0x6296bc,
      slabLipColor: 0x72b6d6,
      slabRockMid: 0x457396,
      slabRockDeep: 0x264866,
      coreLipColor: 0x82b8d4,
      spireColor: 0x3e6d90,
      crackTint: 0x7ee8ff,
      crackEmissive: 0x06b6d4,
      rimCalm: 0x38bdf8,
      rimActiveA: 0x22d3ee,
      rimActiveB: 0xe0faff,
      pebbleColors: [0xdaf2ff, 0x7dd3fc, 0x818cf8],
      roughness: 0.54,
      metalness: 0.08
    },
    bridge: {
      style: 'frost',
      curbColor: 0x76c4e8,
      postColor: 0xb6e6fa,
      beamColor: 0x35698c,
      pierColor: 0x336385,
      lanternColor: 0xcffafe,
      lanternEmissive: 0x22d3ee,
      roughness: 0.32,
      metalness: 0.14,
      transparent: true,
      opacity: 0.94
    },
    pillar: {
      style: 'ice_crystal',
      plinth: 0x6ca8cc,
      shaft: 0x9ee8ff,
      violetCrystal: 0xa79cf8,
      trim: 0x5ef2ff,
      trimEmissive: 0x22d3ee,
      trimEmissiveIntensity: 0.85,
      cap: 0xe6fbff,
      rockRoot: 0x3c6988,
      roughness: 0.22,
      metalness: 0.16,
      footprintCalm: 0x3894c8,
      footprintCrack: 0x22d3ee
    },
    wall: {
      style: 'ice_crystal',
      plinth: 0x68a2c6,
      body: 0x9be6ff,
      violetCrystal: 0xa596f6,
      trim: 0x5ef2ff,
      trimEmissive: 0x22d3ee,
      trimEmissiveIntensity: 0.85,
      cap: 0xe8fbff,
      lanternColor: 0x99f6e4,
      lanternEmissive: 0x22d3ee,
      rockRoot: 0x3a6684,
      roughness: 0.24,
      metalness: 0.16,
      footprintCalm: 0x3894c8,
      footprintCrack: 0x22d3ee
    },
    atmosphere: {
      auroraRibbons: true,
      particles: { type: 'snow', count: 64, colors: [0xffffff, 0xd8f8ff, 0xa5f3fc], size: 0.11 }
    },
    fx: {
      debris: [0xdcf7ff, 0x67e8f9, 0xa78bfa, 0x4b7490],
      dust: [0xe8fbff, 0xbceefc]
    }
  },

  sun_colosseum: {
    key: 'sun_colosseum',
    name: '烈阳残坛',
    biome: 'sun_colosseum',
    shaderMode: 4,
    exposure: 1.08,
    stageCssBg: 'linear-gradient(180deg, #2b5c9e 0%, #8e8eb4 42%, #f0b070 100%)',
    sky: {
      stops: ['#245294', '#6d84b0', '#e6a066', '#f4c482'],
      sunGlow: { x: 0.18, y: 0.44, r: 0.48, color: 'rgba(255, 224, 152, 0.72)' },
      horizonMist: 'rgba(244, 186, 122, 0.44)'
    },
    fog: { color: 0xd99e6c, near: 46, far: 145 },
    lights: {
      hemiSky: 0xfff3db,
      hemiGround: 0xb86f3e,
      hemiIntensity: 1.18,
      sunColor: 0xffdf9e,
      sunIntensity: 2.08,
      sunPos: [-26, 22, 14], // Lower dramatic late-afternoon golden-hour angle for long crisp shadows
      rimColor: 0xfbbf24,
      rimIntensity: 0.56,
      rimPos: [20, 12, -16],
      pitLightColor: 0xf59e0b,
      pitLightIntensity: 2.8,
      pitLightDistance: 12.0
    },
    hazard: {
      fogColor: 0x8f4e28,
      pitRimColor: 0xfcc352,
      pitRimEmissive: 0xd97706,
      contactColor: 0xf7b955,
      contactAdditive: true,
      contactOpacity: 0.52
    },
    floor: {
      style: 'sun_colosseum',
      stops: ['#e6c78f', '#dab476', '#cca060', '#bc8d4e'],
      ringStroke: 'rgba(156, 84, 36, 0.28)',
      spokeStroke: 'rgba(148, 84, 42, 0.22)',
      emblemStroke: 'rgba(186, 78, 34, 0.72)',
      emblemSoft: 'rgba(218, 138, 52, 0.40)',
      borderOuter: 'rgba(184, 84, 38, 0.70)',
      borderInner: 'rgba(128, 76, 40, 0.48)',
      islandColors: [0xe6c78f, 0xd9b374, 0xca9d5e, 0xba8b4c],
      rimBorderColor: 0xf9db9c,
      slabEdgeTint: 0xa66a38,
      slabLipColor: 0xad7846,
      slabRockMid: 0x8c5b32,
      slabRockDeep: 0x5c381e,
      coreLipColor: 0xbc8850,
      spireColor: 0x84542e,
      crackTint: 0xf6a456,
      crackEmissive: 0xc8551a,
      rimCalm: 0xf59e0b,
      rimActiveA: 0xe65c1e,
      rimActiveB: 0xfef08a,
      pebbleColors: [0xe0bc80, 0xc26e3c, 0x9c5a2e],
      roughness: 0.86,
      metalness: 0.05
    },
    bridge: {
      style: 'sandstone',
      curbColor: 0xbe864a,
      postColor: 0xd4a062,
      beamColor: 0x8a5b30,
      pierColor: 0x84552e,
      lanternColor: 0xffefad,
      lanternEmissive: 0xf59e0b,
      roughness: 0.84,
      metalness: 0.06
    },
    pillar: {
      style: 'sandstone_obelisk',
      plinth: 0xb88e5c,
      shaft: 0xe3c086,
      trim: 0xc25e2e,
      trimEmissive: 0x5c220a,
      trimEmissiveIntensity: 0.18,
      cap: 0xf0d5a0,
      obeliskTip: 0xeab338,
      rockRoot: 0x7e5430,
      roughness: 0.84,
      metalness: 0.08,
      footprintCalm: 0x965e32,
      footprintCrack: 0xd9601e
    },
    wall: {
      style: 'sandstone_ruin',
      plinth: 0xb48a58,
      body: 0xe4c288,
      strataBand: 0xb05c32,
      trim: 0xc46030,
      trimEmissive: 0x58200a,
      trimEmissiveIntensity: 0.16,
      cap: 0xf1d6a4,
      lanternColor: 0xffeaa2,
      lanternEmissive: 0xf59e0b,
      rockRoot: 0x7a502e,
      roughness: 0.85,
      metalness: 0.06,
      footprintCalm: 0x965e32,
      footprintCrack: 0xd9601e
    },
    atmosphere: {
      particles: { type: 'wisps', count: 40, colors: [0xf6d89c, 0xe8b874, 0xd49654], size: 0.22 }
    },
    fx: {
      debris: [0xe0bc80, 0xc25c30, 0xb08454, 0x845834],
      dust: [0xf2d8ae, 0xdeb47c]
    }
  },

  astral_well: {
    key: 'astral_well',
    name: '星渊祭坛',
    biome: 'astral_well',
    shaderMode: 5,
    exposure: 1.12,
    stageCssBg: 'linear-gradient(180deg, #0d102b 0%, #232054 52%, #4a3578 100%)',
    sky: {
      stops: ['#0a0d26', '#1c1b4a', '#352a6c', '#563f88'],
      stars: true,
      horizonMist: 'rgba(128, 92, 206, 0.28)'
    },
    fog: { color: 0x2a2458, near: 48, far: 150 },
    lights: {
      hemiSky: 0xdfe8ff,
      hemiGround: 0x58468f,
      hemiIntensity: 1.24,
      sunColor: 0xe6ecff,
      sunIntensity: 1.82,
      sunPos: [-18, 32, 16],
      rimColor: 0xf5c84c,
      rimIntensity: 0.76,
      rimPos: [20, 14, -18],
      pitLightColor: 0xb784ff,
      pitLightIntensity: 3.4,
      pitLightDistance: 13.0
    },
    hazard: {
      fogColor: 0x1a173d,
      pitRimColor: 0xf5ca5c,
      pitRimEmissive: 0xd99a1e,
      contactColor: 0xc084fc,
      contactAdditive: true,
      contactOpacity: 0.62
    },
    floor: {
      style: 'astral_well',
      stops: ['#3d436b', '#353a60', '#2d3255', '#252a4a'],
      ringStroke: 'rgba(244, 202, 92, 0.36)',
      spokeStroke: 'rgba(218, 184, 108, 0.28)',
      emblemStroke: 'rgba(250, 212, 96, 0.84)',
      emblemSoft: 'rgba(182, 152, 255, 0.44)',
      borderOuter: 'rgba(244, 198, 82, 0.78)',
      borderInner: 'rgba(138, 128, 212, 0.50)',
      islandColors: [0x3f456e, 0x363b62, 0x2e3356, 0x262b4b],
      rimBorderColor: 0xf4c85a,
      slabEdgeTint: 0x5c528c,
      slabLipColor: 0x2f3158,
      slabRockMid: 0x222346,
      slabRockDeep: 0x151632,
      coreLipColor: 0x4b4e7a,
      spireColor: 0x202242,
      crackTint: 0xfde08a,
      crackEmissive: 0xeab308,
      rimCalm: 0xc084fc,
      rimActiveA: 0xf59e0b,
      rimActiveB: 0xfef08a,
      pebbleColors: [0x454c78, 0xeab308, 0xa855f7],
      roughness: 0.68,
      metalness: 0.16
    },
    bridge: {
      style: 'astral',
      curbColor: 0x393c66,
      postColor: 0xd4a644,
      beamColor: 0x1a1c38,
      pierColor: 0x1b1d3c,
      lanternColor: 0xfef08a,
      lanternEmissive: 0xc084fc,
      roughness: 0.54,
      metalness: 0.24,
      transparent: false,
      opacity: 1.0
    },
    pillar: {
      style: 'astral_monolith',
      plinth: 0x232544,
      shaft: 0x2d3054,
      trim: 0xdca83c,
      trimEmissive: 0x9a6b12,
      trimEmissiveIntensity: 0.55,
      cap: 0x3f4270,
      runeColor: 0xfef08a,
      runeEmissive: 0xc084fc,
      rockRoot: 0x1c1d3a,
      roughness: 0.46,
      metalness: 0.42,
      footprintCalm: 0xc49c44,
      footprintCrack: 0xfacc15
    },
    wall: {
      style: 'astral_monolith',
      plinth: 0x222442,
      body: 0x2c2f52,
      trim: 0xdca83c,
      trimEmissive: 0x9a6b12,
      trimEmissiveIntensity: 0.58,
      cap: 0x3e416e,
      lanternColor: 0xfef08a,
      lanternEmissive: 0xc084fc,
      rockRoot: 0x1b1c38,
      roughness: 0.46,
      metalness: 0.42,
      footprintCalm: 0xc49c44,
      footprintCrack: 0xfacc15
    },
    atmosphere: {
      astrolabeRing: true,
      particles: { type: 'stars', count: 64, colors: [0xfef08a, 0xe0e7ff, 0xc4b5fd, 0xf0abfc], size: 0.13 }
    },
    fx: {
      debris: [0x454c78, 0xf0be42, 0xa855f7, 0x282c50],
      dust: [0xa5b4fc, 0xfde68a]
    }
  }
};

// ---------------------------------------------------------------------------
// chain-0.3 map pack: cel-shaded "toon" biomes with ink outlines (8 maps).
// Each spec is expanded by makeToonTheme() into the full theme shape the
// pillar / wall / effects code already reads, plus a `toon` block used by
// buildToonWorld(), buildToonSkyTexture() and the outline pass.
// ---------------------------------------------------------------------------

const TOON_SPECS = {
  toon_grass: {
    name: '草原小村',
    sky: ['#4fa8ee', '#a4daf8', '#e6f4fb'], cloud: '#ffffff', cloudShade: '#d6ecfb',
    hazard: { kind: 'water', y: -0.75, c0: '#2b8fc4', c1: '#55b6df', foam: '#f4fbff', flow: 0.035, scale: 0.09 },
    ground: '#79bf4c', groundAlt: '#5fa63b', pattern: 'grass', patternInk: '#4c8f2e', tile: 3.0,
    rim: '#a7dd6b', side: ['#9a7448', '#6b4c2c'],
    deck: '#c79a5f', deckLine: '#8f6538', rail: '#7a5432',
    pillar: { shape: 'rock', base: '#8f8a80', shaft: '#a8a296', stripe: '#7f9b5a', cap: '#c2bcae' },
    wall: { shape: 'stone', body: '#a8a296', cap: '#8f8a80', stripe: '#7f9b5a' },
    pitRim: '#6b4c2c', crack: '#ffb347', crackCore: '#fff3c4',
    particles: { type: 'pollen', colors: ['#fff6a8', '#ffffff', '#ffd1e8'] },
    ink: '#1f2a14', sun: '#fff6e0', hemiSky: '#eaf6ff', hemiGround: '#6f9a4a',
    env: { seed: 11, basin: false, liquidInPits: true, liquidY: -0.4,
      ground: '#7cc552', groundLight: '#9ad866', groundDark: '#5fae45', paths: true, path: '#d2ae76', pathEdge: '#a88454', pathLight: '#e8cc98',
      style: 'grass', ticks: 2600, tickDark: '#4f9a3a', tickLight: '#b4e07a', flowers: 420, flowerCols: ['#ffffff', '#ffe36e', '#ff9ec0'],
      rim: '#b4e47a', pitRim: '#5a7a3a', cliff: { lip: '#8fcf5a', soil: '#9a6e46', rockA: '#d9b48a', rockB: '#c49a74', rockC: '#a8826a', deep: '#6f6a8e' },
      trees: { trunk: '#7a5a3a', leaf: '#4fa64a', leafLight: '#8fd46a', pine: '#3f7d4a', snowcap: false, cactus: '#5f9a46' }, rockColor: '#a9a39a', houses: { wall: '#f2e6d0', roof: '#e0563f', roof2: '#4a7fd0' },
      tuft: '#4f9a3a', tuftLight: '#8fd46a', pebble: '#a9a39a', detailCount: 240,
      bgIslands: 6, bgGround: '#7cc552', bgProps: ['tree', 'tree', 'house', 'pine', 'rock'], bankProps: ['tree'], clouds: 24 }
  },
  toon_wetland: {
    name: '湖心群岛',
    sky: ['#4ca4ea', '#a6dcf8', '#eaf6fb'], cloud: '#ffffff', cloudShade: '#d4eef4',
    hazard: { kind: 'water', y: -0.7, c0: '#2f8a86', c1: '#4fae9e', foam: '#e8fff6', flow: 0.02, scale: 0.08 },
    ground: '#6dc24b', groundAlt: '#5aae3d', pattern: 'veins', patternInk: '#3f8f2c', tile: 4.0,
    rim: '#b2ec73', side: ['#4b9b36', '#2c6a28'],
    deck: '#c79a5f', deckLine: '#8f6538', rail: '#7a4a2a',
    pillar: { shape: 'reeds', base: '#4b9b36', shaft: '#7fbf4a', stripe: '#a9d66a', cap: '#7a4a2a' },
    wall: { shape: 'stone', body: '#86c94f', cap: '#4b9b36', stripe: '#e8f5a0' },
    pitRim: '#2c6a28', crack: '#2f8fa3', crackCore: '#e6fff2',
    particles: { type: 'fireflies', colors: ['#fff59a', '#ff9ecb', '#ffffff'] },
    ink: '#13352a', sun: '#fffbe8', hemiSky: '#f0fbff', hemiGround: '#4f9a86',
    env: { seed: 23, basin: true, liquidInPits: true, liquidY: -0.4,
      ground: '#6fc24c', groundLight: '#94d866', groundDark: '#55a83c', paths: false, path: '#c9a46a', pathEdge: '#a88454', pathLight: '#e8cc98',
      style: 'veins', ticks: 900, tickDark: '#3f8f2c', tickLight: '#a8e07a', flowers: 160, flowerCols: ['#ff9ec0', '#ffffff', '#ffd1e6'],
      rim: '#b2ec73', pitRim: '#3f7a30', cliff: { lip: '#7cc552', soil: '#8a6a44', rockA: '#b8a07a', rockB: '#9a8466', rockC: '#7e6e5c', deep: '#5e6a86' },
      trees: { trunk: '#7a5a3a', leaf: '#4fa64a', leafLight: '#8fd46a', pine: '#3f7d4a', snowcap: false, cactus: '#5f9a46' }, rockColor: '#9aa098', houses: { wall: '#f2e6d0', roof: '#e0563f', roof2: '#4a7fd0' },
      tuft: '#3f8f2c', tuftLight: '#8fd46a', pebble: '#9aa098', detailCount: 120,
      bgIslands: 6, bgGround: '#7cc552', bgProps: ['tree', 'tree', 'house', 'rock'], bankProps: ['tree', 'tree', 'rock', 'mushroom'], clouds: 22 }
  },
  toon_snow: {
    name: '雪山索桥',
    sky: ['#6fa9dc', '#cfe6f7', '#f2f8fd'], cloud: '#ffffff', cloudShade: '#c4d4ec',
    hazard: { kind: 'clouds', y: -5.0, c0: '#8fb0dc', c1: '#c6d8f0', foam: '#ffffff', flow: 0.012, scale: 0.05 },
    ground: '#f4f8ff', groundAlt: '#c9d6e6', pattern: 'snow', patternInk: '#9fb0c4', tile: 3.6,
    rim: '#ffffff', side: ['#7d8794', '#525b66'],
    deck: '#b98b5b', deckLine: '#7f5733', rail: '#8a6038',
    pillar: { shape: 'pine', base: '#6b4a2b', shaft: '#2f6f4a', stripe: '#ffffff', cap: '#2f6f4a' },
    wall: { shape: 'stone', body: '#9aa4b0', cap: '#ffffff', stripe: '#7d8794' },
    pitRim: '#525b66', crack: '#7fb4ff', crackCore: '#ffffff',
    particles: { type: 'snow', colors: ['#ffffff', '#eef6ff'] },
    ink: '#1a2433', sun: '#ffffff', hemiSky: '#f2f7ff', hemiGround: '#9fb0c4',
    env: { seed: 37, basin: false, liquidInPits: true, liquidY: -0.4,
      ground: '#eef6fd', groundLight: '#ffffff', groundDark: '#cfe2f2', paths: false, path: '#a8d4ee', pathEdge: '#86bde2', pathLight: '#d8eefa',
      style: 'stream', ticks: 400, tickDark: '#b8d2e6', tickLight: '#ffffff', flowers: 0, flowerCols: ['#ffffff'],
      rim: '#ffffff', pitRim: '#86bde2', cliff: { lip: '#f4faff', soil: '#9cc8e6', rockA: '#c6e4f4', rockB: '#93c7e8', rockC: '#62a2d8', deep: '#3e5cae' },
      trees: { trunk: '#6a5a50', leaf: '#3f7d6a', leafLight: '#ffffff', pine: '#2e6f7a', snowcap: true, cactus: '#5f9a46' },
      rockColor: '#c6d6e4', houses: { wall: '#f4ece0', roof: '#c8534a', roof2: '#4a6fb0' },
      tuft: '#c9a05a', tuftLight: '#f6e3ac', pebble: '#b8cce0', detailCount: 90,
      bgIslands: 6, bgGround: '#f4faff', bgProps: ['pine', 'pine', 'pine', 'rock'], bankProps: ['pine'], clouds: 26 }
  },
  toon_ice: {
    name: '冰湖破洞',
    sky: ['#6fa9dc', '#cfe6f7', '#f2f8fd'], cloud: '#ffffff', cloudShade: '#d7e7f4',
    hazard: { kind: 'ice', y: -0.6, c0: '#0f4a74', c1: '#1d6898', foam: '#e8f8ff', flow: 0.01, scale: 0.12 },
    ground: '#dff2ff', groundAlt: '#bfe2f7', pattern: 'ice', patternInk: '#8cc3e6', tile: 4.6,
    rim: '#ffffff', side: ['#9ccbe8', '#5f9cc4'],
    deck: '#c4d9e6', deckLine: '#8fb1c6', rail: '#8fb1c6',
    pillar: { shape: 'ice', base: '#9ccbe8', shaft: '#c8ecff', stripe: '#ffffff', cap: '#e9f8ff' },
    wall: { shape: 'ice', body: '#c8ecff', cap: '#ffffff', stripe: '#9ccbe8' },
    pitRim: '#5f9cc4', crack: '#7fd0ff', crackCore: '#ffffff',
    particles: { type: 'snow', colors: ['#ffffff', '#e2f4ff'] },
    ink: '#0d2236', sun: '#ffffff', hemiSky: '#f4fbff', hemiGround: '#7fb2d6',
    env: { seed: 41, basin: false, liquidInPits: true, liquidY: -0.4,
      ground: '#e2eef8', groundLight: '#f6fbff', groundDark: '#c6dcee', paths: false, path: '#96d0ee', pathEdge: '#76b2da', pathLight: '#c8ecfa',
      style: 'stream', ticks: 300, tickDark: '#9ec0da', tickLight: '#ffffff', flowers: 0, flowerCols: ['#ffffff'],
      rim: '#ffffff', pitRim: '#5f9cc4', cliff: { lip: '#eef6fd', soil: '#9cc8e6', rockA: '#c6e4f4', rockB: '#93c7e8', rockC: '#62a2d8', deep: '#3e5cae' },
      trees: { trunk: '#6a5a50', leaf: '#3f7d6a', leafLight: '#ffffff', pine: '#2e6f7a', snowcap: true, cactus: '#5f9a46' },
      rockColor: '#c6d6e4', houses: { wall: '#f4ece0', roof: '#c8534a', roof2: '#4a6fb0' },
      tuft: '#c9a05a', tuftLight: '#f6e3ac', pebble: '#b8cce0', detailCount: 80,
      bgIslands: 6, bgGround: '#f4faff', bgProps: ['pine', 'pine', 'rock'], bankProps: ['pine'], clouds: 26 }
  },
  toon_desert: {
    name: '沙漠遗迹',
    sky: ['#58aeea', '#a8d8f5', '#f0f8fc'], cloud: '#fff4e2', cloudShade: '#ffd9b0',
    hazard: { kind: 'quicksand', y: -0.7, c0: '#c08850', c1: '#d9a868', foam: '#9c6a36', flow: 0.008, scale: 0.07 },
    ground: '#ecc983', groundAlt: '#dfb46a', pattern: 'dunes', patternInk: '#c99a52', tile: 3.4,
    rim: '#f7dca0', side: ['#c98a4e', '#9a5f30'],
    deck: '#c79a5f', deckLine: '#8f6538', rail: '#8f6538',
    pillar: { shape: 'cactus', base: '#dfb46a', shaft: '#5f9a46', stripe: '#7fbf5a', cap: '#ff7aa2' },
    wall: { shape: 'stone', body: '#d49a5c', cap: '#b97a40', stripe: '#e8b878' },
    pitRim: '#9a5f30', crack: '#ff8a3d', crackCore: '#fff0b0',
    particles: { type: 'dust', colors: ['#f2d29a', '#e8c080'] },
    ink: '#3a2412', sun: '#fff0d0', hemiSky: '#fff2dc', hemiGround: '#c98a4e',
    env: { seed: 53, basin: false, liquidInPits: true, liquidY: -0.4,
      ground: '#e9c88e', groundLight: '#f4dcac', groundDark: '#d6aa6c', paths: true, path: '#f6e2b8', pathEdge: '#d9b07a', pathLight: '#fff0d0',
      style: 'contours', ticks: 500, tickDark: '#c8955a', tickLight: '#fbe6bc', flowers: 0, flowerCols: ['#ffffff'],
      rim: '#f6deb0', pitRim: '#b07a46', cliff: { lip: '#f2d6a2', soil: '#d4985c', rockA: '#e0a46a', rockB: '#c98652', rockC: '#a86a46', deep: '#7a5a7a' },
      trees: { trunk: '#8a6a4a', leaf: '#5fa64a', leafLight: '#9ad46a', pine: '#5a7a4a', snowcap: false, cactus: '#5f9a46' },
      rockColor: '#c98652', houses: { wall: '#f2dcb8', roof: '#d0703f', roof2: '#e0a050' },
      tuft: '#a89a4a', tuftLight: '#d8cc7a', pebble: '#c98652', detailCount: 110,
      bgIslands: 6, bgGround: '#e9c88e', bgProps: ['cactus', 'palm', 'rock', 'cactus'], bankProps: ['cactus'], clouds: 20 }
  },
  toon_forest: {
    name: '林间古迹',
    sky: ['#4fa8ee', '#a4daf8', '#e6f4fb'], cloud: '#ffffff', cloudShade: '#d6eee2',
    hazard: { kind: 'swamp', y: -0.7, c0: '#3a4a22', c1: '#55692c', foam: '#93ab4a', flow: 0.006, scale: 0.08 },
    ground: '#6aa646', groundAlt: '#578f39', pattern: 'moss', patternInk: '#3f7a2c', tile: 3.0,
    rim: '#8fcf5a', side: ['#7a5a36', '#4f3820'],
    deck: '#a8763e', deckLine: '#6e4a22', rail: '#6e4a22',
    pillar: { shape: 'tree', base: '#5a3c22', shaft: '#7a5232', stripe: '#5f8f3a', cap: '#3f8f3a' },
    wall: { shape: 'stone', body: '#8a8478', cap: '#5f8f3a', stripe: '#6e6a60' },
    pitRim: '#4f3820', crack: '#ffb347', crackCore: '#fff3c4',
    particles: { type: 'leaves', colors: ['#9bd45a', '#e0c04a', '#c98a3a'] },
    ink: '#16220f', sun: '#fff4d8', hemiSky: '#eaf6ea', hemiGround: '#4f6a2c',
    env: { seed: 67, basin: false, liquidInPits: true, liquidY: -0.4,
      ground: '#5fae45', groundLight: '#7cc552', groundDark: '#468f38', paths: true, path: '#b8936a', pathEdge: '#8f6e4a', pathLight: '#d2ae86',
      style: 'grass', ticks: 3000, tickDark: '#3f7f30', tickLight: '#94d266', flowers: 140, flowerCols: ['#ffffff', '#ffd46e', '#e0563f'],
      rim: '#8fcf5a', pitRim: '#4a6a32', cliff: { lip: '#8fcf5a', soil: '#9a6e46', rockA: '#d9b48a', rockB: '#c49a74', rockC: '#a8826a', deep: '#6f6a8e' },
      trees: { trunk: '#6e4e32', leaf: '#3e9a58', leafLight: '#6cc060', pine: '#2f6f4a', snowcap: false, cactus: '#5f9a46' },
      rockColor: '#9a9488', houses: { wall: '#f2e6d0', roof: '#e0563f', roof2: '#4a7fd0' },
      tuft: '#3f7f30', tuftLight: '#8fd46a', pebble: '#9a9488', detailCount: 260,
      bgIslands: 7, bgGround: '#5fae45', bgProps: ['tree', 'tree', 'pine', 'mushroom', 'tree'], bankProps: ['tree'], clouds: 22 }
  },
  toon_volcano: {
    name: '火山熔坑',
    sky: ['#e0909a', '#ffd2b8', '#fff0e6'], cloud: '#fbeae6', cloudShade: '#c8a0b4',
    hazard: { kind: 'lava', y: -0.7, c0: '#ff6a14', c1: '#7a1e0a', foam: '#ffd25a', flow: 0.018, scale: 0.09 },
    ground: '#4a4242', groundAlt: '#3a3333', pattern: 'basalt', patternInk: '#ff7a2a', tile: 3.2,
    rim: '#ff8a2a', side: ['#3a3030', '#1f1818'],
    deck: '#3a3030', deckLine: '#ff7a2a', rail: '#2a2222',
    pillar: { shape: 'basalt', base: '#2a2222', shaft: '#3e3838', stripe: '#ff6a14', cap: '#4e4646', glow: true },
    wall: { shape: 'basalt', body: '#3e3838', cap: '#4e4646', stripe: '#ff6a14', glow: true },
    pitRim: '#ff8a2a', crack: '#ff6a14', crackCore: '#ffe08a',
    particles: { type: 'embers', colors: ['#ff7a1a', '#ffb347', '#ffe07a'] },
    ink: '#0c0606', sun: '#ffd0a8', hemiSky: '#ffb08a', hemiGround: '#b06a5a',
    env: { seed: 79, basin: false, liquidInPits: true, liquidY: -0.45,
      ground: '#9c908c', groundLight: '#c2b6ac', groundDark: '#74686c', paths: false, path: '#aa9c92', pathEdge: '#8c7e78', pathLight: '#c2b4a8',
      style: 'cracks', glowCracks: true, crack: '#ff8a2a', ticks: 600, tickDark: '#5c4e54', tickLight: '#b8a498', flowers: 60, flowerCols: ['#ffc24a', '#ff8a3a'],
      rim: '#a8988e', pitRim: '#ff8a2a', cliff: { lip: '#7a6a6e', soil: '#5e4a4e', rockA: '#8e7a7c', rockB: '#6e5e68', rockC: '#58506a', deep: '#3a3868' },
      trees: { trunk: '#3e3440', leaf: '#c8503a', leafLight: '#e8784a', pine: '#4a4a5a', snowcap: false, cactus: '#5f9a46', rock: '#5e4e56' },
      rockColor: '#5e5468', houses: { wall: '#8a7a78', roof: '#4a3a3e', roof2: '#6a5a5e' },
      tuft: '#c0603e', tuftLight: '#ffc05a', pebble: '#4a4458', detailCount: 120,
      bgIslands: 6, bgGround: '#84746f', bgProps: ['volcano', 'rock', 'tree', 'rock'], bankProps: ['rock'], clouds: 20 }
  },
  toon_coast: {
    name: '海岸防波堤',
    sky: ['#4ca4ec', '#a6dcf8', '#eaf6fb'], cloud: '#ffffff', cloudShade: '#cdeeff',
    hazard: { kind: 'water', y: -0.75, c0: '#1b7fbf', c1: '#3aa6dc', foam: '#ffffff', flow: 0.03, scale: 0.08 },
    ground: '#f2d48c', groundAlt: '#e6c278', pattern: 'sand', patternInk: '#cfa65c', tile: 2.6,
    rim: '#fff3d0', side: ['#c9a25a', '#8f6c38'],
    deck: '#c99a62', deckLine: '#8f6538', rail: '#8f6538',
    pillar: { shape: 'rock', base: '#7c8794', shaft: '#9aa4b0', stripe: '#6f7f8e', cap: '#b4bcc6' },
    wall: { shape: 'breakwater', body: '#9aa4b0', cap: '#c4cbd3', stripe: '#7c8794' },
    pitRim: '#7c8794', crack: '#ff8f6b', crackCore: '#ffffff',
    particles: { type: 'spray', colors: ['#ffffff', '#d8f4ff'] },
    ink: '#0e293c', sun: '#ffffff', hemiSky: '#f2fbff', hemiGround: '#d8b878',
    env: { seed: 89, basin: true, liquidInPits: true, liquidY: -0.4,
      ground: '#f0dcac', groundLight: '#faeed0', groundDark: '#e2c890', paths: false, path: '#e6d0a0', pathEdge: '#d0b47e', pathLight: '#f6e6c4',
      style: 'contours', ticks: 500, tickDark: '#d6b67a', tickLight: '#fff6de', flowers: 90, flowerCols: ['#ffffff', '#ffd1dc', '#f6b06a'],
      rim: '#fff6de', pitRim: '#c8a878', cliff: { lip: '#f0deb0', soil: '#c8a478', rockA: '#f2dcb0', rockB: '#e0c09a', rockC: '#c8a08c', deep: '#6e74aa' },
      trees: { trunk: '#8a6a4a', leaf: '#3e9a58', leafLight: '#62b862', pine: '#2e8a6a', snowcap: false, cactus: '#5f9a46' },
      rockColor: '#9aa4b0', houses: { wall: '#f2e6d0', roof: '#e0563f', roof2: '#4a7fd0' },
      tuft: '#8aa05a', tuftLight: '#d8de8a', pebble: '#c8c0b4', detailCount: 120,
      bgIslands: 6, bgGround: '#f0dcac', bgProps: ['palm', 'house', 'palm', 'rock'], bankProps: ['palm', 'rock', 'palm', 'house'], clouds: 22 }
  }
};

function toonHex(css) {
  return parseInt(String(css).replace('#', ''), 16);
}

function makeToonTheme(key, s) {
  const hx = toonHex;
  return {
    key,
    name: s.name,
    biome: key,
    toon: s,
    diorama: Boolean(s.env),
    shaderMode: 0,
    exposure: 1.0,
    stageCssBg: `linear-gradient(180deg, ${s.sky[0]} 0%, ${s.sky[1]} 55%, ${s.sky[2]} 100%)`,
    sky: { stops: [s.sky[0], s.sky[1], s.sky[2], s.sky[2]] },
    fog: { color: hx(s.sky[2]), near: 60, far: 190 },
    lights: {
      hemiSky: hx(s.hemiSky),
      hemiGround: hx(s.hemiGround),
      hemiIntensity: s.env ? 1.35 : 1.05,
      sunColor: hx(s.sun),
      sunIntensity: s.env ? 2.6 : 2.1,
      sunPos: [-16, 30, 12],
      rimColor: hx(s.sun),
      rimIntensity: 0.0,
      rimPos: [18, 10, -18],
      pitLightColor: hx(s.crack),
      pitLightIntensity: 0,
      pitLightDistance: 1
    },
    hazard: {
      fogColor: hx(s.sky[2]),
      pitRimColor: hx(s.pitRim),
      pitRimEmissive: 0x000000,
      contactColor: hx(s.rim),
      contactAdditive: false,
      contactOpacity: 0.5
    },
    floor: {
      style: key,
      islandColors: [hx(s.ground), hx(s.groundAlt), hx(s.ground), hx(s.groundAlt)],
      rimBorderColor: hx(s.rim),
      crackTint: hx(s.crackCore),
      crackEmissive: hx(s.crack),
      rimActiveB: hx(s.crackCore),
      pebbleColors: [hx(s.side[0]), hx(s.ground), hx(s.side[1])],
      roughness: 0.9,
      metalness: 0.0
    },
    bridge: {
      style: 'toon',
      curbColor: hx(s.rail),
      postColor: hx(s.rail),
      beamColor: hx(s.side[1]),
      pierColor: hx(s.side[1]),
      lanternColor: hx(s.rim),
      lanternEmissive: 0x000000,
      roughness: 0.9,
      metalness: 0.0
    },
    pillar: {
      style: 'toon',
      plinth: hx(s.pillar.base),
      shaft: hx(s.pillar.shaft),
      trim: hx(s.pillar.stripe),
      trimEmissive: s.pillar.glow ? hx(s.pillar.stripe) : 0x000000,
      trimEmissiveIntensity: s.pillar.glow ? 0.9 : 0,
      cap: hx(s.pillar.cap),
      rockRoot: hx(s.side[1]),
      lanternColor: hx(s.pillar.cap),
      lanternEmissive: s.pillar.glow ? hx(s.pillar.cap) : 0x000000,
      roughness: 0.9,
      metalness: 0.0,
      footprintCalm: hx(s.side[0]),
      footprintCrack: hx(s.crack)
    },
    wall: {
      style: 'toon',
      plinth: hx(s.side[0]),
      body: hx(s.wall.body),
      trim: hx(s.wall.stripe),
      trimEmissive: s.wall.glow ? hx(s.wall.stripe) : 0x000000,
      trimEmissiveIntensity: s.wall.glow ? 0.9 : 0,
      cap: hx(s.wall.cap),
      lanternColor: hx(s.wall.cap),
      lanternEmissive: s.wall.glow ? hx(s.wall.cap) : 0x000000,
      rockRoot: hx(s.side[1]),
      roughness: 0.9,
      metalness: 0.0,
      footprintCalm: hx(s.side[0]),
      footprintCrack: hx(s.crack)
    },
    atmosphere: { particles: { type: s.particles.type, count: 0, colors: s.particles.colors.map(hx), size: 0.12 } },
    fx: {
      debris: [hx(s.side[0]), hx(s.ground), hx(s.groundAlt), hx(s.side[1])],
      dust: [hx(s.groundAlt), hx(s.side[0])]
    }
  };
}

for (const [key, spec] of Object.entries(TOON_SPECS)) {
  THEMES[key] = makeToonTheme(key, spec);
}
Object.assign(MAP_ID_TO_THEME, {
  meadow_village: 'toon_grass',
  lake_isles: 'toon_wetland',
  snow_peaks: 'toon_snow',
  frozen_lake: 'toon_ice',
  desert_ruins: 'toon_desert',
  forest_shrine: 'toon_forest',
  volcano_crater: 'toon_volcano',
  harbor_town: 'toon_coast'
});

function resolveTheme(meta, doc) {
  const rawTheme = String(meta?.theme || doc?.theme || '').trim();
  if (rawTheme && THEMES[rawTheme]) return THEMES[rawTheme];
  if (rawTheme && THEME_ALIASES[rawTheme] && THEMES[THEME_ALIASES[rawTheme]]) {
    return THEMES[THEME_ALIASES[rawTheme]];
  }
  const mapId = String(meta?.map || doc?.map || '').trim();
  const mapped = MAP_ID_TO_THEME[mapId];
  if (mapped && THEMES[mapped]) return THEMES[mapped];
  return THEMES.emerald_coast;
}

const $ = (id) => document.getElementById(id);
const query = new URLSearchParams(location.search);
const preferStill = matchMedia('(prefers-reduced-motion: reduce)').matches;

function clamp(v, lo, hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

function lerp(a, b, t) {
  return a + (b - a) * t;
}

function shortestAngleDiff(from, to) {
  let d = (to - from) % (Math.PI * 2);
  if (d > Math.PI) d -= Math.PI * 2;
  if (d < -Math.PI) d += Math.PI * 2;
  return d;
}

function hash01(seed) {
  let x = (seed | 0) ^ 0x9e3779b9;
  x = Math.imul(x ^ (x >>> 16), 0x85ebca6b);
  x = Math.imul(x ^ (x >>> 13), 0xc2b2ae35);
  x = (x ^ (x >>> 16)) >>> 0;
  return x / 4294967296;
}

function formatClock(sec) {
  const whole = Math.floor(Math.max(0, sec));
  const m = String(Math.floor(whole / 60)).padStart(2, '0');
  const s = String(whole % 60).padStart(2, '0');
  return `${m}:${s}`;
}

function tell(msg) {
  const el = $('message');
  el.textContent = msg;
  el.hidden = !msg;
}

// ---------------------------------------------------------------------------
// Replay normalization & purely tick-driven deterministic sampler
// ---------------------------------------------------------------------------

function normalizeReplay(doc) {
  if (!doc || typeof doc !== 'object') {
    throw new Error('回放文件格式无效：需要 JSON 对象。');
  }

  const rawFrames = Array.isArray(doc.FRAM)
    ? doc.FRAM
    : (Array.isArray(doc.frames) ? doc.frames : []);
  if (!rawFrames.length) {
    throw new Error('回放缺少 FRAM 帧数据。');
  }

  const frames = rawFrames
    .slice()
    .sort((a, b) => (a.tick ?? a.t ?? 0) - (b.tick ?? b.t ?? 0));

  const meta = doc.META || doc.meta || {};
  const rules = meta.rules || doc.rules || {};
  const tickHz = Number(
    rules.match?.tick_hz ?? meta.tick_hz ?? meta.tickRate ?? doc.tick_rate ?? 20
  ) || 20;
  const maxHp = Number(rules.player?.max_hp ?? 100) || 100;
  const maxStamina = Number(rules.player?.max_stamina ?? 100) || 100;
  const ballRadius = Number(rules.chain?.ball_radius ?? 0.80) || 0.80;
  const chainLength = Number(rules.chain?.length ?? 6.5) || 6.5;
  const shrinkStartTick = Number(rules.arena?.shrink_start_tick ?? 200) || 200;
  const initialRadius = Number(
    frames[0].arena_radius ?? rules.arena?.initial_radius ?? 11.5
  ) || 11.5;
  const minFrameRadius = frames.reduce(
    (acc, f) => Math.min(acc, Number(f.arena_radius ?? initialRadius)),
    initialRadius
  );
  const rawMinRadius = Number(rules.arena?.min_radius);
  const candidateMinR = Number.isFinite(rawMinRadius) && rawMinRadius > 0
    ? Math.min(rawMinRadius, minFrameRadius)
    : Math.min(5.5, minFrameRadius);
  const minRadius = clamp(candidateMinR, 0.25, initialRadius);
  let shrinkRate = Number(rules.arena?.shrink_rate_per_sec ?? 0);
  if (!Number.isFinite(shrinkRate) || shrinkRate <= 0) {
    let firstShrink = null;
    let lastShrink = null;
    for (let fi = 1; fi < frames.length; fi++) {
      const rPrev = Number(frames[fi - 1].arena_radius ?? initialRadius);
      const rCurr = Number(frames[fi].arena_radius ?? initialRadius);
      if (rCurr < rPrev - 1e-4) {
        if (!firstShrink) firstShrink = frames[fi - 1];
        lastShrink = frames[fi];
      }
    }
    if (firstShrink && lastShrink && lastShrink.tick > firstShrink.tick) {
      const dtSec = (lastShrink.tick - firstShrink.tick) / tickHz;
      const dR = Number(firstShrink.arena_radius ?? initialRadius) - Number(lastShrink.arena_radius ?? initialRadius);
      shrinkRate = dtSec > 0 && dR > 0 ? dR / dtSec : 0.35;
    } else {
      shrinkRate = 0.35;
    }
  }
  shrinkRate = Math.max(0.05, shrinkRate);
  let shrinkEndSec = Infinity;
  for (let fi = 1; fi < frames.length; fi++) {
    const rPrev = Number(frames[fi - 1].arena_radius ?? initialRadius);
    const rCurr = Number(frames[fi].arena_radius ?? initialRadius);
    if (rCurr <= minRadius + 1e-3 && rPrev > minRadius + 1e-3) {
      const frac = (rPrev - minRadius) / Math.max(1e-6, rPrev - rCurr);
      shrinkEndSec = lerp(frames[fi - 1].tick, frames[fi].tick, clamp(frac, 0, 1)) / tickHz;
      break;
    }
  }
  const rawPlatforms = Array.isArray(frames[0].platforms)
    ? frames[0].platforms
    : (Array.isArray(rules.arena?.platforms) ? rules.arena.platforms : []);
  const initialPlatforms = rawPlatforms.map((pf) => {
    const kind = pf.kind === 'rect' ? 'rect' : 'circle';
    const role = pf.role === 'bridge' ? 'bridge' : 'island';
    if (kind === 'rect') {
      const rawUx = Number(pf.ux ?? 1);
      const rawUy = Number(pf.uy ?? 0);
      const uLen = Math.hypot(rawUx, rawUy) || 1;
      return {
        kind,
        role,
        x: Number(pf.x ?? 0),
        y: Number(pf.y ?? 0),
        hx: Math.max(0.25, Number(pf.hx ?? 2)),
        hy: Math.max(0.25, Number(pf.hy ?? 1.2)),
        ux: rawUx / uLen,
        uy: rawUy / uLen
      };
    }
    return {
      kind,
      role,
      x: Number(pf.x ?? 0),
      y: Number(pf.y ?? 0),
      r: Math.max(0.5, Number(pf.r ?? 3))
    };
  });
  const rawPits = Array.isArray(frames[0].pits)
    ? frames[0].pits
    : (Array.isArray(meta.pits)
        ? meta.pits
        : (Array.isArray(doc.pits)
            ? doc.pits
            : (Array.isArray(rules.arena?.pits) ? rules.arena.pits : [])));
  const initialPits = rawPits.map((pit) => {
    const kind = pit.kind === 'rect' ? 'rect' : 'circle';
    if (kind === 'rect') {
      const rawUx = Number(pit.ux ?? 1);
      const rawUy = Number(pit.uy ?? 0);
      const uLen = Math.hypot(rawUx, rawUy) || 1;
      return {
        kind,
        x: Number(pit.x ?? 0),
        y: Number(pit.y ?? 0),
        hx: Math.max(0.25, Number(pit.hx ?? 1.5)),
        hy: Math.max(0.25, Number(pit.hy ?? 1.5)),
        ux: rawUx / uLen,
        uy: rawUy / uLen
      };
    }
    return {
      kind,
      x: Number(pit.x ?? 0),
      y: Number(pit.y ?? 0),
      r: Math.max(0.35, Number(pit.r ?? 2.0))
    };
  });
  const initialPillars = Array.isArray(frames[0].pillars)
    ? frames[0].pillars.map((p) => ({
        x: Number(p.x ?? 0),
        y: Number(p.y ?? 0),
        r: Math.max(0.25, Number(p.r ?? 1.15))
      }))
    : [];
  const initialWalls = Array.isArray(frames[0].walls)
    ? frames[0].walls.map((w) => ({
        x1: Number(w.x1 ?? 0),
        y1: Number(w.y1 ?? 0),
        x2: Number(w.x2 ?? 0),
        y2: Number(w.y2 ?? 0),
        r: Math.max(0.2, Number(w.r ?? 0.8))
      }))
    : [];

  const theme = resolveTheme(meta, doc);
  const rawMapName = String(meta.mapName || meta.map_name || doc.mapName || '').trim();
  const hasMapHint = Boolean(meta.map || meta.theme || doc.map || doc.theme);
  const mapName = rawMapName || (hasMapHint ? theme.name : '');

  const rawSeats = Array.isArray(meta.seats)
    ? meta.seats
    : (Array.isArray(doc.seats) ? doc.seats : []);

  const firstPlayers = Array.isArray(frames[0].players) ? frames[0].players : [];
  const seatCount = Math.max(rawSeats.length, firstPlayers.length);
  const seats = [];
  for (let i = 0; i < seatCount; i++) {
    const s = rawSeats[i] || {};
    const p0 = firstPlayers[i] || {};
    const label = String(s.label || s.name || s.entrant || `选手 ${i + 1}`);
    seats.push({
      seat: Number(s.seat ?? p0.seat ?? i),
      team: Number(s.team ?? p0.team ?? i),
      label,
      entrant: String(s.entrant || label),
      character: TEAM_PALETTE[i % TEAM_PALETTE.length].name
    });
  }

  const rawEvents = Array.isArray(doc.EVNT)
    ? doc.EVNT
    : (Array.isArray(doc.events) ? doc.events : []);
  const events = rawEvents
    .map((e) => (e && typeof e === 'object' && e.raw ? e.raw : e))
    .filter((e) => e && typeof e === 'object')
    .map((e) => ({
      tick: Number(e.tick ?? e.t ?? 0),
      type: String(e.type || ''),
      x: Number(e.x ?? 0),
      y: Number(e.y ?? 0),
      actor: e.actor !== undefined ? Number(e.actor) : -1,
      target: e.target !== undefined ? Number(e.target) : -1,
      value: Number(e.value ?? 0),
      cause: String(e.cause || '')
    }))
    .sort((a, b) => a.tick - b.tick);

  // Precompute deterministic elimination snapshot per seat for scrubbing & cliff tumbles
  const elimBySeat = new Array(seatCount).fill(null);
  for (let fi = 0; fi < frames.length; fi++) {
    const fr = frames[fi];
    const pls = fr.players || [];
    for (let i = 0; i < seatCount; i++) {
      const p = pls[i];
      if (!p || p.alive || elimBySeat[i]) continue;
      const prev = fi > 0 ? frames[fi - 1]?.players?.[i] : null;
      elimBySeat[i] = {
        tick: fr.tick,
        cause: p.cause || 'ball_ko',
        x: prev ? prev.x : p.x,
        y: prev ? prev.y : p.y,
        endX: p.x,
        endY: p.y,
        vx: p.vx ?? prev?.vx ?? 0,
        vy: p.vy ?? prev?.vy ?? 0,
        bx: p.bx ?? prev?.bx ?? p.x,
        by: p.by ?? prev?.by ?? p.y,
        bvx: p.bvx ?? prev?.bvx ?? 0,
        bvy: p.bvy ?? prev?.bvy ?? 0
      };
    }
  }
  for (const ev of events) {
    if (ev.type === 'ko' && ev.target >= 0 && ev.target < seatCount && elimBySeat[ev.target]) {
      elimBySeat[ev.target].tick = ev.tick;
      if (ev.cause) elimBySeat[ev.target].cause = ev.cause;
    }
  }

  // Precompute deterministic cumulative run phase per seat for smooth speed-scaled sprint animation
  const runPhaseBySeat = Array.from({ length: seatCount }, () => new Float64Array(frames.length));
  for (let fi = 1; fi < frames.length; fi++) {
    const dt = Math.max(0, (frames[fi].tick - frames[fi - 1].tick) / tickHz);
    const prevPls = frames[fi - 1].players || [];
    const curPls = frames[fi].players || [];
    for (let i = 0; i < seatCount; i++) {
      const pPrev = prevPls[i];
      const pCur = curPls[i];
      const spd = pPrev && pPrev.alive
        ? Math.hypot(Number(pPrev.vx ?? 0), Number(pPrev.vy ?? 0))
        : (pCur && pCur.alive ? Math.hypot(Number(pCur.vx ?? 0), Number(pCur.vy ?? 0)) : 0);
      const tempo = spd > 0.6 ? clamp(spd / 4.2, 0.75, 1.85) : 1.0;
      runPhaseBySeat[i][fi] = runPhaseBySeat[i][fi - 1] + dt * tempo;
    }
  }

  // Precompute recent hit tick per seat for hit animation
  const hitEventsByTarget = Array.from({ length: seatCount }, () => []);
  for (const ev of events) {
    if (
      (ev.type === 'ball_hit' || ev.type === 'wall_hit' || ev.type === 'extract_interrupt') &&
      ev.target >= 0 &&
      ev.target < seatCount
    ) {
      hitEventsByTarget[ev.target].push(ev.tick);
    }
  }

  const result = doc.RSLT || doc.result || meta.result || {};
  const minTick = frames[0].tick;
  const maxTick = Math.max(minTick, frames[frames.length - 1].tick);

  // Pre-scan exact collapse tick per initial wall for 100% deterministic forward/backward seeking
  const wallCollapseTicks = initialWalls.map((w) => {
    const midX = 0.5 * (w.x1 + w.x2);
    const midY = 0.5 * (w.y1 + w.y2);
    // First check explicit wall_collapse event near this midpoint
    for (const ev of events) {
      if (ev.type === 'wall_collapse' && Math.hypot(ev.x - midX, ev.y - midY) < 0.15) {
        return ev.tick;
      }
    }
    // Otherwise scan frames for the first frame where this wall disappears
    for (let fi = 1; fi < frames.length; fi++) {
      const wList = frames[fi].walls;
      if (!Array.isArray(wList)) continue;
      let stillThere = false;
      for (let k = 0; k < wList.length; k++) {
        const fw = wList[k];
        const fmx = 0.5 * (Number(fw.x1 ?? 0) + Number(fw.x2 ?? 0));
        const fmy = 0.5 * (Number(fw.y1 ?? 0) + Number(fw.y2 ?? 0));
        if (Math.hypot(fmx - midX, fmy - midY) < 0.1) {
          stillThere = true;
          break;
        }
      }
      if (!stillThere) return frames[fi].tick;
    }
    return -1;
  });

  function frameIndexAt(t) {
    let lo = 0;
    let hi = frames.length - 1;
    while (lo < hi) {
      const mid = (lo + hi + 1) >> 1;
      if (frames[mid].tick <= t) lo = mid;
      else hi = mid - 1;
    }
    return lo;
  }

  function lastHitBefore(seat, t) {
    const arr = hitEventsByTarget[seat];
    if (!arr || !arr.length) return -99999;
    let lo = 0;
    let hi = arr.length - 1;
    let best = -99999;
    while (lo <= hi) {
      const mid = (lo + hi) >> 1;
      if (arr[mid] <= t) {
        best = arr[mid];
        lo = mid + 1;
      } else {
        hi = mid - 1;
      }
    }
    return best;
  }

  function samplePlayerAt(idx, alpha, t, i) {
    const fA = frames[idx];
    const fB = frames[Math.min(idx + 1, frames.length - 1)];
    const pA = fA.players?.[i];
    const pB = fB.players?.[i] || pA;
    if (!pA) return null;

    const elim = elimBySeat[i];
    const isAlive = elim ? t < elim.tick - 1e-4 : Boolean(pA.alive);
    const useA = !pA.alive;
    const k = useA ? 0 : alpha;

    const embedRaw = alpha > 0.5 ? (pB.embed ?? pA.embed) : pA.embed;
    const embed = (embedRaw === 'ground' || embedRaw === 'pillar' || embedRaw === 'wall') ? embedRaw : 'air';
    const exA = Number(pA.extract ?? 0);
    const exB = Number(pB.extract ?? exA);
    let extract = 0;
    if (embed !== 'air') {
      extract = (pA.embed === pB.embed && exB >= exA)
        ? lerp(exA, exB, k)
        : (alpha > 0.5 ? exB : exA);
      extract = clamp(extract, 0, 1);
    }

    const sx = lerp(pA.x, pB.x, k);
    const sy = lerp(pA.y, pB.y, k);
    const sbx = lerp(pA.bx, pB.bx, k);
    const sby = lerp(pA.by, pB.by, k);
    const bzA = readBallZ(pA);
    const bzB = readBallZ(pB);
    const sbz = bzA !== null
      ? lerp(bzA, bzB !== null ? bzB : bzA, k)
      : (bzB !== null ? bzB : null);
    const nextIdx = Math.min(idx + 1, frames.length - 1);
    const runPhase = lerp(runPhaseBySeat[i][idx], runPhaseBySeat[i][nextIdx], k);

    const wA = Array.isArray(pA.wrap) && pA.wrap.length > 0 ? pA.wrap : null;
    const wB = Array.isArray(pB.wrap) && pB.wrap.length > 0 ? pB.wrap : null;
    let wrap = null;
    if (wA && wB && wA.length === wB.length) {
      let maxJump2 = 0;
      for (let j = 0; j < wA.length; j++) {
        const dx = wB[j][0] - wA[j][0];
        const dy = wB[j][1] - wA[j][1];
        const d2 = dx * dx + dy * dy;
        if (d2 > maxJump2) maxJump2 = d2;
      }
      if (maxJump2 < 6.25) {
        wrap = wA.map((ptA, j) => [lerp(ptA[0], wB[j][0], k), lerp(ptA[1], wB[j][1], k)]);
      } else {
        wrap = k < 0.5 ? wA : wB;
      }
    } else if (wA && !wB) {
      if (k < 0.98) {
        wrap = wA.map((ptA) => {
          const q = closestPointOnSegment2D(ptA[0], ptA[1], sx, sy, sbx, sby);
          return [lerp(ptA[0], q.x, k), lerp(ptA[1], q.z, k)];
        });
      }
    } else if (!wA && wB) {
      if (k > 0.02) {
        wrap = wB.map((ptB) => {
          const q = closestPointOnSegment2D(ptB[0], ptB[1], sx, sy, sbx, sby);
          return [lerp(q.x, ptB[0], k), lerp(q.z, ptB[1], k)];
        });
      }
    } else if (wA && wB) {
      wrap = k < 0.5 ? wA : wB;
    }

    return {
      seat: i,
      team: pA.team ?? i,
      alive: isAlive,
      x: sx,
      y: sy,
      vx: lerp(pA.vx, pB.vx, k),
      vy: lerp(pA.vy, pB.vy, k),
      bx: sbx,
      by: sby,
      bz: sbz,
      bvx: lerp(pA.bvx, pB.bvx, k),
      bvy: lerp(pA.bvy, pB.bvy, k),
      runPhase,
      wrap,
      hp: lerp(pA.hp, pB.hp, k),
      stamina: lerp(pA.stamina, pB.stamina, k),
      stance: lerp(pA.stance, pB.stance, k),
      slipping: alpha > 0.5 ? Boolean(pB.slipping) : Boolean(pA.slipping),
      whip: lerp(pA.whip ?? 0, pB.whip ?? 0, k),
      reel: lerp(pA.reel ?? 0, pB.reel ?? 0, k),
      embed,
      extract,
      kills: pA.alive && !pB.alive && alpha >= 1 ? (pB.kills ?? 0) : (alpha > 0.5 ? (pB.kills ?? pA.kills ?? 0) : (pA.kills ?? 0)),
      cause: !isAlive ? (elim?.cause || pB.cause || pA.cause || '') : '',
      elimTick: elim ? elim.tick : -1,
      elim,
      lastHitTick: lastHitBefore(i, t)
    };
  }

  function sampleBallPosAt(seatIdx, targetT) {
    const ct = clamp(targetT, minTick, maxTick);
    const idx = frameIndexAt(ct);
    const fA = frames[idx];
    const fB = frames[Math.min(idx + 1, frames.length - 1)];
    const alpha = fB.tick > fA.tick ? clamp((ct - fA.tick) / (fB.tick - fA.tick), 0, 1) : 0;
    const pA = fA.players?.[seatIdx];
    const pB = fB.players?.[seatIdx] || pA;
    if (!pA) return null;
    const k = !pA.alive ? 0 : alpha;
    const embedRaw = alpha > 0.5 ? (pB.embed ?? pA.embed) : pA.embed;
    const embed = (embedRaw === 'ground' || embedRaw === 'pillar' || embedRaw === 'wall') ? embedRaw : 'air';
    const bzA = readBallZ(pA);
    const bzB = readBallZ(pB);
    const sbz = bzA !== null
      ? lerp(bzA, bzB !== null ? bzB : bzA, k)
      : (bzB !== null ? bzB : null);
    return {
      x: lerp(pA.bx, pB.bx, k),
      y: lerp(pA.by, pB.by, k),
      bz: sbz,
      embed,
      alive: pA.alive
    };
  }

  function eventsInWindow(tStart, tEnd) {
    let lo = 0;
    let hi = events.length;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (events[mid].tick < tStart) lo = mid + 1;
      else hi = mid;
    }
    const out = [];
    for (let i = lo; i < events.length && events[i].tick <= tEnd; i++) {
      out.push(events[i]);
    }
    return out;
  }

  function sampleAt(tRaw) {
    const t = clamp(tRaw, minTick, maxTick);
    const idx = frameIndexAt(t);
    const fA = frames[idx];
    const fB = frames[Math.min(idx + 1, frames.length - 1)];
    const alpha = fB.tick > fA.tick ? clamp((t - fA.tick) / (fB.tick - fA.tick), 0, 1) : 0;

    const players = [];
    for (let i = 0; i < seatCount; i++) {
      players.push(samplePlayerAt(idx, alpha, t, i));
    }

    return {
      t,
      sec: t / tickHz,
      arenaRadius: lerp(fA.arena_radius ?? initialRadius, fB.arena_radius ?? initialRadius, alpha),
      pillars: fA.pillars || [],
      walls: fA.walls || [],
      players,
      scores: fA.scores || [],
      activeEffects: eventsInWindow(t - 0.75 * tickHz, t),
      recentFeed: eventsInWindow(t - 4.5 * tickHz, t)
    };
  }

  return {
    meta,
    rules,
    seats,
    frames,
    events,
    result,
    tickHz,
    minTick,
    maxTick,
    maxHp,
    maxStamina,
    ballRadius,
    chainLength,
    shrinkStartTick,
    initialRadius,
    minRadius,
    shrinkRate,
    shrinkEndSec,
    initialPlatforms,
    initialPits,
    initialPillars,
    initialWalls,
    wallCollapseTicks,
    theme,
    mapName,
    sampleAt,
    sampleBallPosAt
  };
}

// ---------------------------------------------------------------------------
function buildVictoryLaughFaceTexture(skinRGB = [252, 224, 206]) {
  const w = 512;
  const h = 256;
  const canvas = document.createElement('canvas');
  canvas.width = w;
  canvas.height = h;
  const ctx = canvas.getContext('2d');
  ctx.clearRect(0, 0, w, h);

  const [sr, sg, sb] = skinRGB;
  const luma = (0.299 * sr + 0.587 * sg + 0.114 * sb) / 255;

  // 1. Softly feathered face-tone masks covering static open eyes & neutral mouth seamlessly
  const paintFeatheredMask = (cx, cy, rx, ry, peakAlpha) => {
    ctx.save();
    ctx.translate(cx, cy);
    ctx.scale(1, ry / rx);
    const g = ctx.createRadialGradient(0, 0, rx * 0.52, 0, 0, rx);
    g.addColorStop(0.0, `rgba(${sr}, ${sg}, ${sb}, ${peakAlpha})`);
    g.addColorStop(0.76, `rgba(${sr}, ${sg}, ${sb}, ${(peakAlpha * 0.96).toFixed(2)})`);
    g.addColorStop(1.0, `rgba(${sr}, ${sg}, ${sb}, 0)`);
    ctx.fillStyle = g;
    ctx.beginPath();
    ctx.arc(0, 0, rx, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();
  };
  paintFeatheredMask(150, 114, 86, 72, 1.0);
  paintFeatheredMask(362, 114, 86, 72, 1.0);
  paintFeatheredMask(256, 174, 68, 42, 0.98);

  // 2. Soft rosy anime cheek blushes + cute diagonal blush marks
  const paintCheek = (cx, cy) => {
    ctx.save();
    ctx.translate(cx, cy);
    ctx.scale(1, 0.58);
    const g = ctx.createRadialGradient(0, 0, 6, 0, 0, 50);
    g.addColorStop(0.0, 'rgba(255, 114, 146, 0.72)');
    g.addColorStop(0.55, 'rgba(255, 128, 156, 0.42)');
    g.addColorStop(1.0, 'rgba(255, 128, 156, 0.0)');
    ctx.fillStyle = g;
    ctx.beginPath();
    ctx.arc(0, 0, 50, 0, Math.PI * 2);
    ctx.fill();
    ctx.restore();

    ctx.save();
    ctx.strokeStyle = 'rgba(255, 92, 132, 0.62)';
    ctx.lineWidth = 4.2;
    ctx.lineCap = 'round';
    for (let k = -1; k <= 1; k++) {
      const ox = cx + k * 15;
      ctx.beginPath();
      ctx.moveTo(ox - 5, cy + 9);
      ctx.lineTo(ox + 6, cy - 8);
      ctx.stroke();
    }
    ctx.restore();
  };
  paintCheek(108, 148);
  paintCheek(404, 148);

  // 3. Adorable high-curved joyful closed-eye laugh arcs (⌒   ⌒ / （）squint)
  const mainInk = luma < 0.34 ? '#fff7ed' : '#351916';
  const rimInk = luma < 0.34 ? 'rgba(32, 14, 24, 0.85)' : 'rgba(255, 248, 240, 0.72)';

  const paintHappyEye = (cx, cy, side) => {
    ctx.save();
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';

    const drawArcPath = () => {
      ctx.beginPath();
      ctx.moveTo(cx - 48, cy + 20);
      ctx.quadraticCurveTo(cx, cy - 46, cx + 48, cy + 20);
    };

    // Subtle halo outline so arcs stay crystal-clear on both dark and light mascot faces
    ctx.strokeStyle = rimInk;
    ctx.lineWidth = luma < 0.34 ? 24 : 20;
    drawArcPath();
    ctx.stroke();

    // Main bold joyful laugh crescent
    ctx.strokeStyle = mainInk;
    ctx.lineWidth = 15.5;
    drawArcPath();
    ctx.stroke();

    // Cute upturned outer eyelash flick
    const tipX = cx + side * 46;
    const tipY = cy + 17;
    ctx.lineWidth = 9.5;
    ctx.beginPath();
    ctx.moveTo(tipX, tipY);
    ctx.lineTo(tipX + side * 14, tipY - 9);
    ctx.stroke();

    // Soft happy lower cheek crease highlight
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.38)';
    ctx.lineWidth = 4;
    ctx.beginPath();
    ctx.moveTo(cx - 22, cy - 2);
    ctx.quadraticCurveTo(cx, cy - 16, cx + 22, cy - 2);
    ctx.stroke();
    ctx.restore();
  };
  paintHappyEye(152, 112, -1);
  paintHappyEye(360, 112, 1);

  // 4. Cheerful big open laughing mouth (D / happy U smile with warm coral interior & pink tongue)
  ctx.save();
  const mx = 256;
  const my = 166;
  ctx.beginPath();
  ctx.moveTo(mx - 36, my - 4);
  ctx.quadraticCurveTo(mx, my + 4, mx + 36, my - 4);
  ctx.bezierCurveTo(mx + 34, my + 44, mx - 34, my + 44, mx - 36, my - 4);
  ctx.closePath();

  const mouthGrad = ctx.createLinearGradient(mx, my - 4, mx, my + 36);
  mouthGrad.addColorStop(0.0, '#c83b56');
  mouthGrad.addColorStop(0.6, '#e5536d');
  mouthGrad.addColorStop(1.0, '#ff859d');
  ctx.fillStyle = mouthGrad;
  ctx.fill();

  // Clip interior for cute pink tongue & tiny bright top teeth edge
  ctx.save();
  ctx.clip();
  ctx.fillStyle = '#ffa6b8';
  ctx.beginPath();
  ctx.ellipse(mx, my + 31, 24, 14, 0, 0, Math.PI * 2);
  ctx.fill();
  ctx.fillStyle = 'rgba(255, 252, 248, 0.92)';
  ctx.beginPath();
  ctx.ellipse(mx, my - 5, 28, 7, 0, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();

  ctx.strokeStyle = luma < 0.34 ? '#fff7ed' : '#3a1a17';
  ctx.lineWidth = 6.5;
  ctx.lineJoin = 'round';
  ctx.stroke();
  ctx.restore();

  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  tex.minFilter = T.LinearMipmapLinearFilter;
  tex.magFilter = T.LinearFilter;
  tex.needsUpdate = true;
  return tex;
}

const FALLBACK_SPHERE = new T.IcosahedronGeometry(1, 1);
function buildFallbackRig(teamColor) {
  const g = new T.Group();
  const mats = [];
  const addSphere = (color, x, y, z, sx, sy, sz) => {
    const mat = new T.MeshStandardMaterial({ color, roughness: 0.72, metalness: 0.04 });
    mat.userData.baseEmissive = mat.emissive.clone();
    mats.push(mat);
    const m = new T.Mesh(FALLBACK_SPHERE, mat);
    m.position.set(x, y, z);
    m.scale.set(sx, sy, sz);
    m.castShadow = true;
    m.receiveShadow = true;
    g.add(m);
    return m;
  };
  const body = new T.Group();
  g.add(body);
  const torso = addSphere(teamColor.hex, 0, 0.52, 0, 0.34, 0.42, 0.28);
  body.add(torso);
  const head = new T.Group();
  head.position.set(0, 1.12, 0);
  g.add(head);
  head.add(addSphere(0xffdbac, 0, 0, 0.02, 0.38, 0.36, 0.36));
  head.add(addSphere(teamColor.light, 0, 0.21, -0.05, 0.41, 0.24, 0.37));
  const openEyes = [-0.13, 0.13].map((ex) => {
    const eye = addSphere(0x1e293b, ex, 0.02, 0.34, 0.036, 0.055, 0.02);
    head.add(eye);
    return eye;
  });

  // Matching cute curved-eye victory laugh face overlay on fallback head
  const laughTex = buildVictoryLaughFaceTexture([255, 219, 172]);
  const laughGeo = new T.SphereGeometry(0.392, 16, 12, -Math.PI * 0.30, Math.PI * 0.60, Math.PI * 0.30, Math.PI * 0.38);
  const laughMat = new T.MeshBasicMaterial({
    map: laughTex,
    transparent: true,
    opacity: 0,
    depthTest: true,
    depthWrite: false,
    polygonOffset: true,
    polygonOffsetFactor: -2,
    polygonOffsetUnits: -2
  });
  const laughFace = new T.Mesh(laughGeo, laughMat);
  laughFace.position.set(0, -0.01, 0.02);
  laughFace.rotation.y = Math.PI * 0.5;
  laughFace.visible = false;
  head.add(laughFace);

  const feet = [-0.18, 0.18].map((x) => {
    const f = addSphere(0x263954, x, 0.14, 0.02, 0.14, 0.15, 0.21);
    g.add(f);
    return f;
  });
  const arms = [-0.35, 0.35].map((x) => {
    const a = addSphere(teamColor.hex, x, 0.72, 0.08, 0.11, 0.14, 0.24);
    body.add(a);
    return a;
  });

  const rig = {
    g,
    hasClips: false,
    jumpHeight: 0,
    getHandWorldPos(outVec) {
      arms[0].getWorldPosition(outVec);
      return true;
    },
    pose(clipName, animTime, params = {}) {
      const stance = params.stance ?? 0;
      const whip = params.whip ?? 0;
      const hitFlash = params.hitFlash ?? 0;
      const victoryBlend = clamp(params.victoryBlend ?? 1, 0, 1);
      const victoryElapsed = params.victoryElapsed ?? 0;

      g.position.set(0, 0, 0);
      g.rotation.set(0, 0, 0);
      g.scale.set(1, 1, 1);
      head.rotation.set(0, 0, 0);
      feet[0].position.set(-0.18, 0.14, 0.02);
      feet[1].position.set(0.18, 0.14, 0.02);
      arms[0].position.set(-0.35, 0.72, 0.08);
      arms[1].position.set(0.35, 0.72, 0.08);
      arms[0].rotation.set(0, 0, 0);
      arms[1].rotation.set(0, 0, 0);
      rig.jumpHeight = 0;

      for (let m = 0; m < mats.length; m++) {
        const mat = mats[m];
        const base = mat.userData.baseEmissive;
        mat.emissive.setRGB(
          base.r + 0.85 * hitFlash,
          base.g + 0.72 * hitFlash,
          base.b + 0.56 * hitFlash
        );
      }

      const isVictory = clipName === 'victory_cheer';
      laughFace.visible = isVictory && victoryBlend > 0.05;
      laughMat.opacity = isVictory ? clamp((victoryBlend - 0.05) / 0.45, 0, 1) : 0;
      openEyes[0].visible = !laughFace.visible;
      openEyes[1].visible = !laughFace.visible;

      if (isVictory) {
        const cycle = 0.85;
        const phase = (((victoryElapsed + 0.35) / cycle) % 1 + 1) % 1;
        let jumpY = 0;
        let sx = 1;
        let sy = 1;
        let armUp = 0.65;
        if (phase < 0.16) {
          const cu = Math.sin((phase / 0.16) * Math.PI);
          sx = 1 + 0.06 * cu * victoryBlend;
          sy = 1 - 0.07 * cu * victoryBlend;
          armUp = 0.45 - 0.15 * cu;
        } else if (phase < 0.78) {
          const ju = (phase - 0.16) / 0.62;
          const arc = 4 * ju * (1 - ju);
          jumpY = 0.50 * arc * victoryBlend;
          const st = Math.sin(ju * Math.PI);
          sx = 1 - 0.05 * st * victoryBlend;
          sy = 1 + 0.07 * st * victoryBlend;
          armUp = 0.88 + 0.14 * arc;
          feet[0].position.y = 0.14 + 0.10 * arc;
          feet[1].position.y = 0.14 + 0.10 * arc;
          feet[0].position.z = -0.10 * arc;
          feet[1].position.z = -0.10 * arc;
        } else {
          const lu = (phase - 0.78) / 0.22;
          const sq = Math.sin(lu * Math.PI);
          sx = 1 + 0.06 * sq * victoryBlend;
          sy = 1 - 0.07 * sq * victoryBlend;
          armUp = 0.72 - 0.18 * lu;
        }
        g.position.y = jumpY;
        g.scale.set(sx, sy, sx);
        rig.jumpHeight = jumpY;
        const wave = Math.sin(victoryElapsed * 10.5) * 0.08;
        arms[0].position.set(-0.44 - wave, 0.72 + 0.44 * armUp * victoryBlend, 0.12);
        arms[1].position.set(0.44 - wave, 0.72 + 0.44 * armUp * victoryBlend, 0.12);
        head.rotation.z = Math.sin(victoryElapsed * 4.6 + 0.4) * 0.12 * victoryBlend;
        head.rotation.x = -0.08 * victoryBlend;
      } else if (clipName === 'down') {
        const p = clamp(animTime / 0.32, 0, 1);
        g.rotation.x = -p * Math.PI * 0.46;
        g.position.y = p * 0.18;
      } else if (clipName === 'stun') {
        g.rotation.z = Math.sin(animTime * 20) * 0.24;
        g.rotation.x = Math.cos(animTime * 16) * 0.14;
        head.rotation.z = -Math.sin(animTime * 20) * 0.2;
      } else if (clipName === 'hit') {
        const p = clamp(1 - animTime / 0.34, 0, 1);
        g.rotation.x = -0.38 * p;
      } else if (clipName === 'dragon') {
        g.rotation.x = 0.36;
        g.position.y = 0.14;
        arms[0].position.z = 0.32;
        arms[1].position.z = 0.32;
      } else if (clipName === 'throw') {
        g.rotation.y = Math.sin(animTime * 14) * 0.28;
        arms[0].position.z = 0.34;
      } else if (clipName === 'pickup' || clipName === 'overdraw' || clipName === 'bow_draw') {
        g.rotation.x = -0.18;
        g.position.x = Math.sin(animTime * 42) * 0.025;
        arms[0].position.z = 0.28;
        arms[1].position.z = 0.26;
      } else if (clipName === 'charge_slide') {
        g.position.y = -0.11 * clamp(stance, 0.4, 1);
        g.rotation.x = 0.22 + whip * 0.12;
        arms[0].position.z = 0.28;
      } else if (clipName === 'run') {
        const step = Math.sin(animTime * 11) * 0.14;
        feet[0].position.z = step;
        feet[1].position.z = -step;
        g.position.y = Math.abs(step) * 0.65;
        g.rotation.x = 0.14;
        g.rotation.z = Math.sin(animTime * 11) * 0.07;
      } else {
        g.position.y = Math.sin(animTime * 3.1) * 0.03;
      }
    },
    dispose() {
      mats.forEach((m) => m.dispose());
      laughGeo.dispose();
      laughMat.dispose();
      laughTex.dispose();
    }
  };
  return rig;
}

// ---------------------------------------------------------------------------
// Arena Textures & Geometry Builders
// ---------------------------------------------------------------------------

function buildSkyTexture(theme) {
  const sky = theme.sky;
  const w = 512;
  const h = 512;
  const canvas = document.createElement('canvas');
  canvas.width = w;
  canvas.height = h;
  const ctx = canvas.getContext('2d');
  const grad = ctx.createLinearGradient(0, 0, 0, h);
  grad.addColorStop(0.0, sky.stops[0]);
  grad.addColorStop(0.45, sky.stops[1]);
  grad.addColorStop(0.82, sky.stops[2]);
  grad.addColorStop(1.0, sky.stops[3]);
  ctx.fillStyle = grad;
  ctx.fillRect(0, 0, w, h);

  if (sky.sunGlow) {
    const gx = sky.sunGlow.x * w;
    const gy = sky.sunGlow.y * h;
    const gr = sky.sunGlow.r * w;
    const sg = ctx.createRadialGradient(gx, gy, 4, gx, gy, gr);
    sg.addColorStop(0, sky.sunGlow.color);
    sg.addColorStop(1, 'rgba(255, 255, 255, 0)');
    ctx.fillStyle = sg;
    ctx.fillRect(0, 0, w, h);
  }

  if (sky.aurora) {
    // Shimmering mint-cyan & emerald aurora curtains across the upper Arctic sky
    ctx.save();
    for (let band = 0; band < 3; band++) {
      ctx.beginPath();
      const baseY = h * (0.14 + band * 0.11);
      ctx.moveTo(0, baseY);
      for (let x = 0; x <= w; x += 16) {
        const u = x / w;
        const y = baseY + Math.sin(u * Math.PI * (2.4 + band * 0.6) + band * 1.4) * (24 + band * 8);
        ctx.lineTo(x, y);
      }
      ctx.lineTo(w, baseY + 62);
      ctx.lineTo(0, baseY + 62);
      ctx.closePath();
      const ag = ctx.createLinearGradient(0, baseY - 20, 0, baseY + 64);
      if (band === 0) {
        ag.addColorStop(0, 'rgba(94, 244, 210, 0)');
        ag.addColorStop(0.45, 'rgba(94, 244, 210, 0.34)');
        ag.addColorStop(1, 'rgba(56, 189, 248, 0)');
      } else if (band === 1) {
        ag.addColorStop(0, 'rgba(110, 231, 183, 0)');
        ag.addColorStop(0.5, 'rgba(103, 232, 249, 0.28)');
        ag.addColorStop(1, 'rgba(129, 140, 248, 0)');
      } else {
        ag.addColorStop(0, 'rgba(167, 243, 208, 0)');
        ag.addColorStop(0.5, 'rgba(125, 211, 252, 0.22)');
        ag.addColorStop(1, 'rgba(56, 189, 248, 0)');
      }
      ctx.fillStyle = ag;
      ctx.fill();
    }
    ctx.restore();
  }

  if (sky.stars) {
    // Soft diagonal nebula sheen + crisp starfield for astral_well
    ctx.save();
    const neb = ctx.createLinearGradient(0, h * 0.08, w, h * 0.58);
    neb.addColorStop(0, 'rgba(167, 139, 250, 0.0)');
    neb.addColorStop(0.38, 'rgba(167, 139, 250, 0.20)');
    neb.addColorStop(0.62, 'rgba(251, 191, 36, 0.12)');
    neb.addColorStop(1, 'rgba(99, 102, 241, 0.0)');
    ctx.fillStyle = neb;
    ctx.fillRect(0, 0, w, h * 0.72);

    for (let i = 0; i < 160; i++) {
      const sx = hash01(i * 73 + 11) * w;
      const sy = hash01(i * 137 + 29) * (h * 0.70);
      const sr = 0.7 + hash01(i * 53 + 7) * 1.7;
      const alpha = 0.35 + hash01(i * 97 + 5) * 0.65;
      ctx.fillStyle = i % 5 === 0
        ? `rgba(254, 240, 138, ${alpha.toFixed(2)})`
        : `rgba(224, 231, 255, ${alpha.toFixed(2)})`;
      ctx.beginPath();
      ctx.arc(sx, sy, sr, 0, Math.PI * 2);
      ctx.fill();
    }
    ctx.restore();
  }

  if (sky.horizonMist) {
    const mg = ctx.createLinearGradient(0, h * 0.56, 0, h);
    mg.addColorStop(0, 'rgba(255, 255, 255, 0)');
    mg.addColorStop(0.55, sky.horizonMist);
    mg.addColorStop(1, 'rgba(255, 255, 255, 0)');
    ctx.fillStyle = mg;
    ctx.fillRect(0, h * 0.56, w, h * 0.44);
  }

  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  return tex;
}

// ---------------------------------------------------------------------------
// High-Res (512x512) Smooth Hand-Painted Procedural Diorama Textures + GLSL
// ---------------------------------------------------------------------------

function makeSmoothRepeatingTexture(canvas, isColor = true) {
  const tex = new T.CanvasTexture(canvas);
  if (isColor) tex.colorSpace = T.SRGBColorSpace;
  tex.wrapS = T.RepeatWrapping;
  tex.wrapT = T.RepeatWrapping;
  tex.minFilter = T.LinearMipmapLinearFilter;
  tex.magFilter = T.LinearFilter;
  tex.generateMipmaps = true;
  tex.anisotropy = 8;
  return tex;
}

function periodicHash2(ix, iy, freq, seed) {
  const px = ((ix % freq) + freq) % freq;
  const py = ((iy % freq) + freq) % freq;
  return hash01(Math.imul(px + 17, 374761393) ^ Math.imul(py + 31, 668265263) ^ Math.imul(seed + 7, 1442695041));
}

function tileableValueNoise(u, v, freq, seed) {
  const x = u * freq;
  const y = v * freq;
  const ix = Math.floor(x);
  const iy = Math.floor(y);
  const fx = x - ix;
  const fy = y - iy;
  const sx = fx * fx * (3 - 2 * fx);
  const sy = fy * fy * (3 - 2 * fy);
  const n00 = periodicHash2(ix, iy, freq, seed);
  const n10 = periodicHash2(ix + 1, iy, freq, seed);
  const n01 = periodicHash2(ix, iy + 1, freq, seed);
  const n11 = periodicHash2(ix + 1, iy + 1, freq, seed);
  const nx0 = n00 + (n10 - n00) * sx;
  const nx1 = n01 + (n11 - n01) * sx;
  return nx0 + (nx1 - nx0) * sy;
}

function tileableFbm(u, v, baseFreq, octaves, seed) {
  let sum = 0;
  let amp = 0.5;
  let norm = 0;
  let f = baseFreq;
  for (let o = 0; o < octaves; o++) {
    sum += amp * tileableValueNoise(u, v, f, seed + o * 97);
    norm += amp;
    amp *= 0.5;
    f *= 2;
  }
  return sum / norm;
}

function parseHexRGB(hex) {
  const n = typeof hex === 'number' ? hex : parseInt(String(hex).replace('#', ''), 16);
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

function paintWrappedRadialDab(ctx, size, cx, cy, rx, ry, rot, innerColor, outerColor) {
  for (let ox = -1; ox <= 1; ox++) {
    for (let oy = -1; oy <= 1; oy++) {
      const px = cx + ox * size;
      const py = cy + oy * size;
      if (px + rx < 0 || px - rx > size || py + ry < 0 || py - ry > size) continue;
      ctx.save();
      ctx.translate(px, py);
      ctx.rotate(rot);
      ctx.scale(1, ry / Math.max(1, rx));
      const g = ctx.createRadialGradient(0, 0, rx * 0.08, 0, 0, rx);
      g.addColorStop(0, innerColor);
      g.addColorStop(1, outerColor);
      ctx.fillStyle = g;
      ctx.beginPath();
      ctx.arc(0, 0, rx, 0, Math.PI * 2);
      ctx.fill();
      ctx.restore();
    }
  }
}

function paintWrappedStroke(ctx, size, pts, strokeStyle, lineWidth) {
  ctx.strokeStyle = strokeStyle;
  ctx.lineWidth = lineWidth;
  ctx.lineCap = 'round';
  ctx.lineJoin = 'round';
  for (let ox = -1; ox <= 1; ox++) {
    for (let oy = -1; oy <= 1; oy++) {
      ctx.beginPath();
      for (let i = 0; i < pts.length; i++) {
        const px = pts[i][0] + ox * size;
        const py = pts[i][1] + oy * size;
        if (i === 0) ctx.moveTo(px, py);
        else ctx.lineTo(px, py);
      }
      ctx.stroke();
    }
  }
}

function paintSmoothNoiseField(ctx, size, colA, colB, colC, baseFreq, seed, ridgeMix = 0) {
  const nSize = 192;
  const tmp = document.createElement('canvas');
  tmp.width = nSize;
  tmp.height = nSize;
  const tctx = tmp.getContext('2d');
  const img = tctx.createImageData(nSize, nSize);
  const data = img.data;
  const c0 = parseHexRGB(colA);
  const c1 = parseHexRGB(colB);
  const c2 = parseHexRGB(colC);

  for (let py = 0; py < nSize; py++) {
    const v = py / nSize;
    for (let px = 0; px < nSize; px++) {
      const u = px / nSize;
      const n1 = tileableFbm(u, v, baseFreq, 4, seed);
      const n2 = tileableFbm(u + n1 * 0.14, v - n1 * 0.12, baseFreq * 2, 3, seed + 511);
      const ridge = 1 - Math.abs(n2 * 2 - 1);
      const mixV = clamp(n1 * (1 - ridgeMix) + ridge * ridgeMix, 0, 1);
      let r, g, b;
      if (mixV < 0.5) {
        const k = mixV * 2;
        r = c0[0] + (c1[0] - c0[0]) * k;
        g = c0[1] + (c1[1] - c0[1]) * k;
        b = c0[2] + (c1[2] - c0[2]) * k;
      } else {
        const k = (mixV - 0.5) * 2;
        r = c1[0] + (c2[0] - c1[0]) * k;
        g = c1[1] + (c2[1] - c1[1]) * k;
        b = c1[2] + (c2[2] - c1[2]) * k;
      }
      const grain = (hash01(px * 197 + py * 313 + seed) - 0.5) * 8;
      const idx = (py * nSize + px) * 4;
      data[idx] = clamp(r + grain, 0, 255);
      data[idx + 1] = clamp(g + grain, 0, 255);
      data[idx + 2] = clamp(b + grain, 0, 255);
      data[idx + 3] = 255;
    }
  }
  tctx.putImageData(img, 0, 0);
  ctx.imageSmoothingEnabled = true;
  ctx.imageSmoothingQuality = 'high';
  ctx.drawImage(tmp, 0, 0, size, size);
}

function buildIslandTopTexture(theme) {
  const biome = theme.biome || theme.key;
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');

  const specs = {
    ember_caldera: { c0: '#827469', c1: '#95867a', c2: '#a8998c', freq: 5, ridge: 0.20, seed: 101 },
    emerald_coast: { c0: '#cbb892', c1: '#dfd1b0', c2: '#efe5cc', freq: 4, ridge: 0.14, seed: 202 },
    jade_garden: { c0: '#9ab39e', c1: '#b8cbb9', c2: '#d5e2d3', freq: 4, ridge: 0.16, seed: 303 },
    frost_fissure: { c0: '#b4daf0', c1: '#d4eefb', c2: '#f0faff', freq: 4, ridge: 0.22, seed: 404 },
    sun_colosseum: { c0: '#bc8d4d', c1: '#d8b272', c2: '#ebd09a', freq: 4, ridge: 0.18, seed: 505 },
    astral_well: { c0: '#2c2e48', c1: '#373b5d', c2: '#484e78', freq: 5, ridge: 0.18, seed: 606 }
  };
  const sp = specs[biome] || specs.emerald_coast;
  paintSmoothNoiseField(ctx, size, sp.c0, sp.c1, sp.c2, sp.freq, sp.seed, sp.ridge);

  // Soft hand-painted brushwork mottling dabs (organic tabletop paint feel)
  for (let i = 0; i < 64; i++) {
    const s = sp.seed * 31 + i * 73;
    const cx = hash01(s) * size;
    const cy = hash01(s + 11) * size;
    const rx = 28 + hash01(s + 23) * 62;
    const ry = rx * (0.45 + hash01(s + 37) * 0.45);
    const rot = hash01(s + 41) * Math.PI;
    const warm = hash01(s + 53) > 0.5;
    let inner, outer;
    if (biome === 'ember_caldera') {
      inner = warm ? 'rgba(198, 184, 168, 0.20)' : 'rgba(68, 56, 52, 0.18)';
      outer = 'rgba(148, 134, 122, 0)';
    } else if (biome === 'emerald_coast') {
      inner = warm ? 'rgba(116, 168, 92, 0.24)' : 'rgba(255, 248, 224, 0.20)';
      outer = 'rgba(190, 180, 140, 0)';
    } else if (biome === 'jade_garden') {
      inner = warm ? 'rgba(66, 152, 114, 0.22)' : 'rgba(226, 244, 232, 0.20)';
      outer = 'rgba(150, 188, 166, 0)';
    } else if (biome === 'frost_fissure') {
      inner = warm ? 'rgba(255, 255, 255, 0.28)' : 'rgba(110, 184, 228, 0.20)';
      outer = 'rgba(200, 236, 252, 0)';
    } else if (biome === 'sun_colosseum') {
      inner = warm ? 'rgba(248, 214, 150, 0.24)' : 'rgba(168, 94, 46, 0.18)';
      outer = 'rgba(216, 174, 112, 0)';
    } else {
      inner = warm ? 'rgba(118, 102, 198, 0.18)' : 'rgba(24, 26, 52, 0.24)';
      outer = 'rgba(48, 52, 92, 0)';
    }
    paintWrappedRadialDab(ctx, size, cx, cy, rx, ry, rot, inner, outer);
  }

  // Organic painted flagstone / slate seams (curved, subtly worn, no pixel grids)
  const drawFlagstonePattern = (cols, rows, seamCol, hiCol, jitter = 11) => {
    const cw = size / cols;
    const ch = size / rows;
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    for (let r = 0; r < rows; r++) {
      const yBase = r * ch;
      const ptsH = [];
      for (let k = 0; k <= cols * 2; k++) {
        const kx = (k / (cols * 2)) * size;
        const jy = (periodicHash2(k, r, cols * 2, sp.seed + 71) - 0.5) * jitter;
        ptsH.push([kx, yBase + jy]);
      }
      paintWrappedStroke(ctx, size, ptsH, seamCol, 3.2);
      paintWrappedStroke(ctx, size, ptsH.map(([x, y]) => [x, y + 2.2]), hiCol, 1.5);

      const off = (r % 2) * (cw * 0.5);
      for (let c = 0; c < cols; c++) {
        const x0 = (c * cw + off) % size;
        const j0 = (periodicHash2(c * 2, r, cols * 2, sp.seed + 71) - 0.5) * jitter;
        const j1 = (periodicHash2(c * 2, r + 1, cols * 2, sp.seed + 71) - 0.5) * jitter;
        const xm = x0 + (hash01(r * 47 + c * 19 + sp.seed) - 0.5) * jitter * 0.8;
        const ptsV = [[x0, yBase + j0], [xm, yBase + ch * 0.5], [x0, yBase + ch + j1]];
        paintWrappedStroke(ctx, size, ptsV, seamCol, 2.8);
        paintWrappedStroke(ctx, size, ptsV.map(([x, y]) => [x + 2.0, y]), hiCol, 1.3);
      }
    }
  };

  if (biome === 'ember_caldera') {
    // Weathered warm volcanic ash-stone flagstones + subtle dark basalt hairline fissures
    drawFlagstonePattern(4, 4, 'rgba(54, 44, 40, 0.44)', 'rgba(216, 202, 186, 0.26)', 15);
    for (let k = 0; k < 12; k++) {
      const s = 900 + k * 59;
      let px = hash01(s) * size;
      let py = hash01(s + 7) * size;
      let ang = hash01(s + 13) * Math.PI * 2;
      const pts = [[px, py]];
      const segs = 4 + (k % 3);
      for (let j = 0; j < segs; j++) {
        ang += (hash01(s + j * 29 + 3) - 0.5) * 1.10;
        const step = 16 + hash01(s + j * 41 + 5) * 24;
        px += Math.cos(ang) * step;
        py += Math.sin(ang) * step;
        pts.push([px, py]);
      }
      paintWrappedStroke(ctx, size, pts, 'rgba(42, 34, 34, 0.44)', 2.4);
      paintWrappedStroke(ctx, size, pts.map(([x, y]) => [x + 1.4, y + 1.4]), 'rgba(208, 192, 174, 0.18)', 1.1);
    }
  } else if (biome === 'emerald_coast') {
    // Sun-warmed cream limestone flagstones + dappled sage moss patches + stone speckles
    drawFlagstonePattern(4, 4, 'rgba(116, 98, 72, 0.34)', 'rgba(255, 250, 232, 0.36)', 12);
    for (let i = 0; i < 18; i++) {
      const s = 1200 + i * 83;
      const cx = hash01(s) * size;
      const cy = hash01(s + 5) * size;
      const r = 18 + hash01(s + 19) * 34;
      paintWrappedRadialDab(ctx, size, cx, cy, r, r * 0.72, hash01(s + 29) * Math.PI, 'rgba(104, 152, 84, 0.34)', 'rgba(104, 152, 84, 0)');
      paintWrappedRadialDab(ctx, size, cx + 6, cy - 4, r * 0.55, r * 0.45, 0, 'rgba(148, 194, 108, 0.24)', 'rgba(148, 194, 108, 0)');
    }
  } else if (biome === 'jade_garden') {
    // Smooth celadon flagstones with soft water-stained mossy seams & subtle garden mist rings
    drawFlagstonePattern(4, 4, 'rgba(46, 86, 68, 0.36)', 'rgba(232, 248, 238, 0.30)', 10);
    for (let i = 0; i < 16; i++) {
      const s = 1500 + i * 71;
      const cx = hash01(s) * size;
      const cy = hash01(s + 9) * size;
      const r = 16 + hash01(s + 17) * 32;
      paintWrappedRadialDab(ctx, size, cx, cy, r, r * 0.78, hash01(s + 31) * Math.PI, 'rgba(54, 146, 106, 0.30)', 'rgba(54, 146, 106, 0)');
    }
  } else if (biome === 'frost_fissure') {
    // Painted powder-snow drifts + delicate branching cyan subsurface ice fracture lines
    for (let i = 0; i < 20; i++) {
      const s = 1800 + i * 61;
      let px = hash01(s) * size;
      let py = hash01(s + 11) * size;
      let ang = hash01(s + 23) * Math.PI * 2;
      const pts = [[px, py]];
      for (let j = 0; j < 4; j++) {
        ang += (hash01(s + j * 37) - 0.5) * 0.85;
        const step = 22 + hash01(s + j * 53) * 34;
        px += Math.cos(ang) * step;
        py += Math.sin(ang) * step;
        pts.push([px, py]);
      }
      paintWrappedStroke(ctx, size, pts, 'rgba(72, 168, 218, 0.30)', 3.0);
      paintWrappedStroke(ctx, size, pts, 'rgba(235, 252, 255, 0.55)', 1.2);
    }
  } else if (biome === 'sun_colosseum') {
    // Warm sandstone flagstones + wind-swept diagonal golden sand streaks
    drawFlagstonePattern(4, 4, 'rgba(138, 82, 40, 0.36)', 'rgba(255, 238, 196, 0.30)', 10);
    for (let i = 0; i < 22; i++) {
      const s = 2100 + i * 67;
      const x0 = hash01(s) * size;
      const y0 = hash01(s + 13) * size;
      const len = 55 + hash01(s + 29) * 85;
      const pts = [
        [x0, y0],
        [x0 + len * 0.5, y0 + len * 0.16 + Math.sin(i) * 8],
        [x0 + len, y0 + len * 0.28]
      ];
      paintWrappedStroke(ctx, size, pts, 'rgba(252, 224, 166, 0.22)', 6 + hash01(s + 41) * 6);
    }
  } else {
    // astral_well: Solid opaque twilight obsidian-slate flagstones with brushed-gold geometric inlay (zero starfield transparency illusion)
    drawFlagstonePattern(4, 4, 'rgba(18, 20, 40, 0.58)', 'rgba(154, 152, 220, 0.24)', 5);
    ctx.strokeStyle = 'rgba(232, 188, 84, 0.34)';
    ctx.lineWidth = 2.0;
    for (let i = 0; i < 3; i++) {
      const r = 74 + i * 72;
      ctx.beginPath();
      ctx.arc(size * 0.5, size * 0.5, r, 0, Math.PI * 2);
      ctx.stroke();
    }
    ctx.strokeStyle = 'rgba(222, 178, 76, 0.22)';
    ctx.lineWidth = 1.6;
    for (let k = 0; k < 8; k++) {
      const a = (k / 8) * Math.PI * 2;
      ctx.beginPath();
      ctx.moveTo(size * 0.5 + Math.cos(a) * 56, size * 0.5 + Math.sin(a) * 56);
      ctx.lineTo(size * 0.5 + Math.cos(a) * 238, size * 0.5 + Math.sin(a) * 238);
      ctx.stroke();
    }
  }

  // Fine mineral pebble speckles across all biomes for crisp tabletop miniature scale
  for (let i = 0; i < 220; i++) {
    const s = sp.seed * 19 + i * 47;
    const x = hash01(s) * size;
    const y = hash01(s + 13) * size;
    const r = 0.8 + hash01(s + 29) * 1.8;
    ctx.fillStyle = hash01(s + 41) > 0.5 ? 'rgba(255, 255, 255, 0.14)' : 'rgba(15, 23, 42, 0.14)';
    ctx.beginPath();
    ctx.arc(x, y, r, 0, Math.PI * 2);
    ctx.fill();
  }

  return makeSmoothRepeatingTexture(canvas, true);
}

function buildGroundBumpTexture(theme) {
  const biome = theme.biome || theme.key;
  const size = 256;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const seed = (theme.shaderMode ?? 0) * 173 + 77;
  paintSmoothNoiseField(ctx, size, '#585858', '#868686', '#b8b8b8', biome === 'frost_fissure' ? 4 : 6, seed, 0.22);
  return makeSmoothRepeatingTexture(canvas, false);
}

function buildCliffSideTexture(theme) {
  const biome = theme.biome || theme.key;
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');

  // Vertical gradient: y = 0 -> UV v = 1 (cliff top rim); y = size -> UV v = 0 (cliff bottom near hazard)
  const specs = {
    ember_caldera: { top: '#8c7e73', mid: '#3f3438', deep: '#20181d', bounce: 'rgba(255, 96, 28, 0.42)', strata: 'rgba(255, 118, 42, 0.24)', seed: 11 },
    emerald_coast: { top: '#78ad62', mid: '#b5a282', deep: '#6a5f4f', bounce: 'rgba(56, 214, 198, 0.30)', strata: 'rgba(72, 60, 44, 0.24)', seed: 22 },
    jade_garden: { top: '#589e76', mid: '#566e63', deep: '#2b3d37', bounce: 'rgba(46, 230, 178, 0.38)', strata: 'rgba(24, 42, 36, 0.28)', seed: 33 },
    frost_fissure: { top: '#e4f6ff', mid: '#6eb2d4', deep: '#284d6e', bounce: 'rgba(92, 234, 255, 0.36)', strata: 'rgba(232, 252, 255, 0.26)', seed: 44 },
    sun_colosseum: { top: '#e0bc80', mid: '#b87644', deep: '#6a3c22', bounce: 'rgba(248, 168, 62, 0.32)', strata: 'rgba(98, 44, 20, 0.26)', seed: 55 },
    astral_well: { top: '#444b78', mid: '#292c50', deep: '#161732', bounce: 'rgba(184, 130, 255, 0.40)', strata: 'rgba(244, 200, 88, 0.24)', seed: 66 }
  };
  const sp = specs[biome] || specs.emerald_coast;
  paintSmoothNoiseField(ctx, size, sp.deep, sp.mid, sp.top, 5, sp.seed * 37, 0.30);

  // Smooth top-to-bottom vertical cliff stratification & ambient occlusion darkening
  const vGrad = ctx.createLinearGradient(0, 0, 0, size);
  vGrad.addColorStop(0.0, 'rgba(255, 255, 255, 0.14)');
  vGrad.addColorStop(0.16, 'rgba(0, 0, 0, 0.0)');
  vGrad.addColorStop(0.68, 'rgba(10, 12, 20, 0.24)');
  vGrad.addColorStop(1.0, 'rgba(8, 10, 18, 0.46)');
  ctx.fillStyle = vGrad;
  ctx.fillRect(0, 0, size, size);

  // Painted organic strata contours horizontally wrapping seamlessly
  for (let s = 0; s < 10; s++) {
    const yBase = 48 + s * 44;
    const pts = [];
    for (let k = 0; k <= 16; k++) {
      const x = (k / 16) * size;
      const y = yBase + Math.sin((k / 16) * Math.PI * 2 * (1 + (s % 2)) + s * 1.4) * 9;
      pts.push([x, y]);
    }
    paintWrappedStroke(ctx, size, pts, sp.strata, 3.2);
    paintWrappedStroke(ctx, size, pts.map(([x, y]) => [x, y + 3]), 'rgba(255, 255, 255, 0.10)', 1.5);
  }

  // Soft scalloped top overhang (moss / snow / turf / stone bevel rim)
  ctx.save();
  ctx.beginPath();
  ctx.moveTo(0, 0);
  for (let k = 0; k <= 32; k++) {
    const x = (k / 32) * size;
    const drip = 30 + Math.sin((k / 32) * Math.PI * 6 + sp.seed) * 11 + Math.cos((k / 32) * Math.PI * 10) * 6;
    ctx.lineTo(x, drip);
  }
  ctx.lineTo(size, 0);
  ctx.closePath();
  const topGrad = ctx.createLinearGradient(0, 0, 0, 56);
  topGrad.addColorStop(0, sp.top);
  topGrad.addColorStop(1, 'rgba(0, 0, 0, 0)');
  ctx.fillStyle = sp.top;
  ctx.globalAlpha = 0.85;
  ctx.fill();
  ctx.restore();

  // Subtle hazard upward light bounce along bottom skirt
  const bGrad = ctx.createLinearGradient(0, size * 0.58, 0, size);
  bGrad.addColorStop(0, 'rgba(0, 0, 0, 0)');
  bGrad.addColorStop(1, sp.bounce);
  ctx.fillStyle = bGrad;
  ctx.fillRect(0, size * 0.58, size, size * 0.42);

  return makeSmoothRepeatingTexture(canvas, true);
}

function buildBridgeDeckTexture(theme) {
  const style = theme.bridge?.style || 'coastal';
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');

  if (style === 'coastal' || style === 'sandstone') {
    // Hand-painted weathered sculpted timber planks with soft wood-grain brushwork
    const baseA = style === 'sandstone' ? '#8c5d34' : '#9c6b42';
    const baseB = style === 'sandstone' ? '#b07b48' : '#ba8658';
    const baseC = style === 'sandstone' ? '#caa068' : '#d2a274';
    paintSmoothNoiseField(ctx, size, baseA, baseB, baseC, 4, 311, 0.14);

    const planks = 8;
    const pw = size / planks;
    for (let i = 0; i < planks; i++) {
      const px = i * pw;
      const shade = (hash01(i * 53 + 7) - 0.5) * 0.12;
      ctx.fillStyle = shade > 0 ? `rgba(255, 240, 210, ${shade})` : `rgba(38, 22, 10, ${-shade})`;
      ctx.fillRect(px, 0, pw, size);
      // Soft wood grain streaks
      for (let g = 0; g < 6; g++) {
        ctx.strokeStyle = g % 2 === 0 ? 'rgba(62, 34, 14, 0.14)' : 'rgba(255, 242, 214, 0.10)';
        ctx.lineWidth = 2.2;
        ctx.beginPath();
        const gx = px + 8 + (g / 6) * (pw - 16);
        ctx.moveTo(gx, 0);
        ctx.bezierCurveTo(gx + 4, size * 0.33, gx - 4, size * 0.66, gx, size);
        ctx.stroke();
      }
      // Beveled plank joint
      ctx.fillStyle = 'rgba(34, 18, 8, 0.52)';
      ctx.fillRect(px, 0, 3.5, size);
      ctx.fillStyle = 'rgba(255, 244, 218, 0.16)';
      ctx.fillRect(px + 3.5, 0, 2.0, size);
      // Iron bolts near sides
      for (const by of [38, size - 38]) {
        ctx.fillStyle = '#334155';
        ctx.beginPath();
        ctx.arc(px + pw * 0.5, by, 5, 0, Math.PI * 2);
        ctx.fill();
        ctx.fillStyle = 'rgba(255,255,255,0.35)';
        ctx.beginPath();
        ctx.arc(px + pw * 0.5 - 1.5, by - 1.5, 1.8, 0, Math.PI * 2);
        ctx.fill();
      }
    }
    // Sunlit center walkway wear highlight
    const wear = ctx.createLinearGradient(0, 0, 0, size);
    wear.addColorStop(0.0, 'rgba(30, 18, 10, 0.22)');
    wear.addColorStop(0.20, 'rgba(255, 245, 220, 0.04)');
    wear.addColorStop(0.50, 'rgba(255, 248, 226, 0.16)');
    wear.addColorStop(0.80, 'rgba(255, 245, 220, 0.04)');
    wear.addColorStop(1.0, 'rgba(30, 18, 10, 0.22)');
    ctx.fillStyle = wear;
    ctx.fillRect(0, 0, size, size);
  } else if (style === 'ember') {
    paintSmoothNoiseField(ctx, size, '#241e28', '#352e3a', '#494150', 5, 419, 0.22);
    const slabs = 6;
    const sw = size / slabs;
    for (let i = 0; i < slabs; i++) {
      const px = i * sw;
      ctx.strokeStyle = 'rgba(14, 10, 18, 0.65)';
      ctx.lineWidth = 4;
      ctx.strokeRect(px + 2, 16, sw - 4, size - 32);
    }
    for (const ry of [28, size - 44]) {
      const eg = ctx.createLinearGradient(0, ry, 0, ry + 16);
      eg.addColorStop(0, 'rgba(255, 92, 24, 0.15)');
      eg.addColorStop(0.5, 'rgba(255, 164, 52, 0.85)');
      eg.addColorStop(1, 'rgba(255, 92, 24, 0.15)');
      ctx.fillStyle = eg;
      ctx.fillRect(0, ry, size, 16);
    }
  } else if (style === 'frost') {
    paintSmoothNoiseField(ctx, size, '#94d6f4', '#c2ecfc', '#eefaff', 4, 523, 0.22);
    for (let i = 0; i < 6; i++) {
      const px = i * (size / 6);
      ctx.strokeStyle = 'rgba(255, 255, 255, 0.62)';
      ctx.lineWidth = 3;
      ctx.beginPath();
      ctx.moveTo(px, 0);
      ctx.lineTo(px, size);
      ctx.stroke();
    }
    for (let k = 0; k < 10; k++) {
      ctx.strokeStyle = 'rgba(255, 255, 255, 0.40)';
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(k * 58, size - 30);
      ctx.lineTo(k * 58 + 70, 30);
      ctx.stroke();
    }
  } else if (style === 'jade') {
    paintSmoothNoiseField(ctx, size, '#7c9684', '#9eb4a4', '#bfd1c2', 4, 631, 0.16);
    for (let i = 0; i < 6; i++) {
      const px = i * (size / 6);
      ctx.fillStyle = 'rgba(34, 62, 50, 0.42)';
      ctx.fillRect(px, 0, 3.5, size);
    }
    const runner = ctx.createLinearGradient(0, size * 0.36, 0, size * 0.64);
    runner.addColorStop(0, 'rgba(32, 186, 138, 0.0)');
    runner.addColorStop(0.5, 'rgba(52, 214, 162, 0.58)');
    runner.addColorStop(1, 'rgba(32, 186, 138, 0.0)');
    ctx.fillStyle = runner;
    ctx.fillRect(0, size * 0.36, size, size * 0.28);
  } else {
    // astral solid obsidian-slate stone causeway with crisp brushed-gold geometric inlay
    paintSmoothNoiseField(ctx, size, '#2c2e48', '#383c5e', '#494e78', 5, 743, 0.16);
    const slabs = 6;
    const sw = size / slabs;
    for (let i = 0; i < slabs; i++) {
      const px = i * sw;
      ctx.fillStyle = 'rgba(16, 18, 36, 0.56)';
      ctx.fillRect(px, 0, 3.5, size);
      ctx.fillStyle = 'rgba(164, 168, 224, 0.18)';
      ctx.fillRect(px + 3.5, 0, 2.0, size);
      // Brushed-gold diamond inlay at slab center
      const mx = px + sw * 0.5;
      const my = size * 0.5;
      ctx.strokeStyle = 'rgba(236, 192, 82, 0.72)';
      ctx.lineWidth = 3.2;
      ctx.beginPath();
      ctx.moveTo(mx, my - 26);
      ctx.lineTo(mx + 22, my);
      ctx.lineTo(mx, my + 26);
      ctx.lineTo(mx - 22, my);
      ctx.closePath();
      ctx.stroke();
    }
    // Solid brushed-gold side inlay bands & central guide line
    for (const ry of [28, size - 38]) {
      ctx.fillStyle = 'rgba(232, 186, 76, 0.88)';
      ctx.fillRect(0, ry, size, 10);
      ctx.fillStyle = 'rgba(26, 22, 48, 0.55)';
      ctx.fillRect(0, ry + 10, size, 3);
    }
    ctx.fillStyle = 'rgba(236, 194, 88, 0.42)';
    ctx.fillRect(0, size * 0.5 - 2, size, 4);
  }

  return makeSmoothRepeatingTexture(canvas, true);
}

function buildWallTexture(theme) {
  const biome = theme.biome || theme.key;
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');

  const specs = {
    ember_caldera: { c0: '#26212a', c1: '#38323e', c2: '#4d4656', accent: 'rgba(255, 108, 34, 0.32)', seed: 809 },
    emerald_coast: { c0: '#c7b494', c1: '#dfd2b6', c2: '#f2ead4', accent: 'rgba(104, 156, 86, 0.30)', seed: 821 },
    jade_garden: { c0: '#889e8c', c1: '#a6baaa', c2: '#c6d6c6', accent: 'rgba(34, 196, 144, 0.34)', seed: 839 },
    frost_fissure: { c0: '#76c2e8', c1: '#a8e4fc', c2: '#e4f8ff', accent: 'rgba(166, 142, 250, 0.30)', seed: 853 },
    sun_colosseum: { c0: '#b8864c', c1: '#d8b276', c2: '#f0d49e', accent: 'rgba(186, 92, 44, 0.32)', seed: 863 },
    astral_well: { c0: '#1f2140', c1: '#2d315a', c2: '#43487a', accent: 'rgba(236, 186, 74, 0.42)', seed: 877 }
  };
  const sp = specs[biome] || specs.emerald_coast;
  paintSmoothNoiseField(ctx, size, sp.c0, sp.c1, sp.c2, 5, sp.seed, 0.24);

  // Subtle carved relief bands & painterly vertical weathering streaks (NO voxel bricks)
  for (let i = 0; i < 18; i++) {
    const s = sp.seed * 13 + i * 37;
    const x = hash01(s) * size;
    const w = 12 + hash01(s + 9) * 32;
    const g = ctx.createLinearGradient(x, 0, x, size);
    g.addColorStop(0, 'rgba(255, 255, 255, 0.08)');
    g.addColorStop(0.5, 'rgba(0, 0, 0, 0.0)');
    g.addColorStop(1, 'rgba(12, 16, 28, 0.22)');
    ctx.fillStyle = g;
    ctx.fillRect(x, 0, w, size);
  }
  for (let r = 1; r < 4; r++) {
    const y = r * (size / 4);
    ctx.fillStyle = 'rgba(15, 20, 32, 0.20)';
    ctx.fillRect(0, y, size, 3.5);
    ctx.fillStyle = 'rgba(255, 255, 255, 0.14)';
    ctx.fillRect(0, y + 3.5, size, 2.0);
  }
  if (biome === 'astral_well' || biome === 'sun_colosseum' || biome === 'jade_garden') {
    ctx.fillStyle = sp.accent;
    ctx.fillRect(0, size * 0.48, size, 10);
  } else if (biome === 'emerald_coast') {
    for (let i = 0; i < 14; i++) {
      const s = 911 + i * 41;
      paintWrappedRadialDab(ctx, size, hash01(s) * size, hash01(s + 7) * size * 0.55, 26, 18, 0.2, sp.accent, 'rgba(104, 156, 86, 0)');
    }
  } else if (biome === 'frost_fissure') {
    for (let i = 0; i < 14; i++) {
      const s = 947 + i * 29;
      ctx.strokeStyle = i % 2 === 0 ? 'rgba(255, 255, 255, 0.45)' : sp.accent;
      ctx.lineWidth = 2.5;
      ctx.beginPath();
      const x0 = hash01(s) * size;
      ctx.moveTo(x0, size);
      ctx.lineTo(x0 + 80, 0);
      ctx.stroke();
    }
  }

  return makeSmoothRepeatingTexture(canvas, true);
}

function buildCenterEmblemTexture(theme) {
  const fl = theme.floor;
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const cx = size / 2;
  const cy = size / 2;
  const r = size * 0.44;

  ctx.strokeStyle = fl.emblemStroke;
  ctx.lineWidth = 8;
  ctx.beginPath();
  ctx.arc(cx, cy, r, 0, Math.PI * 2);
  ctx.stroke();

  ctx.strokeStyle = fl.emblemSoft;
  ctx.lineWidth = 4;
  ctx.beginPath();
  ctx.arc(cx, cy, r * 0.78, 0, Math.PI * 2);
  ctx.stroke();

  const style = fl.style;
  if (style === 'frost_fissure') {
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 5;
    ctx.beginPath();
    for (let k = 0; k < 6; k++) {
      const a = (k / 6) * Math.PI * 2;
      const vx = cx + Math.cos(a) * r * 0.74;
      const vy = cy + Math.sin(a) * r * 0.74;
      if (k === 0) ctx.moveTo(vx, vy);
      else ctx.lineTo(vx, vy);
    }
    ctx.closePath();
    ctx.stroke();
  } else if (style === 'astral_well') {
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 4;
    for (let k = 0; k < 24; k++) {
      const a = (k / 24) * Math.PI * 2;
      ctx.beginPath();
      ctx.moveTo(cx + Math.cos(a) * r * 0.80, cy + Math.sin(a) * r * 0.80);
      ctx.lineTo(cx + Math.cos(a) * r * 0.96, cy + Math.sin(a) * r * 0.96);
      ctx.stroke();
    }
    ctx.beginPath();
    ctx.ellipse(cx, cy, r * 0.76, r * 0.34, Math.PI / 6, 0, Math.PI * 2);
    ctx.stroke();
    ctx.beginPath();
    ctx.ellipse(cx, cy, r * 0.76, r * 0.34, -Math.PI / 6, 0, Math.PI * 2);
    ctx.stroke();
  } else {
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 5;
    ctx.beginPath();
    for (let k = 0; k < 8; k++) {
      const a = (k / 8) * Math.PI * 2 + Math.PI / 8;
      const rad = k % 2 === 0 ? r * 0.76 : r * 0.44;
      const vx = cx + Math.cos(a) * rad;
      const vy = cy + Math.sin(a) * rad;
      if (k === 0) ctx.moveTo(vx, vy);
      else ctx.lineTo(vx, vy);
    }
    ctx.closePath();
    ctx.stroke();
  }

  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  tex.minFilter = T.LinearMipmapLinearFilter;
  tex.magFilter = T.LinearFilter;
  tex.anisotropy = 8;
  return tex;
}

// ---------------------------------------------------------------------------
// Original Animated GLSL ShaderMaterial for Pits & Outer Sea / Abyss (y=-1.35)
// ---------------------------------------------------------------------------

function createHazardShaderMaterial(theme, initialRadius, initialPits = []) {
  const MAX_PITS = 8;
  const pitVecs = [];
  for (let i = 0; i < MAX_PITS; i++) {
    const p = initialPits[i];
    if (p) {
      const effR = p.kind === 'rect' ? Math.max(p.hx, p.hy) : p.r;
      pitVecs.push(new T.Vector4(p.x, p.y, Math.max(0.5, effR), 1.0));
    } else {
      pitVecs.push(new T.Vector4(0, 0, 1, 0));
    }
  }
  const fogCol = new T.Color(theme.hazard?.fogColor ?? theme.fog.color);

  return new T.ShaderMaterial({
    uniforms: {
      uTime: { value: 0 },
      uMode: { value: theme.shaderMode ?? 0 },
      uArenaRadius: { value: Math.max(8, initialRadius) },
      uFogColor: { value: fogCol },
      uPits: { value: pitVecs },
      uPitCount: { value: Math.min(MAX_PITS, initialPits.length) }
    },
    vertexShader: `
      varying vec3 vWorldPos;
      void main() {
        vec4 wp = modelMatrix * vec4(position, 1.0);
        vWorldPos = wp.xyz;
        gl_Position = projectionMatrix * viewMatrix * wp;
      }
    `,
    fragmentShader: `
      uniform float uTime;
      uniform float uMode;
      uniform float uArenaRadius;
      uniform vec3 uFogColor;
      uniform vec4 uPits[8];
      uniform int uPitCount;
      varying vec3 vWorldPos;

      float hash21(vec2 p) {
        p = fract(p * vec2(123.34, 456.21));
        p += dot(p, p + 45.32);
        return fract(p.x * p.y);
      }

      vec2 hash22(vec2 p) {
        float n = sin(dot(p, vec2(41.0, 289.0)));
        return fract(vec2(262144.0, 32768.0) * n);
      }

      float noise2(vec2 p) {
        vec2 i = floor(p);
        vec2 f = fract(p);
        vec2 u = f * f * (3.0 - 2.0 * f);
        float a = hash21(i);
        float b = hash21(i + vec2(1.0, 0.0));
        float c = hash21(i + vec2(0.0, 1.0));
        float d = hash21(i + vec2(1.0, 1.0));
        return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
      }

      mat2 rot2(float a) {
        float c = cos(a);
        float s = sin(a);
        return mat2(c, -s, s, c);
      }

      float fbm(vec2 p) {
        float v = 0.0;
        float a = 0.5;
        mat2 m = mat2(0.8, 0.6, -0.6, 0.8);
        for (int i = 0; i < 4; i++) {
          v += a * noise2(p);
          p = m * p * 2.03 + vec2(17.1, 31.7);
          a *= 0.5;
        }
        return v;
      }

      vec2 voronoi(vec2 x) {
        vec2 n = floor(x);
        vec2 f = fract(x);
        float md = 8.0;
        float md2 = 8.0;
        for (int j = -1; j <= 1; j++) {
          for (int i = -1; i <= 1; i++) {
            vec2 g = vec2(float(i), float(j));
            vec2 o = hash22(n + g);
            o = 0.5 + 0.42 * sin(uTime * 0.55 + 6.2831 * o);
            vec2 r = g + o - f;
            float d = dot(r, r);
            if (d < md) {
              md2 = md;
              md = d;
            } else if (d < md2) {
              md2 = d;
            }
          }
        }
        return vec2(sqrt(md), sqrt(md2) - sqrt(md));
      }

      void main() {
        vec2 p = vWorldPos.xz;
        float rWorld = length(p);

        // Compute nearest pit proximity for vortex pull & glowing upwelling
        float pitGlow = 0.0;
        vec2 pitSwirl = vec2(0.0);
        for (int i = 0; i < 8; i++) {
          if (i >= uPitCount) break;
          vec4 pit = uPits[i];
          vec2 d = p - pit.xy;
          float dist = length(d);
          float rNorm = dist / max(0.6, pit.z);
          float inside = 1.0 - smoothstep(0.0, 1.35, rNorm);
          pitGlow = max(pitGlow, inside);
          if (rNorm < 1.6) {
            float ang = (1.6 - rNorm) * 1.45;
            vec2 tang = vec2(-d.y, d.x) / max(0.35, dist);
            pitSwirl += tang * inside * 1.4;
          }
        }

        vec3 col = vec3(0.0);
        // Radial atmospheric outer-mist mask: keep vivid detail inside pits & near island rim, soften outer corners
        float outerMist = smoothstep(uArenaRadius + 2.0, uArenaRadius + 14.0, rWorld);
        float innerDetailMask = max(pitGlow, 1.0 - smoothstep(uArenaRadius + 1.2, uArenaRadius + 7.5, rWorld));

        if (uMode < 0.5) {
          // 0: EMBER CALDERA — Vivid molten magma inside carved pits; calm warm volcanic dusk-coral / charcoal haze outside
          vec2 flow = p * 0.34 + vec2(uTime * 0.08, -uTime * 0.06) + pitSwirl * 0.22;
          vec2 warp = vec2(fbm(flow + vec2(1.7, 9.2)), fbm(flow + vec2(8.3, 2.8) - uTime * 0.09));
          vec2 vor = voronoi(flow * 1.32 + (warp - 0.5) * 1.45);
          float crack = 1.0 - smoothstep(0.03, 0.24, vor.y);
          float subVein = smoothstep(0.56, 0.86, fbm(flow * 2.4 + warp * 1.8));
          float pulse = 0.85 + 0.15 * sin(uTime * 1.9 + warp.x * 6.0 + pitGlow * 2.0);

          vec3 slagDark = vec3(0.09, 0.05, 0.06);
          vec3 slagWarm = vec3(0.24, 0.08, 0.05);
          vec3 lavaRed = vec3(0.94, 0.24, 0.03);
          vec3 lavaGold = vec3(1.0, 0.66, 0.10);
          vec3 lavaCore = vec3(1.0, 0.92, 0.52);

          float pitHeatBoost = pitGlow * 0.30;
          float heat = clamp(crack * 0.96 + subVein * 0.42 + pitHeatBoost, 0.0, 1.0) * pulse;
          vec3 magmaCol = mix(slagDark, slagWarm, smoothstep(0.15, 0.55, warp.y));
          magmaCol = mix(magmaCol, lavaRed, smoothstep(0.18, 0.52, heat));
          magmaCol = mix(magmaCol, lavaGold, smoothstep(0.46, 0.80, heat));
          magmaCol = mix(magmaCol, lavaCore, smoothstep(0.76, 1.0, heat));

          // Calm misty volcanic dusk-coral / smoky charcoal abyss outside the island perimeter
          float hazeNoise = fbm(p * 0.085 + vec2(uTime * 0.025, -uTime * 0.018));
          vec3 duskCharcoal = vec3(0.20, 0.11, 0.12);
          vec3 duskCoral = vec3(0.40, 0.19, 0.17);
          vec3 outerHaze = mix(duskCharcoal, duskCoral, smoothstep(0.22, 0.82, hazeNoise));
          float rimEmberGlow = (1.0 - smoothstep(uArenaRadius - 0.5, uArenaRadius + 3.2, rWorld)) * 0.35;
          outerHaze += vec3(0.58, 0.22, 0.08) * rimEmberGlow * (0.65 + 0.35 * hazeNoise);

          float outerCalderaFade = smoothstep(uArenaRadius + 0.6, uArenaRadius + 4.8, rWorld);
          outerCalderaFade *= (1.0 - pitGlow);
          col = mix(magmaCol, outerHaze, clamp(outerCalderaFade, 0.0, 1.0));
          col = mix(col, mix(uFogColor, outerHaze, 0.45), outerMist * 0.72);
        } else if (uMode < 1.5) {
          // 1: EMERALD COAST — Sunlit Mediterranean turquoise/emerald sea with drifting water caustics
          vec2 uv1 = p * 0.26 + vec2(uTime * 0.14, uTime * 0.09);
          vec2 uv2 = p * 0.34 + vec2(-uTime * 0.11, uTime * 0.13);
          vec2 v1 = voronoi(uv1);
          vec2 v2 = voronoi(uv2 + vec2(3.4, 7.1));
          float caustic = smoothstep(0.26, 0.02, v1.y) * 0.65 + smoothstep(0.24, 0.02, v2.y) * 0.55;
          float waves = fbm(p * 0.18 + vec2(uTime * 0.07, -uTime * 0.05));
          float shallow = 1.0 - smoothstep(uArenaRadius * 0.55, uArenaRadius * 1.45, rWorld);

          vec3 deepSea = vec3(0.06, 0.34, 0.49);
          vec3 midSea = vec3(0.10, 0.55, 0.60);
          vec3 shallowSea = vec3(0.18, 0.74, 0.68);
          vec3 causticCol = vec3(0.74, 0.98, 0.95);

          col = mix(deepSea, midSea, clamp(waves * 0.75 + 0.25, 0.0, 1.0));
          col = mix(col, shallowSea, clamp(shallow * 0.75 + pitGlow * 0.35, 0.0, 1.0));
          col += causticCol * caustic * (0.28 + shallow * 0.22) * (0.18 + 0.82 * innerDetailMask);
          // Crisp sparkling sunlit wave crests near the hero islands
          float glint = smoothstep(0.78, 0.95, fbm(p * 0.75 + vec2(uTime * 0.35, -uTime * 0.22)));
          col += vec3(0.95, 0.99, 1.0) * glint * 0.24 * innerDetailMask;

          vec3 seaMist = mix(vec3(0.19, 0.56, 0.66), uFogColor, 0.45);
          col = mix(col, seaMist, outerMist * 0.78);
        } else if (uMode < 2.5) {
          // 2: JADE GARDEN — Luminous teal-jade swirling spirit mist
          vec2 sw = rot2(uTime * 0.08) * (p * 0.22) + pitSwirl * 0.35;
          float n1 = fbm(sw + vec2(uTime * 0.10, -uTime * 0.08));
          float n2 = fbm(sw * 1.65 + vec2(n1 * 1.6, -n1 * 1.2) - vec2(uTime * 0.07));
          float ribbon = smoothstep(0.32, 0.82, n2);
          float wisp = smoothstep(0.62, 0.92, fbm(p * 0.48 + vec2(n2 * 2.0, uTime * 0.16)));

          vec3 abyss = vec3(0.03, 0.14, 0.15);
          vec3 jadeDeep = vec3(0.06, 0.34, 0.30);
          vec3 jadeGlow = vec3(0.18, 0.72, 0.58);
          vec3 spiritMint = vec3(0.72, 0.98, 0.86);

          col = mix(abyss, jadeDeep, clamp(n1 * 1.1, 0.0, 1.0));
          col = mix(col, jadeGlow, ribbon * (0.72 + pitGlow * 0.28) * (0.35 + 0.65 * innerDetailMask));
          col = mix(col, spiritMint, wisp * (0.55 + pitGlow * 0.45) * innerDetailMask);

          vec3 jadeMist = mix(vec3(0.13, 0.36, 0.34), uFogColor, 0.50);
          col = mix(col, jadeMist, outerMist * 0.80);
        } else if (uMode < 3.5) {
          // 3: FROST FISSURE — Deep aurora-lit glacial crevasse (sapphire -> teal -> pale violet)
          vec2 q = p * 0.24;
          float nA = fbm(q + vec2(uTime * 0.08, -uTime * 0.05));
          float curtain = sin(p.x * 0.28 + p.y * 0.18 + nA * 4.5 + uTime * 0.65) * 0.5 + 0.5;
          float curtain2 = sin(p.x * 0.16 - p.y * 0.30 + nA * 3.2 - uTime * 0.48) * 0.5 + 0.5;
          vec2 iceV = voronoi(p * 0.40 + vec2(0.0, uTime * 0.03));
          float iceCrack = (1.0 - smoothstep(0.015, 0.10, iceV.y)) * innerDetailMask;

          vec3 abyssBlue = vec3(0.05, 0.12, 0.26);
          vec3 sapphire = vec3(0.10, 0.36, 0.72);
          vec3 auroraTeal = vec3(0.18, 0.84, 0.84);
          vec3 auroraViolet = vec3(0.56, 0.38, 0.92);

          col = mix(abyssBlue, sapphire, clamp(nA * 0.9 + 0.2, 0.0, 1.0));
          col = mix(col, auroraTeal, smoothstep(0.40, 0.92, curtain) * (0.56 + pitGlow * 0.30) * (0.32 + 0.68 * innerDetailMask));
          col = mix(col, auroraViolet, smoothstep(0.45, 0.95, curtain2) * 0.44 * (0.35 + 0.65 * innerDetailMask));
          col += vec3(0.75, 0.96, 1.0) * iceCrack * 0.36;

          vec3 frostMist = mix(vec3(0.14, 0.31, 0.47), uFogColor, 0.52);
          col = mix(col, frostMist, outerMist * 0.82);
        } else if (uMode < 4.5) {
          // 4: SUN COLOSSEUM — Deep canyon golden-amber sand vortex / twilight chasm
          vec2 sp = p * 0.25 + pitSwirl * 0.48;
          float angle = rWorld > 1e-5 ? atan(p.y, p.x) : 0.0;
          float spiral = fbm(sp + vec2(cos(angle + uTime * 0.22), sin(angle + uTime * 0.22)) * 0.85);
          float streaks = fbm(vec2(sp.x * 1.9 + uTime * 0.18, sp.y * 0.95 + spiral * 2.1));

          vec3 chasmDark = vec3(0.20, 0.09, 0.06);
          vec3 canyonRust = vec3(0.58, 0.27, 0.11);
          vec3 amberSand = vec3(0.92, 0.62, 0.22);
          vec3 sunGold = vec3(1.0, 0.86, 0.48);

          col = mix(chasmDark, canyonRust, clamp(spiral * 1.15, 0.0, 1.0));
          col = mix(col, amberSand, smoothstep(0.32, 0.78, streaks) * (0.75 + pitGlow * 0.25) * (0.30 + 0.70 * innerDetailMask));
          col = mix(col, sunGold, smoothstep(0.68, 0.95, streaks) * (0.45 + pitGlow * 0.35) * innerDetailMask);

          vec3 desertMist = mix(vec3(0.56, 0.33, 0.19), uFogColor, 0.48);
          col = mix(col, desertMist, outerMist * 0.80);
        } else {
          // 5: ASTRAL WELL — Cosmic starlight nebula vortex with twinkling stars & violet-gold dust
          float baseAng = rWorld > 1e-5 ? atan(p.y, p.x) : 0.0;
          float ang = baseAng + uTime * 0.14 - 0.12 * rWorld;
          vec2 swirlP = vec2(cos(ang), sin(ang)) * rWorld * 0.18 + pitSwirl * 0.32;
          float neb1 = fbm(swirlP * 1.4 + vec2(uTime * 0.06, -uTime * 0.05));
          float neb2 = fbm(p * 0.22 - vec2(neb1 * 1.5, uTime * 0.07));

          vec3 voidCol = vec3(0.03, 0.03, 0.10);
          vec3 indigoNeb = vec3(0.18, 0.13, 0.44);
          vec3 violetNeb = vec3(0.48, 0.24, 0.78);
          vec3 goldDust = vec3(0.98, 0.78, 0.34);

          col = mix(voidCol, indigoNeb, smoothstep(0.20, 0.75, neb1));
          col = mix(col, violetNeb, smoothstep(0.38, 0.85, neb2) * (0.70 + pitGlow * 0.30) * (0.35 + 0.65 * innerDetailMask));
          col = mix(col, goldDust, smoothstep(0.64, 0.94, neb1 * neb2 * 1.55) * (0.55 + pitGlow * 0.45) * (0.25 + 0.75 * innerDetailMask));

          // Multi-layer twinkling starfield
          vec2 starGrid1 = p * 0.85 + vec2(uTime * 0.03, -uTime * 0.02);
          vec2 id1 = floor(starGrid1);
          vec2 f1 = fract(starGrid1) - 0.5;
          vec2 rnd1 = hash22(id1);
          float d1 = length(f1 - (rnd1 - 0.5) * 0.65);
          float tw1 = 0.55 + 0.45 * sin(uTime * 3.2 + rnd1.x * 40.0);
          float star1 = smoothstep(0.11, 0.01, d1) * step(0.62, rnd1.y) * tw1;

          vec2 starGrid2 = p * 1.65 - vec2(uTime * 0.04, uTime * 0.03);
          vec2 id2 = floor(starGrid2);
          vec2 f2 = fract(starGrid2) - 0.5;
          vec2 rnd2 = hash22(id2 + 19.7);
          float d2 = length(f2 - (rnd2 - 0.5) * 0.70);
          float tw2 = 0.5 + 0.5 * sin(uTime * 4.5 + rnd2.y * 55.0);
          float star2 = smoothstep(0.09, 0.01, d2) * step(0.72, rnd2.x) * tw2;

          float starFade = 0.25 + 0.75 * innerDetailMask;
          col += mix(vec3(0.84, 0.90, 1.0), vec3(1.0, 0.92, 0.58), rnd1.x) * star1 * 1.25 * starFade;
          col += vec3(0.92, 0.86, 1.0) * star2 * 0.85 * starFade;

          vec3 astralMist = mix(vec3(0.09, 0.08, 0.24), uFogColor, 0.55);
          col = mix(col, astralMist, outerMist * 0.78);
        }

        // Far-horizon atmospheric blend into biome fog
        float fogFade = smoothstep(uArenaRadius + 14.0, uArenaRadius + 48.0, rWorld);
        col = mix(col, uFogColor, clamp(fogFade, 0.0, 1.0));
        gl_FragColor = vec4(col, 1.0);
      }
    `
  });
}

// ---------------------------------------------------------------------------
// Carved-Pit ExtrudeGeometry, Hollow Rocky Cliff Skirts & Diorama Helpers
// ---------------------------------------------------------------------------

function applyBridgeDeckUVs(geo, len, h, wid, lenTileMeters = 2.8) {
  const pos = geo.attributes.position;
  const norm = geo.attributes.normal;
  const uv = geo.attributes.uv;
  for (let i = 0; i < pos.count; i++) {
    if (Math.abs(norm.getY(i)) > 0.5) {
      const u = (pos.getX(i) + len * 0.5) / lenTileMeters;
      const v = (pos.getZ(i) + wid * 0.5) / Math.max(0.2, wid);
      uv.setXY(i, u, v);
    } else {
      const horiz = Math.abs(norm.getX(i)) > 0.5 ? (pos.getZ(i) + wid * 0.5) : (pos.getX(i) + len * 0.5);
      const v = clamp((pos.getY(i) + h * 0.5) / Math.max(0.05, h), 0, 1);
      uv.setXY(i, horiz / lenTileMeters, v);
    }
  }
  uv.needsUpdate = true;
}

function makeCircleContourPoints(cx, cy, r, segs = 56, organicAmp = 0, seed = 1) {
  const pts = [];
  for (let i = 0; i < segs; i++) {
    const a = (i / segs) * Math.PI * 2;
    const ripple = organicAmp > 0
      ? (Math.sin(a * 5 + seed) * 0.55 + Math.cos(a * 9 - seed * 1.7) * 0.45) * organicAmp
      : 0;
    const rad = Math.max(0.12, r + ripple);
    pts.push([cx + Math.cos(a) * rad, cy + Math.sin(a) * rad]);
  }
  return pts;
}

function makeRoundedRectContourPoints(hx, hy, cornerR, segsPerCorner = 6) {
  const cr = clamp(cornerR, 0.04, Math.min(hx, hy) * 0.85);
  const ix = Math.max(0, hx - cr);
  const iy = Math.max(0, hy - cr);
  const corners = [
    { cx: ix, cy: iy, a0: 0, a1: Math.PI * 0.5 },
    { cx: -ix, cy: iy, a0: Math.PI * 0.5, a1: Math.PI },
    { cx: -ix, cy: -iy, a0: Math.PI, a1: Math.PI * 1.5 },
    { cx: ix, cy: -iy, a0: Math.PI * 1.5, a1: Math.PI * 2 }
  ];
  const pts = [];
  for (let c = 0; c < 4; c++) {
    const cn = corners[c];
    for (let s = 0; s <= segsPerCorner; s++) {
      if (c > 0 && s === 0) continue;
      const a = lerp(cn.a0, cn.a1, s / segsPerCorner);
      pts.push([cn.cx + Math.cos(a) * cr, cn.cy + Math.sin(a) * cr]);
    }
  }
  return pts;
}

function signedPolyArea2D(pts) {
  let area = 0;
  for (let i = 0; i < pts.length; i++) {
    const j = (i + 1) % pts.length;
    area += pts[i][0] * pts[j][1] - pts[j][0] * pts[i][1];
  }
  return area * 0.5;
}

function pointInPoly2D(px, py, poly) {
  let inside = false;
  for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    const xi = poly[i][0], yi = poly[i][1];
    const xj = poly[j][0], yj = poly[j][1];
    if (((yi > py) !== (yj > py)) && (px < ((xj - xi) * (py - yi)) / (yj - yi + 1e-12) + xi)) {
      inside = !inside;
    }
  }
  return inside;
}

function distToPolyEdges2D(px, py, poly) {
  let minD2 = Infinity;
  for (let i = 0; i < poly.length; i++) {
    const j = (i + 1) % poly.length;
    const ax = poly[i][0], ay = poly[i][1];
    const bx = poly[j][0], by = poly[j][1];
    const dx = bx - ax, dy = by - ay;
    const lenSq = dx * dx + dy * dy;
    const t = lenSq > 1e-10 ? clamp(((px - ax) * dx + (py - ay) * dy) / lenSq, 0, 1) : 0;
    const qx = ax + dx * t;
    const qy = ay + dy * t;
    const d2 = (px - qx) * (px - qx) + (py - qy) * (py - qy);
    if (d2 < minD2) minD2 = d2;
  }
  return Math.sqrt(minD2);
}

function holeFitsCleanly(holePts, outerPoly, existingHoles, outerMargin = 0.14, holeMargin = 0.10) {
  for (let i = 0; i < holePts.length; i++) {
    const [px, py] = holePts[i];
    if (!pointInPoly2D(px, py, outerPoly)) return false;
    if (distToPolyEdges2D(px, py, outerPoly) < outerMargin) return false;
    for (let h = 0; h < existingHoles.length; h++) {
      if (pointInPoly2D(px, py, existingHoles[h])) return false;
      if (distToPolyEdges2D(px, py, existingHoles[h]) < holeMargin) return false;
    }
  }
  for (let h = 0; h < existingHoles.length; h++) {
    for (let i = 0; i < existingHoles[h].length; i++) {
      if (pointInPoly2D(existingHoles[h][i][0], existingHoles[h][i][1], holePts)) return false;
    }
  }
  return true;
}

function buildPitShapePointsInPlatform(pit, pf, bevelPad = 0) {
  const iux = pf.kind === 'rect' ? pf.ux : 1;
  const iuy = pf.kind === 'rect' ? pf.uy : 0;
  // Convert world (wx, wz) -> platform local (lx, lz) -> THREE.Shape (sx = lx, sy = -lz)
  const worldToShape = (wx, wz) => {
    const dx = wx - pf.x;
    const dz = wz - pf.y;
    const lx = dx * iux + dz * iuy;
    const lz = -dx * iuy + dz * iux;
    return [lx, -lz];
  };

  let pts;
  if (pit.kind === 'rect') {
    const hx = Math.max(0.2, pit.hx + bevelPad);
    const hy = Math.max(0.2, pit.hy + bevelPad);
    const cr = Math.min(0.42, hx * 0.28, hy * 0.28);
    const localPts = makeRoundedRectContourPoints(hx, hy, cr, 5);
    pts = localPts.map(([px, pz]) => {
      const wx = pit.x + pit.ux * px - pit.uy * pz;
      const wz = pit.y + pit.uy * px + pit.ux * pz;
      return worldToShape(wx, wz);
    });
  } else {
    const r = Math.max(0.25, pit.r + bevelPad);
    const segs = 36;
    pts = [];
    for (let i = 0; i < segs; i++) {
      const a = (i / segs) * Math.PI * 2;
      pts.push(worldToShape(pit.x + Math.cos(a) * r, pit.y + Math.sin(a) * r));
    }
  }

  // Holes in THREE.Shape must be CW (negative signed area in 2D shape space)
  if (signedPolyArea2D(pts) > 0) pts.reverse();
  return pts;
}

function buildCarvedIslandGeometry(pf, allPits, seed, opts = {}) {
  const bevelSize = opts.bevelSize ?? 0.24;
  const bevelThickness = opts.bevelThickness ?? 0.24;
  const bevelSegments = opts.bevelSegments ?? 3;
  const depth = opts.depth ?? 1.8;
  const topTileMeters = opts.topTileMeters ?? 6.2;
  const sideTileMeters = opts.sideTileMeters ?? 3.8;

  // Slightly inset outer contour so beveled lip matches exact physics bounds
  const outerInset = bevelSize * 0.56;
  let outerPts;
  if (pf.kind === 'circle') {
    const rOuter = Math.max(0.42, pf.r - outerInset);
    const segs = clamp(Math.round(pf.r * 7.5), 44, 72);
    outerPts = makeCircleContourPoints(0, 0, rOuter, segs, Math.min(0.035, rOuter * 0.006), seed);
  } else {
    const hxOuter = Math.max(0.32, pf.hx - outerInset);
    const hyOuter = Math.max(0.32, pf.hy - outerInset);
    const cr = Math.min(0.68, hxOuter * 0.24, hyOuter * 0.24);
    outerPts = makeRoundedRectContourPoints(hxOuter, hyOuter, cr, 6);
  }
  if (signedPolyArea2D(outerPts) < 0) outerPts.reverse(); // Outer shape must be CCW

  const shape = new T.Shape();
  outerPts.forEach(([sx, sy], idx) => (idx === 0 ? shape.moveTo(sx, sy) : shape.lineTo(sx, sy)));
  shape.closePath();

  const acceptedHoles = [];
  const carvedPitIndices = [];
  if (Array.isArray(allPits) && allPits.length > 0) {
    for (let pi = 0; pi < allPits.length; pi++) {
      const pit = allPits[pi];
      // Outset hole by bevelSize * 0.72 so the inward bevel rim lands right on the exact physics pit edge
      let hPts = buildPitShapePointsInPlatform(pit, pf, bevelSize * 0.72);
      let ok = holeFitsCleanly(hPts, outerPts, acceptedHoles, 0.14, 0.10);
      if (!ok) {
        hPts = buildPitShapePointsInPlatform(pit, pf, 0.04);
        ok = holeFitsCleanly(hPts, outerPts, acceptedHoles, 0.08, 0.06);
      }
      if (!ok) continue;
      const path = new T.Path();
      hPts.forEach(([sx, sy], idx) => (idx === 0 ? path.moveTo(sx, sy) : path.lineTo(sx, sy)));
      path.closePath();
      shape.holes.push(path);
      acceptedHoles.push(hPts);
      carvedPitIndices.push(pi);
    }
  }

  const geo = new T.ExtrudeGeometry(shape, {
    depth,
    bevelEnabled: true,
    bevelThickness,
    bevelSize,
    bevelSegments,
    curveSegments: 1
  });

  // Rotate (sx, sy, sz) -> (sx, sz, -sy) and align walkable top cap cleanly to Y = 0
  geo.rotateX(-Math.PI / 2);
  geo.translate(0, -(depth + bevelThickness), 0);
  geo.computeVertexNormals();

  // Remap UVs smoothly: top cap uses world-aligned planar UVs; cliff/pit bevels & walls use continuous vertical v in [0..1]
  const pos = geo.attributes.position;
  const norm = geo.attributes.normal;
  const uv = geo.attributes.uv;
  const totalH = depth + 2 * bevelThickness;
  for (let i = 0; i < pos.count; i++) {
    const ny = norm.getY(i);
    const vx = pos.getX(i);
    const vy = pos.getY(i);
    const vz = pos.getZ(i);
    if (ny > 0.65) {
      uv.setXY(i, (vx + pf.x) / topTileMeters + 0.5, (vz + pf.y) / topTileMeters + 0.5);
    } else {
      const uWorld = uv.getX(i) / sideTileMeters;
      const vNorm = clamp((vy + totalH) / Math.max(0.1, totalH), 0, 1);
      uv.setXY(i, uWorld, vNorm);
    }
  }
  uv.needsUpdate = true;

  return { geo, outerPts, carvedPitIndices };
}

function buildOuterCliffSkirtGeometry(pf, topY, botY, seed, colTop, colBot) {
  // Hollow tapered rocky skirt along the OUTER perimeter ONLY — leaves carved interior pits 100% open!
  let basePts;
  if (pf.kind === 'circle') {
    const segs = clamp(Math.round(pf.r * 4.2), 20, 36);
    basePts = makeCircleContourPoints(0, 0, pf.r + 0.04, segs, 0, seed);
  } else {
    const cr = Math.min(0.68, pf.hx * 0.24, pf.hy * 0.24);
    basePts = makeRoundedRectContourPoints(pf.hx + 0.04, pf.hy + 0.04, cr, 4);
  }
  if (signedPolyArea2D(basePts) < 0) basePts.reverse();
  // Convert shape (sx, sy) -> local 3D (x = sx, z = -sy), CCW when viewed from +Y
  const ringXZ = basePts.map(([sx, sy]) => [sx, -sy]);
  const count = ringXZ.length;

  function makeRing(y, scale, jitterAmp, rSeed) {
    return ringXZ.map(([bx, bz], i) => {
      const jx = jitterAmp ? (hash01(rSeed + i * 19) - 0.5) * jitterAmp : 0;
      const jz = jitterAmp ? (hash01(rSeed + i * 31) - 0.5) * jitterAmp : 0;
      const jy = jitterAmp ? (hash01(rSeed + i * 47) - 0.5) * jitterAmp * 0.35 : 0;
      return [bx * scale + jx, y + jy, bz * scale + jz];
    });
  }

  const r0 = makeRing(topY, 0.995, 0.04, seed * 3);
  const r1 = makeRing(lerp(topY, botY, 0.36), 1.03, 0.18, seed * 11);
  const r2 = makeRing(lerp(topY, botY, 0.72), 0.96, 0.22, seed * 23);
  const r3 = makeRing(botY, 0.86, 0.16, seed * 37);

  const cMid1 = colTop.clone().lerp(colBot, 0.36);
  const cMid2 = colTop.clone().lerp(colBot, 0.72);
  const positions = [];
  const colors = [];
  const tmpC = new T.Color();

  function pushTri(a, b, c, ca, cb, cc, triSeed) {
    const shade = 0.91 + hash01(triSeed) * 0.18;
    positions.push(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
    for (const col of [ca, cb, cc]) {
      tmpC.copy(col).multiplyScalar(shade);
      colors.push(tmpC.r, tmpC.g, tmpC.b);
    }
  }

  function pushStrip(upper, lower, cu, cl, stripSeed) {
    for (let i = 0; i < count; i++) {
      const j = (i + 1) % count;
      pushTri(upper[i], lower[i], upper[j], cu, cl, cu, stripSeed + i * 13);
      pushTri(upper[j], lower[i], lower[j], cu, cl, cl, stripSeed + i * 13 + 7);
    }
  }

  pushStrip(r0, r1, colTop, cMid1, seed * 101);
  pushStrip(r1, r2, cMid1, cMid2, seed * 211);
  pushStrip(r2, r3, cMid2, colBot, seed * 307);

  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(positions, 3));
  geo.setAttribute('color', new T.Float32BufferAttribute(colors, 3));
  geo.computeVertexNormals();
  return geo;
}

function buildContourRingGeometry(outerPts2D, innerPts2D) {
  const oPts = outerPts2D.slice();
  const iPts = innerPts2D.slice();
  if (signedPolyArea2D(oPts) < 0) oPts.reverse();
  if (signedPolyArea2D(iPts) > 0) iPts.reverse();
  const shape = new T.Shape();
  oPts.forEach(([x, y], idx) => (idx === 0 ? shape.moveTo(x, y) : shape.lineTo(x, y)));
  shape.closePath();
  const hole = new T.Path();
  iPts.forEach(([x, y], idx) => (idx === 0 ? hole.moveTo(x, y) : hole.lineTo(x, y)));
  hole.closePath();
  shape.holes.push(hole);
  const geo = new T.ShapeGeometry(shape);
  geo.rotateX(-Math.PI / 2);
  return geo;
}

function buildPitRingGeometry(pit, innerOffset, outerOffset) {
  if (pit.kind === 'rect') {
    const crIn = Math.min(0.42, Math.max(0.08, pit.hx + innerOffset) * 0.28, Math.max(0.08, pit.hy + innerOffset) * 0.28);
    const crOut = Math.min(0.48, (pit.hx + outerOffset) * 0.28, (pit.hy + outerOffset) * 0.28);
    const oPts = makeRoundedRectContourPoints(pit.hx + outerOffset, pit.hy + outerOffset, crOut, 5);
    const iPts = makeRoundedRectContourPoints(Math.max(0.1, pit.hx + innerOffset), Math.max(0.1, pit.hy + innerOffset), crIn, 5);
    return buildContourRingGeometry(oPts, iPts);
  }
  const rIn = Math.max(0.12, pit.r + innerOffset);
  const rOut = Math.max(rIn + 0.05, pit.r + outerOffset);
  const geo = new T.RingGeometry(rIn, rOut, 48);
  geo.rotateX(-Math.PI / 2);
  return geo;
}

function buildClippedPitRingGeometry(pit, innerOffset, outerOffset, bridgePlatforms = []) {
  if (!Array.isArray(bridgePlatforms) || bridgePlatforms.length === 0) {
    return buildPitRingGeometry(pit, innerOffset, outerOffset);
  }

  let inPtsXZ = [];
  let outPtsXZ = [];
  if (pit.kind === 'rect') {
    const crIn = Math.min(0.42, Math.max(0.08, pit.hx + innerOffset) * 0.28, Math.max(0.08, pit.hy + innerOffset) * 0.28);
    const crOut = Math.min(0.48, (pit.hx + outerOffset) * 0.28, (pit.hy + outerOffset) * 0.28);
    const rawIn = makeRoundedRectContourPoints(Math.max(0.1, pit.hx + innerOffset), Math.max(0.1, pit.hy + innerOffset), crIn, 8);
    const rawOut = makeRoundedRectContourPoints(pit.hx + outerOffset, pit.hy + outerOffset, crOut, 8);
    if (signedPolyArea2D(rawIn) < 0) rawIn.reverse();
    if (signedPolyArea2D(rawOut) < 0) rawOut.reverse();
    const nBase = Math.min(rawIn.length, rawOut.length);
    for (let i = 0; i < nBase; i++) {
      const j = (i + 1) % nBase;
      const segLen = Math.hypot(rawOut[j][0] - rawOut[i][0], rawOut[j][1] - rawOut[i][1]);
      const sub = clamp(Math.ceil(segLen / 0.22), 1, 24);
      for (let s = 0; s < sub; s++) {
        const u = s / sub;
        inPtsXZ.push([lerp(rawIn[i][0], rawIn[j][0], u), -lerp(rawIn[i][1], rawIn[j][1], u)]);
        outPtsXZ.push([lerp(rawOut[i][0], rawOut[j][0], u), -lerp(rawOut[i][1], rawOut[j][1], u)]);
      }
    }
  } else {
    const rIn = Math.max(0.12, pit.r + innerOffset);
    const rOut = Math.max(rIn + 0.05, pit.r + outerOffset);
    const segs = clamp(Math.round((2 * Math.PI * rOut) / 0.22), 64, 180);
    for (let i = 0; i < segs; i++) {
      const a = (i / segs) * Math.PI * 2;
      const ca = Math.cos(a);
      const sa = Math.sin(a);
      inPtsXZ.push([ca * rIn, -sa * rIn]);
      outPtsXZ.push([ca * rOut, -sa * rOut]);
    }
  }

  const iux = pit.kind === 'rect' ? pit.ux : 1;
  const iuy = pit.kind === 'rect' ? pit.uy : 0;
  const coveredByBridge = (lx, lz) => {
    const wx = pit.x + iux * lx - iuy * lz;
    const wz = pit.y + iuy * lx + iux * lz;
    for (let b = 0; b < bridgePlatforms.length; b++) {
      if (isPointOnPlatform(wx, wz, bridgePlatforms[b], 0.08)) return true;
    }
    return false;
  };

  const positions = [];
  const count = inPtsXZ.length;
  for (let i = 0; i < count; i++) {
    const j = (i + 1) % count;
    const midLx = 0.25 * (inPtsXZ[i][0] + inPtsXZ[j][0] + outPtsXZ[i][0] + outPtsXZ[j][0]);
    const midLz = 0.25 * (inPtsXZ[i][1] + inPtsXZ[j][1] + outPtsXZ[i][1] + outPtsXZ[j][1]);
    if (coveredByBridge(midLx, midLz)) continue;

    const ax = inPtsXZ[i][0], az = inPtsXZ[i][1];
    const bx = outPtsXZ[i][0], bz = outPtsXZ[i][1];
    const cx = outPtsXZ[j][0], cz = outPtsXZ[j][1];
    const dx = inPtsXZ[j][0], dz = inPtsXZ[j][1];
    positions.push(
      ax, 0, az, bx, 0, bz, cx, 0, cz,
      ax, 0, az, cx, 0, cz, dx, 0, dz
    );
  }

  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(positions, 3));
  geo.computeVertexNormals();
  return geo;
}

function buildPlatformContactCollarGeometry(pf, innerOffset, outerOffset) {
  if (pf.kind === 'rect') {
    const crOut = Math.min(0.74, (pf.hx + outerOffset) * 0.25, (pf.hy + outerOffset) * 0.25);
    const crIn = Math.min(0.64, Math.max(0.12, pf.hx + innerOffset) * 0.25, Math.max(0.12, pf.hy + innerOffset) * 0.25);
    const oPts = makeRoundedRectContourPoints(pf.hx + outerOffset, pf.hy + outerOffset, crOut, 5);
    const iPts = makeRoundedRectContourPoints(Math.max(0.15, pf.hx + innerOffset), Math.max(0.15, pf.hy + innerOffset), crIn, 5);
    return buildContourRingGeometry(oPts, iPts);
  }
  const rIn = Math.max(0.15, pf.r + innerOffset);
  const rOut = Math.max(rIn + 0.08, pf.r + outerOffset);
  const geo = new T.RingGeometry(rIn, rOut, 52);
  geo.rotateX(-Math.PI / 2);
  return geo;
}

function minDistToOrigin(pf) {
  if (pf.kind === 'circle') {
    return Math.max(0, Math.hypot(pf.x, pf.y) - pf.r);
  }
  const dx = -pf.x;
  const dz = -pf.y;
  const lx = dx * pf.ux + dz * pf.uy;
  const lz = -dx * pf.uy + dz * pf.ux;
  const clx = clamp(lx, -pf.hx, pf.hx);
  const clz = clamp(lz, -pf.hy, pf.hy);
  return Math.hypot(lx - clx, lz - clz);
}

function isPointOnPlatform(px, pz, pf, pad = 0.25) {
  if (pf.kind === 'circle') {
    return Math.hypot(px - pf.x, pz - pf.y) <= pf.r + pad;
  }
  const dx = px - pf.x;
  const dz = pz - pf.y;
  const lx = dx * pf.ux + dz * pf.uy;
  const lz = -dx * pf.uy + dz * pf.ux;
  return Math.abs(lx) <= pf.hx + pad && Math.abs(lz) <= pf.hy + pad;
}

function platformsOverlap(a, b, pad = 0.2) {
  if (a.kind === 'circle' && b.kind === 'circle') {
    return Math.hypot(a.x - b.x, a.y - b.y) < a.r + b.r + pad;
  }
  const sampleOverlap = (src, dst) => {
    if (isPointOnPlatform(src.x, src.y, dst, pad)) return true;
    if (src.kind === 'circle') {
      for (let k = 0; k < 16; k++) {
        const ang = (k / 16) * Math.PI * 2;
        if (isPointOnPlatform(src.x + Math.cos(ang) * src.r, src.y + Math.sin(ang) * src.r, dst, pad)) {
          return true;
        }
      }
      return false;
    }
    const pts = [
      [-1, -1], [0, -1], [1, -1],
      [-1, 0], [1, 0],
      [-1, 1], [0, 1], [1, 1]
    ];
    for (let k = 0; k < pts.length; k++) {
      const lx = pts[k][0] * src.hx;
      const lz = pts[k][1] * src.hy;
      const wx = src.x + src.ux * lx - src.uy * lz;
      const wz = src.y + src.uy * lx + src.ux * lz;
      if (isPointOnPlatform(wx, wz, dst, pad)) return true;
    }
    return false;
  };
  return sampleOverlap(a, b) || sampleOverlap(b, a);
}

// ---------------------------------------------------------------------------
// Diorama Atmosphere: Animated GLSL Hazard Plane, Upward Pit Lights & Motes
// ---------------------------------------------------------------------------

function buildSkyAtmosphere(group, initialRadius, theme, initialPits = []) {
  const textures = [];
  const ownedGeos = [];
  const ownedMats = [];
  const atm = theme.atmosphere || {};

  // 1. Continuous animated GLSL hazard shader plane at y = -1.35 (visible through every carved pit & outer abyss!)
  const hazardMat = createHazardShaderMaterial(theme, initialRadius, initialPits);
  const hazardGeo = new T.PlaneGeometry(340, 340, 1, 1);
  const hazardMesh = new T.Mesh(hazardGeo, hazardMat);
  hazardMesh.rotation.x = -Math.PI / 2;
  hazardMesh.position.y = -1.35;
  group.add(hazardMesh);
  ownedGeos.push(hazardGeo);
  ownedMats.push(hazardMat);

  // 2. Subtle upward warm/cool pit & abyss bounce PointLights so carved bevel lips glow richly
  const pitLights = [];
  const lt = theme.lights || {};
  if (lt.pitLightIntensity > 0) {
    const lightPositions = [];
    if (Array.isArray(initialPits) && initialPits.length > 0) {
      for (let i = 0; i < Math.min(4, initialPits.length); i++) {
        lightPositions.push([initialPits[i].x, -0.72, initialPits[i].y]);
      }
    } else {
      lightPositions.push([0, -1.1, 0]);
    }
    const perLightInt = lt.pitLightIntensity / Math.max(1, Math.sqrt(lightPositions.length));
    for (let i = 0; i < lightPositions.length; i++) {
      const [lx, ly, lz] = lightPositions[i];
      const pl = new T.PointLight(lt.pitLightColor, perLightInt, lt.pitLightDistance ?? 12.0, 1.55);
      pl.position.set(lx, ly, lz);
      group.add(pl);
      pitLights.push({ light: pl, baseIntensity: perLightInt, phase: i * 1.7 });
    }
  }

  // 3. Optional Arctic aurora sky ribbons (frost_fissure)
  const auroraRibbons = [];
  if (atm.auroraRibbons) {
    const ribbonSpecs = [
      { radius: 58, y: 12, height: 11, arcStart: -Math.PI * 0.88, arcSpan: Math.PI * 0.76, colA: 0x34f5c5, colB: 0x38bdf8, opacity: 0.34, phase: 0.0 },
      { radius: 66, y: 16, height: 12, arcStart: -Math.PI * 0.74, arcSpan: Math.PI * 0.56, colA: 0x67e8f9, colB: 0xa78bfa, opacity: 0.26, phase: 2.1 }
    ];
    for (const sp of ribbonSpecs) {
      const segs = 32;
      const geo = new T.PlaneGeometry(1, sp.height, segs, 1);
      const pos = geo.attributes.position;
      const basePts = [];
      const cols = new Float32Array(pos.count * 3);
      const cA = new T.Color(sp.colA);
      const cB = new T.Color(sp.colB);
      const tmpC = new T.Color();
      for (let i = 0; i < pos.count; i++) {
        const u = pos.getX(i) + 0.5;
        const v = pos.getY(i) / sp.height + 0.5;
        const a = sp.arcStart + u * sp.arcSpan;
        const bx = Math.cos(a) * sp.radius;
        const bz = Math.sin(a) * sp.radius;
        const by = sp.y + (v - 0.5) * sp.height;
        pos.setXYZ(i, bx, by, bz);
        basePts.push({ a, bx, by, bz, u, v });
        const fadeEdge = Math.sin(u * Math.PI);
        const fadeVert = v > 0.5 ? 1.0 - (v - 0.5) * 1.4 : 0.45 + v * 1.1;
        tmpC.copy(cA).lerp(cB, u).multiplyScalar(clamp(fadeEdge * fadeVert, 0.08, 1));
        cols[i * 3] = tmpC.r;
        cols[i * 3 + 1] = tmpC.g;
        cols[i * 3 + 2] = tmpC.b;
      }
      geo.setAttribute('color', new T.BufferAttribute(cols, 3));
      const mat = new T.MeshBasicMaterial({
        vertexColors: true,
        transparent: true,
        opacity: sp.opacity,
        blending: T.AdditiveBlending,
        side: T.DoubleSide,
        depthWrite: false,
        fog: false
      });
      const mesh = new T.Mesh(geo, mat);
      group.add(mesh);
      auroraRibbons.push({ mesh, geo, mat, basePts, sp });
    }
  }

  // 4. Optional subtle rotating brushed-brass astrolabe rings strictly outside the playable island rim
  let astrolabe = null;
  if (atm.astrolabeRing) {
    const astroGroup = new T.Group();
    astroGroup.position.set(0, -1.15, 0);
    const ringInnerR = initialRadius + 3.0;
    const ringOuterR = initialRadius + 5.0;
    const ringMat = new T.MeshStandardMaterial({
      color: 0xd9aa44,
      emissive: 0x8a5f14,
      emissiveIntensity: 0.28,
      roughness: 0.34,
      metalness: 0.82,
      transparent: true,
      opacity: 0.40,
      depthWrite: false
    });
    const ringOuter = new T.Mesh(new T.TorusGeometry(ringInnerR, 0.11, 10, 96), ringMat);
    ringOuter.rotation.x = Math.PI / 2 + 0.06;
    const ringInner = new T.Mesh(new T.TorusGeometry(ringOuterR, 0.08, 8, 96), ringMat);
    ringInner.rotation.x = Math.PI / 2 - 0.08;
    ringInner.rotation.y = 0.4;

    const beadGeo = new T.OctahedronGeometry(0.32, 0);
    const beadMat = new T.MeshBasicMaterial({ color: 0xfef08a, transparent: true, opacity: 0.42, depthWrite: false });
    for (let b = 0; b < 8; b++) {
      const m = new T.Mesh(beadGeo, beadMat);
      const a = (b / 8) * Math.PI * 2;
      m.position.set(Math.cos(a) * ringInnerR, Math.sin(a) * ringInnerR, 0);
      ringOuter.add(m);
    }
    astroGroup.add(ringOuter, ringInner);
    group.add(astroGroup);
    astrolabe = { group: astroGroup, ringOuter, ringInner };
  }

  // 5. Biome-specific ambient floating particles (deterministic from sec)
  const ambientParticles = [];
  if (atm.particles) {
    const pCfg = atm.particles;
    let pGeo;
    if (pCfg.type === 'leaves') {
      pGeo = new T.PlaneGeometry(pCfg.size * 1.45, pCfg.size * 0.92);
    } else if (pCfg.type === 'wisps') {
      pGeo = new T.PlaneGeometry(pCfg.size * 5.2, pCfg.size * 0.85);
    } else if (pCfg.type === 'stars' || pCfg.type === 'embers') {
      pGeo = new T.OctahedronGeometry(pCfg.size, 0);
    } else {
      pGeo = new T.IcosahedronGeometry(pCfg.size, 0);
    }
    const pMats = pCfg.colors.map((hex) => new T.MeshBasicMaterial({
      color: hex,
      transparent: true,
      opacity: pCfg.type === 'wisps' ? 0.34 : 0.84,
      side: T.DoubleSide,
      depthWrite: false
    }));
    for (let k = 0; k < pCfg.count; k++) {
      const mesh = new T.Mesh(pGeo, pMats[k % pMats.length]);
      group.add(mesh);
      const pitHost = initialPits.length > 0 && k < Math.floor(pCfg.count * 0.55)
        ? initialPits[k % initialPits.length]
        : null;
      ambientParticles.push({
        mesh,
        type: pCfg.type,
        pitHost,
        ang: hash01(k * 73 + 11) * Math.PI * 2,
        dist: pitHost
          ? hash01(k * 41 + 7) * (pitHost.kind === 'rect' ? Math.max(pitHost.hx, pitHost.hy) : pitHost.r) * 0.95
          : (4.0 + hash01(k * 41 + 7) * (initialRadius + 6.5)),
        yBase: -1.0 + hash01(k * 97 + 3) * 9.0,
        cycle: 4.2 + hash01(k * 53 + 19) * 5.0,
        offset: hash01(k * 131 + 5),
        speed: 0.14 + hash01(k * 67 + 23) * 0.24,
        scale: 0.65 + hash01(k * 29 + 17) * 0.72,
        phase: hash01(k * 89 + 13) * Math.PI * 2
      });
    }
  }

  return {
    textures,
    ownedGeos,
    ownedMats,
    update(sec) {
      hazardMat.uniforms.uTime.value = sec;

      for (let i = 0; i < pitLights.length; i++) {
        const pl = pitLights[i];
        pl.light.intensity = pl.baseIntensity * (0.86 + 0.14 * Math.sin(sec * 2.2 + pl.phase));
      }

      for (const rb of auroraRibbons) {
        const pos = rb.geo.attributes.position;
        for (let i = 0; i < rb.basePts.length; i++) {
          const bp = rb.basePts[i];
          const wave = Math.sin(bp.u * 7.5 + sec * 0.65 + rb.sp.phase) * 2.0;
          const sway = Math.cos(bp.u * 5.2 - sec * 0.42 + rb.sp.phase) * 1.2;
          pos.setXYZ(i, bp.bx + sway, bp.by + wave * bp.v, bp.bz + sway * 0.6);
        }
        pos.needsUpdate = true;
        rb.mat.opacity = rb.sp.opacity * (0.78 + 0.22 * Math.sin(sec * 0.9 + rb.sp.phase));
      }

      if (astrolabe) {
        astrolabe.ringOuter.rotation.z = sec * 0.08;
        astrolabe.ringInner.rotation.z = -sec * 0.055;
        astrolabe.group.position.y = -1.15 + Math.sin(sec * 0.6) * 0.16;
      }

      for (let k = 0; k < ambientParticles.length; k++) {
        const pt = ambientParticles[k];
        const frac = ((sec / pt.cycle + pt.offset) % 1 + 1) % 1;
        const cx = pt.pitHost ? pt.pitHost.x : 0;
        const cz = pt.pitHost ? pt.pitHost.y : 0;
        if (pt.type === 'embers') {
          const a = pt.ang + sec * pt.speed * 0.55 + Math.sin(sec * 1.6 + pt.phase) * 0.22;
          const r = pt.dist + Math.sin(sec * 1.2 + pt.phase) * 0.5;
          const y = -1.25 + frac * 7.5;
          pt.mesh.position.set(cx + Math.cos(a) * r, y, cz + Math.sin(a) * r);
          pt.mesh.rotation.set(sec * 2.4 + k, sec * 1.9, 0);
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI));
        } else if (pt.type === 'leaves') {
          const y = 9.5 - frac * 11.0;
          const swayX = Math.sin(sec * 1.15 + pt.phase) * 1.8 + frac * 4.5;
          const swayZ = Math.cos(sec * 0.95 + pt.phase) * 1.4 + frac * 1.8;
          pt.mesh.position.set(cx + Math.cos(pt.ang) * pt.dist + swayX - 2.2, y, cz + Math.sin(pt.ang) * pt.dist + swayZ - 0.9);
          pt.mesh.rotation.set(sec * 1.6 + pt.phase, sec * 1.3, Math.sin(sec * 2.2 + pt.phase) * 1.1);
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI));
        } else if (pt.type === 'snow') {
          const y = 10.5 - frac * 12.2;
          const a = pt.ang + Math.sin(sec * 0.7 + pt.phase) * 0.18;
          pt.mesh.position.set(cx + Math.cos(a) * pt.dist, y, cz + Math.sin(a) * pt.dist);
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI));
        } else if (pt.type === 'wisps') {
          const drift = (frac - 0.5) * 34;
          const baseZ = (hash01(k * 59 + 3) - 0.5) * 32;
          pt.mesh.position.set(drift, 0.4 + pt.yBase * 0.42 + Math.sin(sec * 0.8 + pt.phase) * 0.6, baseZ);
          pt.mesh.rotation.set(-0.35, 0.12, 0);
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI));
        } else if (pt.type === 'fireflies') {
          const a = pt.ang + sec * pt.speed * 0.45;
          const r = pt.dist + Math.sin(sec * 0.9 + pt.phase) * 0.8;
          const y = -0.7 + frac * 5.6;
          pt.mesh.position.set(cx + Math.cos(a) * r, y, cz + Math.sin(a) * r);
          const pulse = 0.45 + 0.55 * Math.sin(sec * 3.4 + pt.phase);
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI) * pulse);
        } else {
          const a = pt.ang + sec * pt.speed * 0.22;
          const r = pt.dist + 1.2;
          const y = -0.9 + frac * 7.2;
          pt.mesh.position.set(cx + Math.cos(a) * r, y, cz + Math.sin(a) * r);
          pt.mesh.rotation.set(sec * 0.8, sec * 1.1, 0);
          const twinkle = 0.4 + 0.6 * (0.5 + 0.5 * Math.sin(sec * 2.8 + pt.phase));
          pt.mesh.scale.setScalar(pt.scale * Math.sin(frac * Math.PI) * twinkle);
        }
      }
    }
  };
}

const SLAB_INTACT_TINT = new T.Color(0xffffff);

function sampleIslandSurfaceColor(rNorm, seed, paletteColors, outColor) {
  const u = clamp(rNorm, 0, 1);
  if (u < 0.4) {
    outColor.copy(paletteColors[0]).lerp(paletteColors[1], u / 0.4);
  } else if (u < 0.72) {
    outColor.copy(paletteColors[1]).lerp(paletteColors[2], (u - 0.4) / 0.32);
  } else {
    outColor.copy(paletteColors[2]).lerp(paletteColors[3], (u - 0.72) / 0.28);
  }
  const shade = 0.96 + hash01(seed * 71) * 0.08;
  outColor.multiplyScalar(shade);
  return outColor;
}

function buildFloorTexture(coreRadius, initialRadius, theme) {
  const fl = theme.floor;
  const size = 1024;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const cx = size / 2;
  const cy = size / 2;
  const pxPerMeter = (size * 0.5) / coreRadius;
  const edgeFrac = clamp(coreRadius / Math.max(coreRadius, initialRadius), 0.2, 1.0);

  // Theme stone surface gradient matching the inner slabs
  const rad = ctx.createRadialGradient(cx, cy, size * 0.04, cx, cy, size * 0.5);
  rad.addColorStop(0.0, fl.stops[0]);
  rad.addColorStop(0.55, fl.stops[1]);
  rad.addColorStop(0.88, edgeFrac > 0.55 ? fl.stops[2] : fl.stops[1]);
  rad.addColorStop(1.0, fl.stops[3]);
  ctx.fillStyle = rad;
  ctx.fillRect(0, 0, size, size);

  // Carved flagstone concentric masonry rings inside core
  ctx.strokeStyle = fl.ringStroke;
  ctx.lineWidth = 3;
  for (let m = 1.9; m < coreRadius - 0.35; m += 1.65) {
    ctx.beginPath();
    ctx.arc(cx, cy, m * pxPerMeter, 0, Math.PI * 2);
    ctx.stroke();
  }

  // Radial compass spokes (6, 12, or 8 depending on biome motif)
  const spokeCount = fl.style === 'frost_fissure' ? 6 : (fl.style === 'astral_well' ? 12 : 8);
  ctx.strokeStyle = fl.spokeStroke;
  ctx.lineWidth = 3;
  for (let i = 0; i < spokeCount; i++) {
    const a = (i * Math.PI * 2) / spokeCount;
    ctx.beginPath();
    ctx.moveTo(cx + Math.cos(a) * 1.42 * pxPerMeter, cy + Math.sin(a) * 1.42 * pxPerMeter);
    ctx.lineTo(cx + Math.cos(a) * (coreRadius - 0.22) * pxPerMeter, cy + Math.sin(a) * (coreRadius - 0.22) * pxPerMeter);
    ctx.stroke();
  }

  // Central carved theme emblem
  const rEmblem = Math.min(1.48, coreRadius * 0.52) * pxPerMeter;
  ctx.strokeStyle = fl.emblemStroke;
  ctx.lineWidth = 6;
  ctx.beginPath();
  ctx.arc(cx, cy, rEmblem, 0, Math.PI * 2);
  ctx.stroke();

  ctx.strokeStyle = fl.emblemSoft;
  ctx.lineWidth = 2.8;
  ctx.beginPath();
  ctx.arc(cx, cy, rEmblem * 0.76, 0, Math.PI * 2);
  ctx.stroke();

  if (fl.style === 'frost_fissure') {
    // Crisp hexagonal ice crystal star
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 3.5;
    ctx.beginPath();
    for (let k = 0; k < 6; k++) {
      const a = (k / 6) * Math.PI * 2;
      const vx = cx + Math.cos(a) * rEmblem * 0.72;
      const vy = cy + Math.sin(a) * rEmblem * 0.72;
      if (k === 0) ctx.moveTo(vx, vy);
      else ctx.lineTo(vx, vy);
    }
    ctx.closePath();
    ctx.stroke();
  } else if (fl.style === 'jade_garden' || fl.style === 'ember_caldera') {
    // Octagonal temple / forged bastion inner seal
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 4;
    ctx.beginPath();
    for (let k = 0; k < 8; k++) {
      const a = (k / 8) * Math.PI * 2 + Math.PI / 8;
      const vx = cx + Math.cos(a) * rEmblem * 0.84;
      const vy = cy + Math.sin(a) * rEmblem * 0.84;
      if (k === 0) ctx.moveTo(vx, vy);
      else ctx.lineTo(vx, vy);
    }
    ctx.closePath();
    ctx.stroke();
  } else if (fl.style === 'astral_well') {
    // Precision astronomical degree ticks around perimeter + dual celestial arcs
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 3;
    const tickR0 = coreRadius * pxPerMeter - 36;
    const tickR1 = coreRadius * pxPerMeter - 14;
    for (let k = 0; k < 36; k++) {
      const a = (k / 36) * Math.PI * 2;
      ctx.beginPath();
      ctx.moveTo(cx + Math.cos(a) * tickR0, cy + Math.sin(a) * tickR0);
      ctx.lineTo(cx + Math.cos(a) * tickR1, cy + Math.sin(a) * tickR1);
      ctx.stroke();
    }
    ctx.beginPath();
    ctx.ellipse(cx, cy, rEmblem * 0.92, rEmblem * 0.44, Math.PI / 6, 0, Math.PI * 2);
    ctx.stroke();
    ctx.beginPath();
    ctx.ellipse(cx, cy, rEmblem * 0.92, rEmblem * 0.44, -Math.PI / 6, 0, Math.PI * 2);
    ctx.stroke();
  } else {
    // emerald_coast / sun_colosseum: 8-point sculpted sun-compass star
    ctx.strokeStyle = fl.emblemStroke;
    ctx.lineWidth = 4;
    ctx.beginPath();
    for (let k = 0; k < 8; k++) {
      const a = (k / 8) * Math.PI * 2 + Math.PI / 8;
      const rad = k % 2 === 0 ? rEmblem * 0.78 : rEmblem * 0.44;
      const vx = cx + Math.cos(a) * rad;
      const vy = cy + Math.sin(a) * rad;
      if (k === 0) ctx.moveTo(vx, vy);
      else ctx.lineTo(vx, vy);
    }
    ctx.closePath();
    ctx.stroke();
  }

  // Outer carved sanctuary border ring
  ctx.strokeStyle = fl.borderOuter;
  ctx.lineWidth = 10;
  ctx.beginPath();
  ctx.arc(cx, cy, coreRadius * pxPerMeter - 12, 0, Math.PI * 2);
  ctx.stroke();

  ctx.strokeStyle = fl.borderInner;
  ctx.lineWidth = 5;
  ctx.beginPath();
  ctx.arc(cx, cy, coreRadius * pxPerMeter - 3, 0, Math.PI * 2);
  ctx.stroke();

  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  tex.anisotropy = 4;
  return tex;
}

function buildStoneSlabGeometry(rIn, rOut, halfA, slabH, rockDepth, topColor, seed, slabPalette) {
  const rMid = 0.5 * (rIn + rOut);
  const dr = rOut - rIn;
  const bevelR = Math.min(0.032, dr * 0.08);
  const bevelA = Math.min(0.012, halfA * 0.12);

  function ringPts(r0, r1, hA, y, shrinkScale, jitterAmp, ringSeed) {
    const aSteps = [-hA, 0, hA];
    const pts = [];
    // Inner arc: -hA -> 0 -> +hA
    for (let i = 0; i < 3; i++) {
      const a = aSteps[i];
      const lx = (r0 * Math.cos(a) - rMid) * shrinkScale;
      const lz = r0 * Math.sin(a) * shrinkScale;
      const jx = jitterAmp ? (hash01(ringSeed + i * 17) - 0.5) * jitterAmp : 0;
      const jz = jitterAmp ? (hash01(ringSeed + i * 29) - 0.5) * jitterAmp : 0;
      const jy = jitterAmp ? (hash01(ringSeed + i * 43) - 0.5) * jitterAmp * 0.65 : 0;
      pts.push([lx + jx, y + jy, lz + jz]);
    }
    // Outer arc: +hA -> 0 -> -hA
    for (let i = 2; i >= 0; i--) {
      const a = aSteps[i];
      const lx = (r1 * Math.cos(a) - rMid) * shrinkScale;
      const lz = r1 * Math.sin(a) * shrinkScale;
      const jx = jitterAmp ? (hash01(ringSeed + (5 - i) * 17) - 0.5) * jitterAmp : 0;
      const jz = jitterAmp ? (hash01(ringSeed + (5 - i) * 29) - 0.5) * jitterAmp : 0;
      const jy = jitterAmp ? (hash01(ringSeed + (5 - i) * 43) - 0.5) * jitterAmp * 0.65 : 0;
      pts.push([lx + jx, y + jy, lz + jz]);
    }
    return pts;
  }

  const topRing = ringPts(rIn + bevelR, rOut - bevelR, Math.max(0.02, halfA - bevelA), 0, 1.0, 0, seed * 3);
  const shoulderRing = ringPts(rIn, rOut, halfA, -0.055, 1.0, 0, seed * 5);
  const slabBotRing = ringPts(rIn, rOut, halfA, -slabH, 0.94, 0.04, seed * 11);
  const rockMidRing = ringPts(rIn, rOut, halfA, -slabH - rockDepth * 0.48, 0.72, 0.16, seed * 19);
  const rockTip = [
    (hash01(seed * 31) - 0.5) * dr * 0.35,
    -slabH - rockDepth,
    (hash01(seed * 37) - 0.5) * rMid * halfA * 0.45
  ];

  const edgeColor = topColor.clone().lerp(slabPalette.edgeTint, 0.36);
  const positions = [];
  const colors = [];

  function pushTri(a, b, c, colA, colB, colC) {
    positions.push(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
    colors.push(
      colA.r, colA.g, colA.b,
      colB.r, colB.g, colB.b,
      colC.r, colC.g, colC.b
    );
  }

  // Top carved stone face (+Y normal)
  pushTri(topRing[0], topRing[1], topRing[4], topColor, topColor, topColor);
  pushTri(topRing[0], topRing[4], topRing[5], topColor, topColor, topColor);
  pushTri(topRing[1], topRing[2], topRing[3], topColor, topColor, topColor);
  pushTri(topRing[1], topRing[3], topRing[4], topColor, topColor, topColor);

  // Side strips with outward normals
  function pushStrip(upper, lower, colUp, colLo) {
    for (let i = 0; i < 6; i++) {
      const j = (i + 1) % 6;
      pushTri(upper[i], lower[i], lower[j], colUp, colLo, colLo);
      pushTri(upper[i], lower[j], upper[j], colUp, colLo, colUp);
    }
  }

  pushStrip(topRing, shoulderRing, topColor, edgeColor);
  pushStrip(shoulderRing, slabBotRing, edgeColor, slabPalette.lipColor);
  pushStrip(slabBotRing, rockMidRing, slabPalette.lipColor, slabPalette.rockMid);

  // Craggy tapered underside keel
  for (let i = 0; i < 6; i++) {
    const j = (i + 1) % 6;
    pushTri(rockMidRing[i], rockTip, rockMidRing[j], slabPalette.rockMid, slabPalette.rockDeep, slabPalette.rockMid);
  }

  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(positions, 3));
  geo.setAttribute('color', new T.Float32BufferAttribute(colors, 3));
  geo.computeVertexNormals();
  return geo;
}

function applyCollapseShader(mat, collapseUniforms, opts = {}) {
  if (!mat) return mat;
  const edgeGlow = opts.edgeGlow !== false;
  mat.userData.hasCollapseClip = true;
  mat.customProgramCacheKey = () => (edgeGlow ? 'island_collapse_glow_v2' : 'island_collapse_clip_v2');
  mat.onBeforeCompile = (shader) => {
    shader.uniforms.uCollapseR = collapseUniforms.uCollapseR;
    shader.uniforms.uCrackColor = collapseUniforms.uCrackColor;
    shader.uniforms.uCrackCoreColor = collapseUniforms.uCrackCoreColor;
    shader.uniforms.uTime = collapseUniforms.uTime;
    shader.uniforms.uShrinking = collapseUniforms.uShrinking;

    shader.vertexShader =
      'varying vec3 vCollapseWorldPos;\n' +
      shader.vertexShader.replace(
        '#include <project_vertex>',
        '#include <project_vertex>\n' +
          'vCollapseWorldPos = (modelMatrix * vec4(transformed, 1.0)).xyz;\n'
      );

    shader.fragmentShader =
      'uniform float uCollapseR;\n' +
      'uniform vec3 uCrackColor;\n' +
      'uniform vec3 uCrackCoreColor;\n' +
      'uniform float uTime;\n' +
      'uniform float uShrinking;\n' +
      'varying vec3 vCollapseWorldPos;\n' +
      shader.fragmentShader.replace(
        'void main() {',
        'void main() {\n' +
          '  float cLen = length(vCollapseWorldPos.xz);\n' +
          '  float cAng = cLen > 1e-4 ? atan(vCollapseWorldPos.z, vCollapseWorldPos.x) : 0.0;\n' +
          '  float cJag = 0.18 * sin(cAng * 9.0 + 1.3) + 0.10 * sin(cAng * 19.0 - 0.7) + 0.06 * cos(cAng * 31.0 + 2.1);\n' +
          '  float cREff = cLen + cJag;\n' +
          '  if (cREff > uCollapseR) discard;\n'
      );

    if (edgeGlow) {
      shader.fragmentShader = shader.fragmentShader.replace(
        '#include <tonemapping_fragment>',
        'if (uShrinking > 0.5) {\n' +
          '  float cDist = uCollapseR - cREff;\n' +
          '  if (cDist < 0.52) {\n' +
          '    float rimU = 1.0 - clamp(cDist / 0.52, 0.0, 1.0);\n' +
          '    float crackNoise = 0.5 + 0.5 * sin(cAng * 37.0 + cREff * 8.0) * cos(cAng * 23.0 - cREff * 6.0);\n' +
          '    float scorch = smoothstep(0.0, 0.72, rimU) * 0.44;\n' +
          '    gl_FragColor.rgb = mix(gl_FragColor.rgb, gl_FragColor.rgb * 0.42, scorch);\n' +
          '    float glowBand = smoothstep(0.42, 0.96, rimU) * (0.66 + 0.34 * sin(uTime * 6.5 + cAng * 11.0));\n' +
          '    float fissure = smoothstep(0.22, 0.90, rimU) * smoothstep(0.50, 0.86, crackNoise);\n' +
          '    vec3 edgeCol = mix(uCrackColor, uCrackCoreColor, smoothstep(0.75, 1.0, rimU));\n' +
          '    gl_FragColor.rgb += edgeCol * (glowBand * 0.95 + fissure * 0.55);\n' +
          '  }\n' +
          '}\n' +
          '#include <tonemapping_fragment>'
      );
    }
  };
  return mat;
}

function makeCollapseDepthMaterial(collapseUniforms) {
  const depthMat = new T.MeshDepthMaterial({ depthPacking: T.RGBADepthPacking });
  depthMat.customProgramCacheKey = () => 'island_collapse_depth_v1';
  depthMat.onBeforeCompile = (shader) => {
    shader.uniforms.uCollapseR = collapseUniforms.uCollapseR;
    shader.vertexShader =
      'varying vec3 vCollapseWorldPos;\n' +
      shader.vertexShader.replace(
        '#include <project_vertex>',
        '#include <project_vertex>\n' +
          'vCollapseWorldPos = (modelMatrix * vec4(transformed, 1.0)).xyz;\n'
      );
    shader.fragmentShader =
      'uniform float uCollapseR;\n' +
      'varying vec3 vCollapseWorldPos;\n' +
      shader.fragmentShader.replace(
        'void main() {',
        'void main() {\n' +
          '  float cLen = length(vCollapseWorldPos.xz);\n' +
          '  float cAng = cLen > 1e-4 ? atan(vCollapseWorldPos.z, vCollapseWorldPos.x) : 0.0;\n' +
          '  float cJag = 0.18 * sin(cAng * 9.0 + 1.3) + 0.10 * sin(cAng * 19.0 - 0.7) + 0.06 * cos(cAng * 31.0 + 2.1);\n' +
          '  if (cLen + cJag > uCollapseR) discard;\n'
      );
  };
  return depthMat;
}

function attachCollapseShadowClip(root, collapseUniforms) {
  const depthMat = makeCollapseDepthMaterial(collapseUniforms);
  root.traverse((o) => {
    if (!o.isMesh || !o.castShadow) return;
    const mats = Array.isArray(o.material) ? o.material : [o.material];
    if (mats.some((m) => m?.userData?.hasCollapseClip)) {
      o.customDepthMaterial = depthMat;
    }
  });
  return depthMat;
}

function buildCollapseChunkGeometry(radius, slabH, keelDepth, topCol, lipCol, midCol, deepCol, seed) {
  const sides = 6;
  const topRing = [];
  const shRing = [];
  const sideRing = [];
  const keelRing = [];
  for (let i = 0; i < sides; i++) {
    const a = (i / sides) * Math.PI * 2 + (hash01(seed + i * 19) - 0.5) * 0.28;
    const rad = radius * (0.78 + hash01(seed + i * 37) * 0.40);
    const c = Math.cos(a);
    const s = Math.sin(a);
    topRing.push([c * rad * 0.88, 0.015, s * rad * 0.88]);
    shRing.push([c * rad, -0.055, s * rad]);
    sideRing.push([
      c * rad * (0.90 + (hash01(seed + i * 53) - 0.5) * 0.12),
      -slabH,
      s * rad * (0.90 + (hash01(seed + i * 67) - 0.5) * 0.12)
    ]);
    keelRing.push([
      c * rad * 0.58,
      -slabH - keelDepth * (0.42 + hash01(seed + i * 83) * 0.20),
      s * rad * 0.58
    ]);
  }
  const topCenter = [0, 0.022, 0];
  const tip = [
    (hash01(seed + 101) - 0.5) * radius * 0.35,
    -slabH - keelDepth,
    (hash01(seed + 107) - 0.5) * radius * 0.35
  ];

  const positions = [];
  const colors = [];
  const pushTri = (a, b, c, ca, cb, cc) => {
    positions.push(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
    colors.push(ca.r, ca.g, ca.b, cb.r, cb.g, cb.b, cc.r, cc.g, cc.b);
  };
  for (let i = 0; i < sides; i++) {
    const j = (i + 1) % sides;
    // Top cap (+Y normal)
    pushTri(topCenter, topRing[j], topRing[i], topCol, topCol, topCol);
    // Bevel shoulder
    pushTri(topRing[i], topRing[j], shRing[j], topCol, topCol, lipCol);
    pushTri(topRing[i], shRing[j], shRing[i], topCol, lipCol, lipCol);
    // Cliff side wall
    pushTri(shRing[i], shRing[j], sideRing[j], lipCol, lipCol, midCol);
    pushTri(shRing[i], sideRing[j], sideRing[i], lipCol, midCol, midCol);
    // Lower craggy keel
    pushTri(sideRing[i], sideRing[j], keelRing[j], midCol, midCol, deepCol);
    pushTri(sideRing[i], keelRing[j], keelRing[i], midCol, deepCol, deepCol);
    pushTri(keelRing[i], keelRing[j], tip, deepCol, deepCol, deepCol);
  }

  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(positions, 3));
  geo.setAttribute('color', new T.Float32BufferAttribute(colors, 3));
  geo.computeVertexNormals();
  return geo;
}

function buildFloatingIsland(scene, initialRadius, minRadius = 5.5, shrinkRate = 0.35, shrinkEndSec = Infinity, theme = THEMES.emerald_coast, initialPits = []) {
  const group = new T.Group();
  const biome = theme.biome || theme.key;
  const fl = theme.floor;
  const hz = theme.hazard || { pitRimColor: 0xff8533, pitRimEmissive: 0xff4d00 };
  const nonShrinking = minRadius >= initialRadius - 0.25;
  const coreRadius = nonShrinking ? initialRadius : clamp(minRadius, 0.25, initialRadius - 0.25);
  const hasPits = Array.isArray(initialPits) && initialPits.length > 0;

  const collapseUniforms = {
    uCollapseR: { value: 999.0 },
    uCrackColor: { value: new T.Color(fl.crackEmissive ?? 0xff5412) },
    uCrackCoreColor: { value: new T.Color(fl.rimActiveB ?? fl.crackTint ?? 0xffe066) },
    uTime: { value: 0 },
    uShrinking: { value: 0 }
  };

  const islandColors = fl.islandColors.map((hex) => new T.Color(hex));
  const slabPalette = {
    edgeTint: new T.Color(fl.slabEdgeTint),
    lipColor: new T.Color(fl.slabLipColor),
    rockMid: new T.Color(fl.slabRockMid),
    rockDeep: new T.Color(fl.slabRockDeep)
  };
  const slabCrackTint = new T.Color(fl.crackTint);
  const slabCrackEmissive = new T.Color(fl.crackEmissive);

  const ownedTextures = [];
  if (hasPits) {
    // Classic disk fallback WITH carved pits: carve pits cleanly through the core disk and use a hollow outer cliff skirt
    const corePf = { kind: 'circle', role: 'island', x: 0, y: 0, r: coreRadius };
    const islandTopTex = buildIslandTopTexture(theme);
    const groundBumpTex = buildGroundBumpTexture(theme);
    const cliffSideTex = buildCliffSideTexture(theme);
    ownedTextures.push(islandTopTex, groundBumpTex, cliffSideTex);

    const { geo: carvedCoreGeo, carvedPitIndices } = buildCarvedIslandGeometry(corePf, initialPits, 101, {
      bevelSize: 0.20,
      bevelThickness: 0.20,
      bevelSegments: 2,
      depth: 1.4,
      topTileMeters: 6.2,
      sideTileMeters: 3.8
    });
    const coreTopMat = applyCollapseShader(new T.MeshStandardMaterial({
      map: islandTopTex,
      bumpMap: groundBumpTex,
      bumpScale: biome === 'frost_fissure' ? 0.025 : 0.045,
      roughness: fl.roughness ?? 0.84,
      metalness: fl.metalness ?? 0.05
    }), collapseUniforms);
    const cliffSideMat = applyCollapseShader(new T.MeshStandardMaterial({
      map: cliffSideTex,
      bumpMap: groundBumpTex,
      bumpScale: 0.055,
      roughness: 0.88,
      metalness: 0.06,
      side: T.DoubleSide
    }), collapseUniforms);
    const coreMesh = new T.Mesh(carvedCoreGeo, [coreTopMat, cliffSideMat]);
    coreMesh.receiveShadow = true;
    coreMesh.castShadow = true;
    group.add(coreMesh);

    const skirtGeo = buildOuterCliffSkirtGeometry(
      corePf,
      -0.28,
      -2.05,
      101,
      new T.Color(fl.slabRockMid),
      new T.Color(fl.slabRockDeep)
    );
    const skirtMat = applyCollapseShader(new T.MeshStandardMaterial({
      color: 0xffffff,
      vertexColors: true,
      roughness: 0.92,
      metalness: 0.05,
      flatShading: true,
      side: T.DoubleSide
    }), collapseUniforms);
    const skirtMesh = new T.Mesh(skirtGeo, skirtMat);
    skirtMesh.receiveShadow = true;
    skirtMesh.castShadow = true;
    group.add(skirtMesh);

    const pitRimMat = applyCollapseShader(new T.MeshStandardMaterial({
      color: hz.pitRimColor,
      emissive: hz.pitRimEmissive,
      emissiveIntensity: 0.98,
      roughness: 0.35,
      metalness: 0.12,
      transparent: true,
      opacity: 0.86,
      side: T.DoubleSide,
      depthWrite: false
    }), collapseUniforms, { edgeGlow: false });
    const pitIndices = carvedPitIndices.length > 0 ? carvedPitIndices : initialPits.map((_, idx) => idx);
    for (const pi of pitIndices) {
      const pit = initialPits[pi];
      const lipMesh = new T.Mesh(buildPitRingGeometry(pit, -0.02, 0.16), pitRimMat);
      lipMesh.position.set(pit.x, 0.016, pit.y);
      if (pit.kind === 'rect') lipMesh.rotation.y = -Math.atan2(pit.uy, pit.ux);
      group.add(lipMesh);
    }
  } else {
    // Permanent central sanctuary stone core (top surface flush at y = 0)
    const floorTex = buildFloorTexture(coreRadius, initialRadius, theme);
    ownedTextures.push(floorTex);
    const coreTopGeo = new T.CylinderGeometry(coreRadius + 0.015, coreRadius, 0.36, 48);
    const coreTopMat = new T.MeshStandardMaterial({
      map: floorTex,
      roughness: fl.roughness ?? 0.84,
      metalness: fl.metalness ?? 0.05
    });
    const coreTopMesh = new T.Mesh(coreTopGeo, coreTopMat);
    coreTopMesh.position.y = -0.18;
    coreTopMesh.receiveShadow = true;
    coreTopMesh.castShadow = true;
    group.add(coreTopMesh);

    // Carved sanctuary stone bevel collar (revealed cleanly as outer slabs break away)
    const coreLipGeo = new T.CylinderGeometry(coreRadius + 0.14, coreRadius - 0.05, 0.44, 36);
    const coreLipMat = new T.MeshStandardMaterial({
      color: fl.coreLipColor,
      roughness: 0.90,
      metalness: 0.04,
      flatShading: true
    });
    const coreLipMesh = new T.Mesh(coreLipGeo, coreLipMat);
    coreLipMesh.position.y = -0.26;
    coreLipMesh.receiveShadow = true;
    coreLipMesh.castShadow = true;
    group.add(coreLipMesh);

    // Craggy tapered floating stone spire directly beneath the central sanctuary
    const spireGeo = new T.CylinderGeometry(coreRadius + 0.04, 1.75, 11.8, 24, 5, false);
    const posAttr = spireGeo.attributes.position;
    for (let i = 0; i < posAttr.count; i++) {
      const vx = posAttr.getX(i);
      const vy = posAttr.getY(i);
      const vz = posAttr.getZ(i);
      const radial = Math.hypot(vx, vz);
      if (radial > 0.45 && vy < 5.6) {
        const noise = (hash01(i * 73856093 + Math.round(vy * 100)) - 0.5) * 1.05;
        const scale = Math.max(0.28, (radial + noise) / radial);
        posAttr.setX(i, vx * scale);
        posAttr.setZ(i, vz * scale);
        if (vy > -5.5) {
          posAttr.setY(i, vy + (hash01(i * 19349663) - 0.5) * 0.42);
        }
      }
    }
    spireGeo.computeVertexNormals();
    const spireMat = new T.MeshStandardMaterial({
      color: fl.spireColor,
      roughness: 0.94,
      metalness: 0.04,
      flatShading: true
    });
    const spireMesh = new T.Mesh(spireGeo, spireMat);
    spireMesh.position.y = -6.34;
    spireMesh.receiveShadow = true;
    spireMesh.castShadow = true;
    group.add(spireMesh);
  }

  // Concentric staggered rings of 3D carved stone floor slabs + rocky undersides (minRadius -> initialRadius)
  const slabs = [];
  const spanR = Math.max(0, initialRadius - coreRadius);
  const ringCount = nonShrinking ? 0 : clamp(Math.round(spanR / 0.72), 1, 14);
  const tmpTopCol = new T.Color();

  for (let ri = 0; ri < ringCount; ri++) {
    const rIn = coreRadius + (ri / ringCount) * spanR;
    const rOut = coreRadius + ((ri + 1) / ringCount) * spanR;
    const rMid = 0.5 * (rIn + rOut);
    const sectorCount = clamp(Math.round((2 * Math.PI * rMid) / 2.65), 14, 24);
    const sectorSpan = (Math.PI * 2) / sectorCount;
    const ringOffset = (ri % 2 === 1) ? sectorSpan * 0.5 : 0;
    const angGap = Math.min(0.018, 0.036 / Math.max(2, rMid));
    const slabRIn = ri === 0 ? rIn + 0.022 : rIn + 0.024;
    const slabROut = ri === ringCount - 1 ? rOut + 0.08 : rOut - 0.024;
    const ringFrac = (ri + 0.5) / ringCount;

    for (let si = 0; si < sectorCount; si++) {
      const seed = ri * 997 + si * 131 + 17;
      const midA = ringOffset + (si + 0.5) * sectorSpan;
      const halfA = Math.max(0.035, sectorSpan * 0.5 - angGap);
      const slabH = 0.34 + hash01(seed * 7) * 0.09;
      const rockDepth = lerp(3.35, 1.45, ringFrac) * (0.78 + hash01(seed * 13) * 0.44);
      const rNorm = clamp(rMid / Math.max(1, initialRadius), 0, 1);
      sampleIslandSurfaceColor(rNorm, seed, islandColors, tmpTopCol);

      const dirX = Math.cos(midA);
      const dirZ = Math.sin(midA);
      const baseX = dirX * rMid;
      const baseZ = dirZ * rMid;
      if (hasPits && initialPits.some((pit) => isPointOnPlatform(baseX, baseZ, pit, -0.05))) {
        continue;
      }

      const geo = buildStoneSlabGeometry(slabRIn, slabROut, halfA, slabH, rockDepth, tmpTopCol, seed, slabPalette);
      const mat = new T.MeshStandardMaterial({
        color: 0xffffff,
        vertexColors: true,
        roughness: biome === 'frost_fissure' ? 0.58 : 0.88,
        metalness: biome === 'astral_well' ? 0.12 : 0.03,
        flatShading: true
      });
      const mesh = new T.Mesh(geo, mat);
      mesh.rotation.order = 'YXZ';
      mesh.castShadow = true;
      mesh.receiveShadow = true;

      mesh.position.set(baseX, 0, baseZ);
      mesh.rotation.set(0, -midA, 0);
      group.add(mesh);

      const rawBreakR = rIn + (rOut - rIn) * (0.04 + 0.24 * hash01(seed * 23));
      const breakLo = Math.min(coreRadius + 0.04, initialRadius);
      const breakHi = Math.max(breakLo, initialRadius - 0.04);
      const breakR = clamp(rawBreakR, breakLo, breakHi);

      slabs.push({
        mesh,
        mat,
        baseX,
        baseZ,
        dirX,
        dirZ,
        midA,
        breakR,
        driftSpeed: 1.05 + hash01(seed * 37) * 0.85,
        rotZSpeed: 1.35 + hash01(seed * 41) * 1.35,
        rotXSpeed: (hash01(seed * 43) - 0.5) * 2.2,
        phase: hash01(seed * 59) * Math.PI * 2
      });
    }
  }

  // Deterministic falling pebble & dust flecks cascading along the active crumbling fracture lip
  const pebbleGeo = new T.IcosahedronGeometry(0.12, 0);
  const pebbleMats = fl.pebbleColors.map(
    (hex) => new T.MeshStandardMaterial({ color: hex, roughness: 0.92, flatShading: true })
  );
  const pebbles = [];
  for (let k = 0; k < 42; k++) {
    const m = new T.Mesh(pebbleGeo, pebbleMats[k % pebbleMats.length]);
    m.visible = false;
    group.add(m);
    pebbles.push({
      m,
      cycle: 0.95 + hash01(k * 53 + 11) * 0.65,
      offset: hash01(k * 97 + 3),
      baseScale: 0.65 + hash01(k * 41 + 7) * 0.95,
      drift: 0.85 + hash01(k * 67 + 13) * 1.25
    });
  }

  // Diorama atmosphere: animated GLSL hazard sea + subtle upward lighting + ambient motes
  const skyAtm = buildSkyAtmosphere(group, initialRadius, theme, initialPits);
  const collapseDepthMat = attachCollapseShadowClip(group, collapseUniforms);

  scene.add(group);

  return {
    update(currentRadius, sec, shrinking) {
      const safeRate = Math.max(0.05, shrinkRate);
      const shrinkRamp = shrinking ? clamp((initialRadius - currentRadius) / 0.18, 0, 1) : 0;
      const postEndSec = currentRadius <= coreRadius + 1e-3 && Number.isFinite(shrinkEndSec)
        ? Math.max(0, sec - shrinkEndSec)
        : 0;

      collapseUniforms.uCollapseR.value = (shrinking && currentRadius < coreRadius - 0.05) ? currentRadius : 999.0;
      collapseUniforms.uShrinking.value = shrinking ? 1.0 : 0.0;
      collapseUniforms.uTime.value = sec;

      // Deterministic state for every masonry stone slab (intact / cracking / breaking & falling)
      for (let i = 0; i < slabs.length; i++) {
        const s = slabs[i];
        const margin = currentRadius - s.breakR;
        if (margin > 0.9 || (!shrinking && margin > 0)) {
          s.mesh.visible = true;
          s.mesh.position.set(s.baseX, 0, s.baseZ);
          s.mesh.rotation.set(0, -s.midA, 0);
          s.mat.color.copy(SLAB_INTACT_TINT);
          s.mat.emissive.setHex(0x000000);
          s.mat.emissiveIntensity = 0;
        } else if (margin > 0) {
          const crackU = clamp(1 - margin / 0.9, 0, 1) * shrinkRamp;
          const jitterAmp = 0.008 + 0.036 * crackU * crackU;
          const jx = Math.sin(sec * 47 + s.phase * 13) * jitterAmp;
          const jz = Math.cos(sec * 53 + s.phase * 19) * jitterAmp;
          const jy = Math.sin(sec * 61 + s.phase * 7) * jitterAmp * 0.4 - crackU * crackU * 0.055;
          const lean = crackU * crackU * 0.14;
          s.mesh.visible = true;
          s.mesh.position.set(s.baseX + jx, jy, s.baseZ + jz);
          s.mesh.rotation.set(Math.sin(sec * 39 + s.phase) * 0.025 * crackU, -s.midA, -lean);
          s.mat.color.copy(SLAB_INTACT_TINT).lerp(slabCrackTint, crackU * 0.56);
          s.mat.emissive.copy(slabCrackEmissive);
          s.mat.emissiveIntensity = crackU * crackU * (0.42 + 0.15 * Math.sin(sec * 14 + s.phase));
        } else {
          const fallSec = (-margin) / safeRate + postEndSec;
          if (fallSec > 2.4) {
            s.mesh.visible = false;
            continue;
          }
          s.mesh.visible = true;
          const drift = fallSec * s.driftSpeed;
          const fy = -0.055 - 0.5 * 14.5 * fallSec * fallSec;
          s.mesh.position.set(s.baseX + s.dirX * drift, fy, s.baseZ + s.dirZ * drift);
          s.mesh.rotation.set(fallSec * s.rotXSpeed, -s.midA, -(0.14 + fallSec * s.rotZSpeed));
          const cool = clamp(fallSec / 0.55, 0, 1);
          s.mat.color.copy(slabCrackTint).lerp(SLAB_INTACT_TINT, cool * 0.65);
          s.mat.emissive.copy(slabCrackEmissive);
          s.mat.emissiveIntensity = (1 - cool) * 0.36;
        }
      }

      // Falling pebble / dust flecks around active crumbling rim
      const activeCrumble = shrinking && currentRadius > coreRadius + 0.03;
      for (let k = 0; k < pebbles.length; k++) {
        const pb = pebbles[k];
        if (!activeCrumble) {
          pb.m.visible = false;
          continue;
        }
        const raw = sec / pb.cycle + pb.offset;
        const cycleIdx = Math.floor(raw);
        const phase = raw - cycleIdx;
        const tF = phase * pb.cycle;
        const ang = hash01(k * 31 + cycleIdx * 131) * Math.PI * 2;
        const rStart = currentRadius + (hash01(k * 73 + cycleIdx * 17) - 0.45) * 0.48;
        const dist = rStart + tF * pb.drift;
        const py = 0.08 + 0.55 * tF - 0.5 * 13.5 * tF * tF;
        if (py < -9.5) {
          pb.m.visible = false;
          continue;
        }
        pb.m.visible = true;
        pb.m.position.set(Math.cos(ang) * dist, py, Math.sin(ang) * dist);
        pb.m.rotation.set(tF * 5.2 + k, tF * 3.9, tF * 4.4);
        const sc = pb.baseScale * (1 - phase * 0.65);
        pb.m.scale.setScalar(sc);
      }

      skyAtm.update(sec);
    },
    dispose() {
      ownedTextures.forEach((t) => t.dispose());
      skyAtm.textures.forEach((t) => t.dispose());
      const geos = new Set();
      const mats = new Set();
      group.traverse((o) => {
        if (!o.isMesh) return;
        if (o.geometry) geos.add(o.geometry);
        if (Array.isArray(o.material)) o.material.forEach((m) => m && mats.add(m));
        else if (o.material) mats.add(o.material);
      });
      skyAtm.ownedGeos?.forEach((g) => g && geos.add(g));
      skyAtm.ownedMats?.forEach((m) => m && mats.add(m));
      if (collapseDepthMat) mats.add(collapseDepthMat);
      geos.forEach((g) => g.dispose());
      mats.forEach((m) => m.dispose());
    }
  };
}

// ---------------------------------------------------------------------------
// Stylized Tabletop Diorama World Builder (Carved Sunken Pits + Arched Bridges)
// ---------------------------------------------------------------------------

function buildSkyIslandWorld(
  scene,
  initialPlatforms = [],
  initialRadius = 15.2,
  minRadius = 3.0,
  shrinkRate = 0.45,
  shrinkEndSec = Infinity,
  theme = THEMES.emerald_coast,
  initialPits = []
) {
  if (!Array.isArray(initialPlatforms) || initialPlatforms.length === 0) {
    return buildFloatingIsland(scene, initialRadius, minRadius, shrinkRate, shrinkEndSec, theme, initialPits);
  }

  const group = new T.Group();
  const biome = theme.biome || theme.key;
  const fl = theme.floor;
  const hz = theme.hazard || {
    pitRimColor: 0xff8533,
    pitRimEmissive: 0xff4d00,
    contactColor: 0xff9b3d,
    contactAdditive: true,
    contactOpacity: 0.60
  };
  const br = theme.bridge || {
    style: 'coastal',
    curbColor: 0xc2704a,
    postColor: 0xdcccb0,
    beamColor: 0x7b563a,
    pierColor: 0x7a6d5c,
    lanternColor: 0xfff0b2,
    lanternEmissive: 0xf59e0b,
    roughness: 0.82,
    metalness: 0.06
  };

  const textures = [];
  const islandTopTex = buildIslandTopTexture(theme);
  const groundBumpTex = buildGroundBumpTexture(theme);
  const cliffSideTex = buildCliffSideTexture(theme);
  const bridgeDeckTex = buildBridgeDeckTexture(theme);
  const emblemTex = buildCenterEmblemTexture(theme);
  textures.push(islandTopTex, groundBumpTex, cliffSideTex, bridgeDeckTex, emblemTex);

  const collapseUniforms = {
    uCollapseR: { value: 999.0 },
    uCrackColor: { value: new T.Color(fl.crackEmissive ?? 0xff5412) },
    uCrackCoreColor: { value: new T.Color(fl.rimActiveB ?? fl.crackTint ?? 0xffe066) },
    uTime: { value: 0 },
    uShrinking: { value: 0 }
  };

  const islandTopMat = applyCollapseShader(new T.MeshStandardMaterial({
    map: islandTopTex,
    bumpMap: groundBumpTex,
    bumpScale: biome === 'frost_fissure' ? 0.025 : 0.045,
    roughness: fl.roughness ?? 0.84,
    metalness: fl.metalness ?? 0.05,
    transparent: false,
    opacity: 1.0
  }), collapseUniforms);
  const cliffSideMat = applyCollapseShader(new T.MeshStandardMaterial({
    map: cliffSideTex,
    bumpMap: groundBumpTex,
    bumpScale: 0.06,
    roughness: 0.88,
    metalness: 0.06,
    transparent: false,
    opacity: 1.0,
    side: T.DoubleSide
  }), collapseUniforms);
  const skirtMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: 0xffffff,
    vertexColors: true,
    roughness: 0.92,
    metalness: 0.05,
    flatShading: true,
    side: T.DoubleSide
  }), collapseUniforms);
  const rimBorderMat = applyCollapseShader(new T.MeshBasicMaterial({
    color: fl.rimBorderColor ?? 0xfef08a,
    transparent: true,
    opacity: 0.56,
    side: T.DoubleSide,
    depthWrite: false
  }), collapseUniforms, { edgeGlow: false });
  const pitRimMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: hz.pitRimColor,
    emissive: hz.pitRimEmissive,
    emissiveIntensity: 1.05,
    roughness: 0.35,
    metalness: 0.12,
    transparent: true,
    opacity: 0.88,
    side: T.DoubleSide,
    depthWrite: false
  }), collapseUniforms, { edgeGlow: false });
  const contactGlowMat = applyCollapseShader(new T.MeshBasicMaterial({
    color: hz.contactColor,
    transparent: true,
    opacity: hz.contactOpacity ?? 0.58,
    blending: hz.contactAdditive ? T.AdditiveBlending : T.NormalBlending,
    side: T.DoubleSide,
    depthWrite: false
  }), collapseUniforms, { edgeGlow: false });
  const emblemMat = applyCollapseShader(new T.MeshBasicMaterial({
    map: emblemTex,
    transparent: true,
    opacity: 0.52,
    depthWrite: false
  }), collapseUniforms, { edgeGlow: false });

  const bridgeOpaque = biome === 'astral_well' || !br.transparent;
  const bridgeDeckMat = applyCollapseShader(new T.MeshStandardMaterial({
    map: bridgeDeckTex,
    bumpMap: groundBumpTex,
    bumpScale: 0.035,
    roughness: br.roughness,
    metalness: br.metalness,
    transparent: !bridgeOpaque,
    opacity: bridgeOpaque ? 1.0 : (br.opacity ?? 1.0)
  }), collapseUniforms);
  const bridgeCurbMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: br.curbColor,
    roughness: clamp(br.roughness + 0.05, 0.2, 0.95),
    metalness: br.metalness
  }), collapseUniforms);
  const bridgePostMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: br.postColor,
    roughness: clamp(br.roughness + 0.03, 0.2, 0.95),
    metalness: br.metalness
  }), collapseUniforms);
  const bridgeBeamMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: br.beamColor,
    roughness: 0.86,
    metalness: Math.min(0.45, br.metalness + 0.08)
  }), collapseUniforms);
  const bridgePierMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: br.pierColor ?? br.beamColor,
    roughness: 0.90,
    metalness: 0.08
  }), collapseUniforms);
  const lanternMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: br.lanternColor,
    emissive: br.lanternEmissive,
    emissiveIntensity: 1.45,
    roughness: 0.22,
    metalness: 0.05
  }), collapseUniforms);
  const bridgeGlowTrimMat = (biome === 'ember_caldera' || biome === 'astral_well' || biome === 'frost_fissure')
    ? applyCollapseShader(new T.MeshStandardMaterial({
        color: br.lanternColor,
        emissive: br.lanternEmissive,
        emissiveIntensity: 1.15,
        roughness: 0.28
      }), collapseUniforms)
    : null;

  // Decorative non-playable outer rim micro-prop materials
  const rimPebbleMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: fl.pebbleColors?.[0] ?? 0x52525b,
    roughness: 0.92,
    flatShading: true
  }), collapseUniforms);
  const rimTuftMat = applyCollapseShader(new T.MeshStandardMaterial({
    color: biome === 'ember_caldera'
      ? 0x3b2c2a
      : (biome === 'emerald_coast'
          ? 0x62a452
          : (biome === 'jade_garden'
              ? 0x2ea67a
              : (biome === 'frost_fissure'
                  ? 0x93e6fc
                  : (biome === 'sun_colosseum' ? 0xc2783e : 0x5c4ea6)))),
    emissive: biome === 'ember_caldera' ? 0xff5a12 : (biome === 'astral_well' ? 0x7c3aed : 0x000000),
    emissiveIntensity: biome === 'ember_caldera' ? 0.55 : (biome === 'astral_well' ? 0.32 : 0),
    roughness: 0.85,
    flatShading: true
  }), collapseUniforms);
  const rimTipMat = biome === 'ember_caldera'
    ? applyCollapseShader(new T.MeshStandardMaterial({ color: 0xffb347, emissive: 0xff5400, emissiveIntensity: 1.5, roughness: 0.3 }), collapseUniforms)
    : null;

  const colRockTop = new T.Color(fl.slabRockMid);
  const colRockDeep = new T.Color(fl.slabRockDeep);
  const postGeo = new T.CylinderGeometry(0.11, 0.13, 0.42, 8);
  const postCapGeo = new T.CylinderGeometry(0.16, 0.14, 0.07, 8);
  const lanternGeo = new T.OctahedronGeometry(0.11, 0);
  const pebblePropGeo = new T.DodecahedronGeometry(0.14, 0);
  const tuftPropGeo = new T.ConeGeometry(0.11, 0.26, 6);
  const worldOwnedGeos = [postGeo, postCapGeo, lanternGeo, pebblePropGeo, tuftPropGeo];
  const worldOwnedMats = [
    islandTopMat, cliffSideMat, skirtMat, rimBorderMat, pitRimMat, contactGlowMat, emblemMat,
    bridgeDeckMat, bridgeCurbMat, bridgePostMat, bridgeBeamMat, bridgePierMat, lanternMat,
    rimPebbleMat, rimTuftMat
  ];
  if (bridgeGlowTrimMat) worldOwnedMats.push(bridgeGlowTrimMat);
  if (rimTipMat) worldOwnedMats.push(rimTipMat);

  const islandPlatforms = initialPlatforms.filter((p) => p.role !== 'bridge');
  const bridgeDaisPlatforms = initialPlatforms.filter((p) => p.role === 'bridge' && p.kind === 'circle');
  const rectBridgePlatforms = initialPlatforms.filter((p) => p.role === 'bridge' && p.kind === 'rect');
  const pointInsideAnyPit = (wx, wz, pad = -0.04) => {
    for (let k = 0; k < initialPits.length; k++) {
      if (isPointOnPlatform(wx, wz, initialPits[k], pad)) return true;
    }
    return false;
  };
  const pointInsideSolidIsland = (wx, wz, pad = 0.05) => {
    for (let k = 0; k < bridgeDaisPlatforms.length; k++) {
      if (isPointOnPlatform(wx, wz, bridgeDaisPlatforms[k], pad)) return true;
    }
    if (pointInsideAnyPit(wx, wz, -0.06)) return false;
    for (let k = 0; k < islandPlatforms.length; k++) {
      if (isPointOnPlatform(wx, wz, islandPlatforms[k], pad)) return true;
    }
    return false;
  };

  function findExposedBridgeIntervals(pf, zOffset, sampleN = 96) {
    const len = 2 * pf.hx;
    const isExposed = (lx) => {
      const wx = pf.x + pf.ux * lx - pf.uy * zOffset;
      const wz = pf.y + pf.uy * lx + pf.ux * zOffset;
      return !pointInsideSolidIsland(wx, wz, 0.04);
    };
    const refineEdge = (expX, solidX) => {
      let lo = expX;
      let hi = solidX;
      for (let it = 0; it < 6; it++) {
        const mid = 0.5 * (lo + hi);
        if (isExposed(mid)) lo = mid;
        else hi = mid;
      }
      return lo;
    };
    const intervals = [];
    let inRun = false;
    let runStart = -pf.hx;
    let prevLx = -pf.hx;
    for (let si = 0; si <= sampleN; si++) {
      const lx = -pf.hx + (si / sampleN) * len;
      const exp = isExposed(lx);
      if (exp && !inRun) {
        runStart = si === 0 ? lx : refineEdge(lx, prevLx);
        inRun = true;
      } else if (!exp && inRun) {
        const runEnd = refineEdge(prevLx, lx);
        if (runEnd - runStart >= 0.28) intervals.push([runStart, runEnd]);
        inRun = false;
      }
      prevLx = lx;
    }
    if (inRun) {
      const runEnd = pf.hx;
      if (runEnd - runStart >= 0.28) intervals.push([runStart, runEnd]);
    }
    return intervals;
  }

  const platformEntries = [];
  const seenIslands = [];
  const pitRimMeshes = [];
  const claimedPitIndices = new Set();

  initialPlatforms.forEach((pf, idx) => {
    const seed = idx * 173 + 41;
    const pg = new T.Group();
    pg.position.set(pf.x, 0, pf.y);

    const oriented = new T.Group();
    if (pf.kind === 'rect') {
      oriented.rotation.y = -Math.atan2(pf.uy, pf.ux);
    }
    if (pf.role !== 'bridge') {
      const islandIdx = seenIslands.length;
      const overlapsEarlier = seenIslands.some((prev) => platformsOverlap(pf, prev, 0.2));
      if (overlapsEarlier) {
        oriented.position.y = -0.016 * islandIdx;
      }
      seenIslands.push(pf);
    }
    pg.add(oriented);

    const minDist = minDistToOrigin(pf);
    const centerDist = Math.hypot(pf.x, pf.y);
    const dirX = centerDist > 1e-4 ? pf.x / centerDist : Math.cos(idx * 1.3);
    const dirZ = centerDist > 1e-4 ? pf.y / centerDist : Math.sin(idx * 1.3);
    const tiltAxis = new T.Vector3(dirZ, 0, -dirX).normalize();
    const rollAxis = new T.Vector3(dirX, 0, dirZ).normalize();

    if (pf.role === 'bridge' && pf.kind === 'rect') {
      // --- Sculpted Arched Diorama Bridge Spanning Over Pits or Chasms ---
      const len = 2 * pf.hx;
      const wid = 2 * pf.hy;

      // 1. Solid bridge deck (flush at walkable y = -0.012; inset width slightly so deck & curb faces are never coplanar)
      const deckH = biome === 'astral_well' ? 0.55 : 0.20;
      const deckWid = Math.max(0.24, wid - 0.016);
      const deckGeo = new T.BoxGeometry(len, deckH, deckWid);
      applyBridgeDeckUVs(deckGeo, len, deckH, deckWid, 2.6);
      const deckMesh = new T.Mesh(deckGeo, [
        bridgeCurbMat, bridgeCurbMat, bridgeDeckMat, bridgeBeamMat, bridgeCurbMat, bridgeCurbMat
      ]);
      deckMesh.position.y = -0.012 - deckH * 0.5;
      deckMesh.castShadow = true;
      deckMesh.receiveShadow = true;
      oriented.add(deckMesh);

      // 2. Split curbs, glow trims & bollards into contiguous exposed chasm sub-spans per side (never cuts across central islands!)
      const curbW = 0.19;
      const curbH = biome === 'astral_well' ? 0.28 : 0.24;
      const curbY = biome === 'astral_well' ? -0.02 : -0.01;
      for (const sgn of [-1, 1]) {
        const curbZ = sgn * (pf.hy - curbW * 0.5 + 0.008);
        const sideSpans = findExposedBridgeIntervals(pf, curbZ);
        for (let si = 0; si < sideSpans.length; si++) {
          const [segStart, segEnd] = sideSpans[si];
          const segLen = segEnd - segStart;
          const segCenter = 0.5 * (segStart + segEnd);

          const curbGeo = new T.BoxGeometry(segLen, curbH, curbW);
          const curb = new T.Mesh(curbGeo, bridgeCurbMat);
          curb.position.set(segCenter, curbY, curbZ);
          curb.castShadow = true;
          curb.receiveShadow = true;
          oriented.add(curb);

          if (bridgeGlowTrimMat && segLen > 0.42) {
            const strip = new T.Mesh(new T.BoxGeometry(Math.max(0.28, segLen - 0.24), 0.04, 0.05), bridgeGlowTrimMat);
            strip.position.set(segCenter, curbY + curbH * 0.5 + 0.015, curbZ);
            oriented.add(strip);
          }

          // 3. Sculpted cylindrical bollards + glowing lanterns ONLY along exposed chasm spans
          if (segLen >= 0.75) {
            const postInset = Math.min(0.28, segLen * 0.20);
            const spanUsable = Math.max(0.2, segLen - postInset * 2);
            const postCount = clamp(Math.round(spanUsable / 2.6) + 1, 2, 4);
            for (let pi = 0; pi < postCount; pi++) {
              const u = postCount === 1 ? 0 : (pi / (postCount - 1)) * 2 - 1;
              const px = segCenter + u * (segLen * 0.5 - postInset);
              const wxPost = pf.x + pf.ux * px - pf.uy * curbZ;
              const wzPost = pf.y + pf.uy * px + pf.ux * curbZ;
              if (pointInsideSolidIsland(wxPost, wzPost, 0.04)) continue;

              const post = new T.Mesh(postGeo, bridgePostMat);
              post.position.set(px, 0.18, curbZ);
              post.castShadow = true;
              post.receiveShadow = true;
              oriented.add(post);

              const cap = new T.Mesh(postCapGeo, bridgeCurbMat);
              cap.position.set(px, 0.40, curbZ);
              oriented.add(cap);

              const showLantern = pi === 0 || pi === postCount - 1;
              if (showLantern) {
                const lantern = new T.Mesh(lanternGeo, lanternMat);
                lantern.position.set(px, 0.51, curbZ);
                oriented.add(lantern);
              }
            }
          }
        }
      }

      // 4. Sculpted underside beams & dark support piers dipping into hazard ONLY on exposed centerline spans
      const beamY = -0.012 - deckH - 0.06;
      const girderGeo = new T.BoxGeometry(len * 0.94, 0.18, 0.20);
      for (const sgn of [-1, 1]) {
        const girder = new T.Mesh(girderGeo, bridgeBeamMat);
        girder.position.set(0, beamY, sgn * (pf.hy * 0.72));
        girder.castShadow = true;
        oriented.add(girder);
      }

      const sleeperCount = clamp(Math.round(len / 1.5), 2, 7);
      const sleeperGeo = new T.BoxGeometry(0.20, 0.16, wid * 0.90);
      for (let si = 0; si < sleeperCount; si++) {
        const u = sleeperCount === 1 ? 0 : (si / (sleeperCount - 1)) * 2 - 1;
        const sleeper = new T.Mesh(sleeperGeo, bridgeBeamMat);
        sleeper.position.set(u * (pf.hx * 0.78), beamY + 0.01, 0);
        oriented.add(sleeper);
      }

      const centerSpans = findExposedBridgeIntervals(pf, 0);
      const pierGeo = new T.CylinderGeometry(0.22, 0.34, 1.75, 8);
      for (let ci = 0; ci < centerSpans.length; ci++) {
        const [cStart, cEnd] = centerSpans[ci];
        const cLen = cEnd - cStart;
        if (cLen < 0.9) continue;
        const cMid = 0.5 * (cStart + cEnd);
        const pierCount = cLen > 5.0 ? 2 : 1;
        for (let pi = 0; pi < pierCount; pi++) {
          const px = pierCount === 1 ? cMid : cMid + (pi === 0 ? -cLen * 0.28 : cLen * 0.28);
          for (const sgnZ of [-1, 1]) {
            const pier = new T.Mesh(pierGeo, bridgePierMat);
            pier.position.set(px, -1.06, sgnZ * (pf.hy * 0.64));
            pier.castShadow = true;
            oriented.add(pier);
          }
        }
      }
    } else {
      // --- Physically Carved Tabletop Diorama Island or Suspended Circular Dais ---
      const isBridgeDais = pf.role === 'bridge';
      const isAstralDais = isBridgeDais && biome === 'astral_well';
      const slabDepth = isAstralDais ? 0.55 : 1.8;
      const { geo: islandGeo, outerPts, carvedPitIndices } = buildCarvedIslandGeometry(
        pf,
        isBridgeDais ? [] : initialPits,
        seed,
        {
          bevelSize: isAstralDais ? 0.22 : 0.24,
          bevelThickness: isAstralDais ? 0.22 : 0.24,
          bevelSegments: 3,
          depth: slabDepth,
          topTileMeters: 6.4,
          sideTileMeters: 3.8
        }
      );

      const islandMesh = new T.Mesh(islandGeo, [islandTopMat, cliffSideMat]);
      islandMesh.castShadow = true;
      islandMesh.receiveShadow = true;
      oriented.add(islandMesh);

      if (isAstralDais && pf.kind === 'circle') {
        // Solid dark obsidian underbelly plinth beneath the astral central dais for unmistakable grounded mass
        const underH = 0.42;
        const underGeo = new T.CylinderGeometry(Math.max(0.5, pf.r - 0.16), Math.max(0.4, pf.r - 0.58), underH, 36);
        const underMesh = new T.Mesh(underGeo, bridgeBeamMat);
        underMesh.position.y = -(slabDepth + 0.22) - underH * 0.42;
        underMesh.castShadow = true;
        underMesh.receiveShadow = true;
        oriented.add(underMesh);
      }

      // Subtle painted outer rim accent border hugging walkable edge
      const rimGeo = buildPlatformContactCollarGeometry(pf, -0.18, -0.02);
      const rimMesh = new T.Mesh(rimGeo, rimBorderMat);
      rimMesh.position.y = 0.011;
      oriented.add(rimMesh);

      // Central sanctuary emblem on origin island or suspended central dais
      if (minDist < 0.05 && (isBridgeDais || !pointInsideAnyPit(0, 0, 1.4))) {
        const span = pf.kind === 'circle' ? pf.r : Math.min(pf.hx, pf.hy);
        if (span >= 2.2) {
          const embMesh = new T.Mesh(new T.CircleGeometry(Math.min(2.6, span * 0.68), 40), emblemMat);
          embMesh.rotation.x = -Math.PI / 2;
          embMesh.position.y = 0.007;
          oriented.add(embMesh);
        }
      }

      // Recessed hollow rocky outer cliff skirt (never blocks carved interior pits!)
      const skirtGeo = buildOuterCliffSkirtGeometry(pf, -0.32, -2.06, seed, colRockTop, colRockDeep);
      const skirtMesh = new T.Mesh(skirtGeo, skirtMat);
      skirtMesh.castShadow = true;
      skirtMesh.receiveShadow = true;
      oriented.add(skirtMesh);

      // Hazard contact glow / seafoam collar hugging outer cliff skirt at water/magma line (y = -1.31)
      const outerContactGeo = buildPlatformContactCollarGeometry(pf, -0.06, 0.42);
      const outerContactMesh = new T.Mesh(outerContactGeo, contactGlowMat);
      outerContactMesh.position.y = -1.31;
      oriented.add(outerContactMesh);

      // Delicate non-playable outer rim micro-props (volcanic pebbles & ember-tipped scrub tufts / coastal moss stones)
      const propCount = clamp(Math.round(outerPts.length * 0.22), 5, 12);
      for (let k = 0; k < propCount; k++) {
        const ptIdx = Math.floor((k / propCount) * outerPts.length);
        const [sx, sy] = outerPts[ptIdx];
        const lx = sx * 1.015;
        const lz = -sy * 1.015;
        // Skip if overlapping another island or near a bridge junction
        const iux = pf.kind === 'rect' ? pf.ux : 1;
        const iuy = pf.kind === 'rect' ? pf.uy : 0;
        const wx = pf.x + iux * lx - iuy * lz;
        const wz = pf.y + iuy * lx + iux * lz;
        let nearBridge = false;
        for (let b = 0; b < initialPlatforms.length; b++) {
          if (initialPlatforms[b].role === 'bridge' && isPointOnPlatform(wx, wz, initialPlatforms[b], 0.55)) {
            nearBridge = true;
            break;
          }
        }
        if (nearBridge) continue;

        const pSeed = seed + k * 53;
        const pebble = new T.Mesh(pebblePropGeo, rimPebbleMat);
        const pSc = 0.72 + hash01(pSeed) * 0.75;
        pebble.scale.set(pSc * 1.2, pSc * 0.65, pSc);
        pebble.position.set(lx, 0.02, lz);
        pebble.rotation.set(hash01(pSeed + 3), hash01(pSeed + 7) * Math.PI, hash01(pSeed + 11));
        pebble.castShadow = true;
        oriented.add(pebble);

        if (hash01(pSeed + 19) > 0.42) {
          const tuft = new T.Mesh(tuftPropGeo, rimTuftMat);
          const tSc = 0.75 + hash01(pSeed + 23) * 0.6;
          tuft.scale.setScalar(tSc);
          tuft.position.set(lx * 0.99, 0.10 * tSc, lz * 0.99);
          tuft.rotation.z = (hash01(pSeed + 29) - 0.5) * 0.32;
          oriented.add(tuft);
          if (rimTipMat) {
            const tip = new T.Mesh(lanternGeo, rimTipMat);
            tip.scale.setScalar(0.32 * tSc);
            tip.position.set(lx * 0.99, 0.24 * tSc, lz * 0.99);
            oriented.add(tip);
          }
        }
      }

      // Record carved pits attached to this island so they tumble with it if the island ever shrinks away
      for (const pi of carvedPitIndices) {
        claimedPitIndices.add(pi);
        const pit = initialPits[pi];
        const pitGroup = new T.Group();
        const dx = pit.x - pf.x;
        const dz = pit.y - pf.y;
        const iux = pf.kind === 'rect' ? pf.ux : 1;
        const iuy = pf.kind === 'rect' ? pf.uy : 0;
        pitGroup.position.set(dx * iux + dz * iuy, 0, -dx * iuy + dz * iux);
        if (pit.kind === 'rect') {
          const pitYaw = -Math.atan2(pit.uy, pit.ux);
          const pfYaw = pf.kind === 'rect' ? -Math.atan2(pf.uy, pf.ux) : 0;
          pitGroup.rotation.y = pitYaw - pfYaw;
        }
        // Painted glowing inner pit lip ring clipped cleanly wherever safe bridges cross over (y = 0.016)
        const lipGeo = buildClippedPitRingGeometry(pit, -0.02, 0.16, rectBridgePlatforms);
        const lipMesh = new T.Mesh(lipGeo, pitRimMat);
        lipMesh.position.y = 0.016;
        pitGroup.add(lipMesh);
        pitRimMeshes.push(lipMesh);

        // Lower pit wall hazard contact glow / seafoam ring at y = -1.31
        const innerContactGeo = buildPitRingGeometry(pit, -0.34, 0.04);
        const innerContactMesh = new T.Mesh(innerContactGeo, contactGlowMat);
        innerContactMesh.position.y = -1.31;
        pitGroup.add(innerContactMesh);

        oriented.add(pitGroup);
      }
    }

    group.add(pg);

    const collapseR = minDist > 0.05 ? (minDist - 0.15) : -100;
    platformEntries.push({
      pf,
      pg,
      baseX: pf.x,
      baseZ: pf.y,
      dirX,
      dirZ,
      tiltAxis,
      rollAxis,
      collapseR,
      driftSpeed: 1.25 + hash01(seed * 29) * 0.75,
      tumbleSpeed: 0.72 + hash01(seed * 37) * 0.48,
      rollSpeed: (hash01(seed * 43) - 0.5) * 0.7,
      phase: hash01(seed * 59) * Math.PI * 2
    });
  });

  // Fallback pit rim glow & contact rings for any pit spanning outside a single island
  for (let pi = 0; pi < initialPits.length; pi++) {
    if (claimedPitIndices.has(pi)) continue;
    const pit = initialPits[pi];
    const pitGroup = new T.Group();
    pitGroup.position.set(pit.x, 0, pit.y);
    if (pit.kind === 'rect') {
      pitGroup.rotation.y = -Math.atan2(pit.uy, pit.ux);
    }
    const lipMesh = new T.Mesh(buildClippedPitRingGeometry(pit, -0.02, 0.16, rectBridgePlatforms), pitRimMat);
    lipMesh.position.y = 0.016;
    const innerContactMesh = new T.Mesh(buildPitRingGeometry(pit, -0.34, 0.04), contactGlowMat);
    innerContactMesh.position.y = -1.31;
    pitGroup.add(lipMesh, innerContactMesh);
    pitRimMeshes.push(lipMesh);
    group.add(pitGroup);
  }

  // Compute exact outer island extent so collapse chunks & GLSL atmospheric mist hug the true diorama perimeter
  let arenaExtent = 0;
  for (let i = 0; i < initialPlatforms.length; i++) {
    const pf = initialPlatforms[i];
    const reach = pf.kind === 'circle'
      ? Math.hypot(pf.x, pf.y) + pf.r
      : Math.hypot(pf.x, pf.y) + Math.hypot(pf.hx, pf.hy);
    if (reach > arenaExtent) arenaExtent = reach;
  }
  arenaExtent = arenaExtent > 1 ? clamp(arenaExtent, 8, Math.max(initialRadius, 15.6)) : initialRadius;

  // Sculpted 3D falling stone slab chunks (~150) synchronized 1:1 with the GPU geological fracture edge
  const pointOnWalkable = (wx, wz, pad = 0.14) => {
    if (pointInsideSolidIsland(wx, wz, pad)) return true;
    for (let k = 0; k < rectBridgePlatforms.length; k++) {
      if (isPointOnPlatform(wx, wz, rectBridgePlatforms[k], pad)) return true;
    }
    return false;
  };

  const islandColors = fl.islandColors.map((hex) => new T.Color(hex));
  const chunkLipCol = new T.Color(fl.slabLipColor);
  const chunkCrackTint = new T.Color(fl.crackTint);
  const chunkCrackEmissive = new T.Color(fl.crackEmissive);
  const chunkGeos = [];
  const tmpChunkTop = new T.Color();
  for (let vi = 0; vi < 8; vi++) {
    sampleIslandSurfaceColor(0.2 + (vi / 8) * 0.72, vi * 173 + 29, islandColors, tmpChunkTop);
    const geo = buildCollapseChunkGeometry(
      0.72 + hash01(vi * 41 + 7) * 0.24,
      0.38 + hash01(vi * 59 + 11) * 0.16,
      0.78 + hash01(vi * 73 + 13) * 0.46,
      tmpChunkTop.clone(),
      chunkLipCol,
      colRockTop,
      colRockDeep,
      vi * 317 + 19
    );
    chunkGeos.push(geo);
    worldOwnedGeos.push(geo);
  }

  const collapseChunks = [];
  const chunkStartR = Math.max(0.85, minRadius + 0.35);
  const chunkEndR = Math.max(arenaExtent + 0.15, initialRadius + 0.15);
  const radialStep = 1.32;
  const arcSpacing = 1.72;
  const maxCollapseChunks = 280;
  let chunkIdx = 0;
  for (let ringR = chunkEndR, ri = 0; ringR >= chunkStartR - 0.05 && collapseChunks.length < maxCollapseChunks; ringR -= radialStep, ri++) {
    const clampedRingR = Math.max(chunkStartR, ringR);
    const count = clamp(Math.round((2 * Math.PI * clampedRingR) / arcSpacing), 8, 46);
    const angStep = (Math.PI * 2) / count;
    const angOffset = (ri % 2 === 1) ? angStep * 0.5 : 0;
    for (let si = 0; si < count && collapseChunks.length < maxCollapseChunks; si++) {
      const seed = ri * 991 + si * 137 + 23;
      const jitterR = (hash01(seed * 7) - 0.5) * 0.42;
      const jitterA = (hash01(seed * 13) - 0.5) * angStep * 0.42;
      const r = Math.max(chunkStartR, clampedRingR + jitterR);
      const a = angOffset + (si + 0.5) * angStep + jitterA;
      const wx = Math.cos(a) * r;
      const wz = Math.sin(a) * r;
      if (!pointOnWalkable(wx, wz, 0.14)) continue;

      const mat = new T.MeshStandardMaterial({
        color: 0xffffff,
        vertexColors: true,
        roughness: biome === 'frost_fissure' ? 0.56 : 0.88,
        metalness: biome === 'astral_well' ? 0.12 : 0.04,
        flatShading: true
      });
      const mesh = new T.Mesh(chunkGeos[chunkIdx % chunkGeos.length], mat);
      mesh.castShadow = true;
      mesh.receiveShadow = true;
      mesh.visible = false;
      group.add(mesh);

      const dist = Math.hypot(wx, wz);
      const dirX = dist > 1e-4 ? wx / dist : Math.cos(a);
      const dirZ = dist > 1e-4 ? wz / dist : Math.sin(a);
      const tiltAxis = new T.Vector3(dirZ, 0, -dirX).normalize();
      const rollAxis = new T.Vector3(dirX, 0, dirZ).normalize();
      const collapseR = dist + computeCollapseJag(wx, wz);

      collapseChunks.push({
        mesh,
        mat,
        baseX: wx,
        baseZ: wz,
        dirX,
        dirZ,
        tiltAxis,
        rollAxis,
        collapseR,
        baseYaw: hash01(seed * 29) * Math.PI * 2,
        scaleXZ: 0.84 + hash01(seed * 31) * 0.36,
        scaleY: 0.85 + hash01(seed * 37) * 0.35,
        driftSpeed: 0.95 + hash01(seed * 41) * 0.72,
        tumbleSpeed: 1.55 + hash01(seed * 43) * 1.35,
        rollSpeed: (hash01(seed * 47) - 0.5) * 2.1,
        phase: hash01(seed * 59) * Math.PI * 2
      });
      chunkIdx++;
    }
  }

  // Deterministic sculpted crumbling stone pebbles & dust cascading along the active fracture lip
  const pebbleGeo = new T.IcosahedronGeometry(0.14, 0);
  const pebbleMats = fl.pebbleColors.map(
    (hex) => new T.MeshStandardMaterial({ color: hex, roughness: 0.90, flatShading: true })
  );
  const pebbles = [];
  for (let k = 0; k < 48; k++) {
    const m = new T.Mesh(pebbleGeo, pebbleMats[k % pebbleMats.length]);
    m.visible = false;
    group.add(m);
    pebbles.push({
      m,
      cycle: 0.88 + hash01(k * 53 + 11) * 0.62,
      offset: hash01(k * 97 + 3),
      baseScale: 0.68 + hash01(k * 41 + 7) * 0.95,
      drift: 0.90 + hash01(k * 67 + 13) * 1.25
    });
  }

  // Diorama atmosphere: animated GLSL hazard plane + upward pit bounce lights + particles
  const skyAtm = buildSkyAtmosphere(group, arenaExtent, theme, initialPits);
  const collapseDepthMat = attachCollapseShadowClip(group, collapseUniforms);
  worldOwnedMats.push(collapseDepthMat);
  scene.add(group);

  const tmpQuatBase = new T.Quaternion();
  const tmpQuatTilt = new T.Quaternion();
  const tmpQuatRoll = new T.Quaternion();
  const upAxis = new T.Vector3(0, 1, 0);

  return {
    update(currentRadius, sec, shrinking) {
      const safeRate = Math.max(0.05, shrinkRate);
      const startProgress = shrinking ? clamp((initialRadius - currentRadius) / 0.45, 0, 1) : 0;
      const startEdgeR = Math.max(arenaExtent + 0.65, initialRadius + 0.55);
      const effCollapseR = shrinking ? lerp(startEdgeR, currentRadius, startProgress) : 999.0;
      const postEndSec = currentRadius <= minRadius + 1e-3 && Number.isFinite(shrinkEndSec)
        ? Math.max(0, sec - shrinkEndSec)
        : 0;

      collapseUniforms.uCollapseR.value = effCollapseR;
      collapseUniforms.uShrinking.value = shrinking ? 1.0 : 0.0;
      collapseUniforms.uTime.value = sec;

      // Platforms stay anchored as the radial fracture line eats inward chunk-by-chunk,
      // hiding completely once 100% clipped past their inner radius
      for (let i = 0; i < platformEntries.length; i++) {
        const item = platformEntries[i];
        const fullyClipped = shrinking && item.collapseR >= 0 && effCollapseR < item.collapseR - 0.55;
        item.pg.visible = !fullyClipped;
        item.pg.position.set(item.baseX, 0, item.baseZ);
        item.pg.quaternion.identity();
      }

      // Deterministic lifecycle for every 3D falling stone slab chunk (intact / cracking & shaking / plummeting)
      const shakeRamp = shrinking ? clamp(startProgress * 2.4, 0, 1) : 0;
      for (let i = 0; i < collapseChunks.length; i++) {
        const ch = collapseChunks[i];
        const margin = effCollapseR - ch.collapseR;
        if (!shrinking || margin > 0.72) {
          ch.mesh.visible = false;
          continue;
        }
        if (margin > 0) {
          const u = clamp(1 - margin / 0.72, 0, 1) * shakeRamp;
          if (u < 0.02) {
            ch.mesh.visible = false;
            continue;
          }
          const amp = 0.012 + 0.040 * u * u;
          const jx = Math.sin(sec * 50 + ch.phase * 13) * amp;
          const jz = Math.cos(sec * 56 + ch.phase * 17) * amp;
          const jy = 0.032 * u - 0.062 * u * u;
          ch.mesh.visible = true;
          ch.mesh.position.set(ch.baseX + jx, jy, ch.baseZ + jz);
          ch.mesh.scale.set(ch.scaleXZ, ch.scaleY, ch.scaleXZ);
          tmpQuatBase.setFromAxisAngle(upAxis, ch.baseYaw);
          tmpQuatTilt.setFromAxisAngle(ch.tiltAxis, 0.14 * u * u);
          ch.mesh.quaternion.copy(tmpQuatTilt).multiply(tmpQuatBase);
          ch.mat.color.copy(SLAB_INTACT_TINT).lerp(chunkCrackTint, u * 0.52);
          ch.mat.emissive.copy(chunkCrackEmissive);
          ch.mat.emissiveIntensity = u * u * (0.48 + 0.22 * Math.sin(sec * 16 + ch.phase));
        } else {
          const fallSec = (-margin) / safeRate + postEndSec;
          if (fallSec > 1.65) {
            ch.mesh.visible = false;
            continue;
          }
          ch.mesh.visible = true;
          const drift = fallSec * ch.driftSpeed;
          const fy = -0.055 - 0.5 * 14.5 * fallSec * fallSec;
          ch.mesh.position.set(ch.baseX + ch.dirX * drift, fy, ch.baseZ + ch.dirZ * drift);
          const sinkFade = fallSec > 1.12 ? clamp(1 - (fallSec - 1.12) / 0.53, 0.12, 1) : 1;
          ch.mesh.scale.set(ch.scaleXZ * sinkFade, ch.scaleY * sinkFade, ch.scaleXZ * sinkFade);
          tmpQuatBase.setFromAxisAngle(upAxis, ch.baseYaw);
          tmpQuatTilt.setFromAxisAngle(ch.tiltAxis, 0.14 + fallSec * ch.tumbleSpeed);
          tmpQuatRoll.setFromAxisAngle(ch.rollAxis, fallSec * ch.rollSpeed);
          ch.mesh.quaternion.copy(tmpQuatTilt).multiply(tmpQuatRoll).multiply(tmpQuatBase);
          const cool = clamp(fallSec / 0.55, 0, 1);
          ch.mat.color.copy(chunkCrackTint).lerp(SLAB_INTACT_TINT, cool * 0.65);
          ch.mat.emissive.copy(chunkCrackEmissive);
          ch.mat.emissiveIntensity = (1 - cool) * 0.55;
        }
      }

      // Gentle breathing glow on inner pit rim rings & water/magma contact collars
      const pitPulse = 0.5 + 0.5 * Math.sin(sec * 2.6);
      pitRimMat.emissiveIntensity = 0.88 + pitPulse * 0.36;
      contactGlowMat.opacity = (hz.contactOpacity ?? 0.58) * (0.85 + pitPulse * 0.25);

      const activeCrumble = shrinking && effCollapseR > minRadius + 0.03;
      for (let k = 0; k < pebbles.length; k++) {
        const pb = pebbles[k];
        if (!activeCrumble) {
          pb.m.visible = false;
          continue;
        }
        const raw = sec / pb.cycle + pb.offset;
        const cycleIdx = Math.floor(raw);
        const phase = raw - cycleIdx;
        const tF = phase * pb.cycle;
        const ang = hash01(k * 31 + cycleIdx * 131) * Math.PI * 2;
        const jag = computeCollapseJag(Math.cos(ang), Math.sin(ang));
        const edgeR = Math.max(0.5, effCollapseR - jag);
        const sx = Math.cos(ang) * edgeR;
        const sz = Math.sin(ang) * edgeR;
        if (!pointOnWalkable(sx, sz, 0.35)) {
          pb.m.visible = false;
          continue;
        }
        const rStart = edgeR + (hash01(k * 73 + cycleIdx * 17) - 0.45) * 0.38;
        const dist = rStart + tF * pb.drift;
        const py = 0.12 + 0.65 * tF - 0.5 * 14.5 * tF * tF;
        if (py < -2.6) {
          pb.m.visible = false;
          continue;
        }
        pb.m.visible = true;
        pb.m.position.set(Math.cos(ang) * dist, py, Math.sin(ang) * dist);
        pb.m.rotation.set(tF * 5.2 + k, tF * 3.9, tF * 4.4);
        pb.m.scale.setScalar(pb.baseScale * (1 - phase * 0.55));
      }

      skyAtm.update(sec);
    },
    dispose() {
      textures.forEach((t) => t.dispose());
      skyAtm.textures.forEach((t) => t.dispose());
      const geos = new Set();
      const mats = new Set();
      group.traverse((o) => {
        if (!o.isMesh) return;
        if (o.geometry) geos.add(o.geometry);
        if (Array.isArray(o.material)) o.material.forEach((m) => m && mats.add(m));
        else if (o.material) mats.add(o.material);
      });
      worldOwnedGeos.forEach((g) => g && geos.add(g));
      worldOwnedMats.forEach((m) => m && mats.add(m));
      skyAtm.ownedGeos?.forEach((g) => g && geos.add(g));
      skyAtm.ownedMats?.forEach((m) => m && mats.add(m));
      if (collapseDepthMat) mats.add(collapseDepthMat);
      geos.forEach((g) => g.dispose());
      mats.forEach((m) => m.dispose());
    }
  };
}

// ---------------------------------------------------------------------------
// Toon rendering: cel-shaded materials, ink outline pass, flat sky, world builder
// ---------------------------------------------------------------------------

let TOON_ACTIVE = false;
let toonGradientTex = null;
const TOON_MAT_KEYS = [
  'color', 'map', 'emissive', 'emissiveIntensity', 'transparent', 'opacity', 'side', 'depthWrite',
  'blending', 'vertexColors', 'alphaTest', 'fog', 'bumpMap', 'bumpScale'
];

function toonGradient() {
  if (!toonGradientTex) {
    // Three flat light bands: shadow, mid, lit.
    const data = new Uint8Array([96, 96, 96, 255, 176, 176, 176, 255, 255, 255, 255, 255]);
    toonGradientTex = new T.DataTexture(data, 3, 1, T.RGBAFormat);
    toonGradientTex.minFilter = T.NearestFilter;
    toonGradientTex.magFilter = T.NearestFilter;
    toonGradientTex.generateMipmaps = false;
    toonGradientTex.needsUpdate = true;
  }
  return toonGradientTex;
}

// Lit material factory for pillars and walls: cel-shaded in toon maps, PBR otherwise.
function litMat(params = {}) {
  if (!TOON_ACTIVE) return new T.MeshStandardMaterial(params);
  const p = {};
  for (const k of TOON_MAT_KEYS) {
    if (params[k] !== undefined) p[k] = params[k];
  }
  p.gradientMap = toonGradient();
  return new T.MeshToonMaterial(p);
}

function toonMat(color, extra = {}) {
  return new T.MeshToonMaterial({ color, gradientMap: toonGradient(), ...extra });
}

// Screen-space ink outline: the scene is drawn into a render target, then a full-screen pass
// darkens pixels where the (reciprocal) depth has a kink, i.e. silhouettes and creases. Planes
// have affine 1/z, so their Laplacian vanishes and flat ground gets no stray lines.
function makeOutlinePass(renderer, theme) {
  const rt = new T.WebGLRenderTarget(4, 4, { type: T.HalfFloatType, samples: 4 });
  rt.depthTexture = new T.DepthTexture(4, 4);
  const mat = new T.ShaderMaterial({
    uniforms: {
      tColor: { value: rt.texture },
      tDepth: { value: rt.depthTexture },
      uTexel: { value: new T.Vector2(0.25, 0.25) },
      uNear: { value: 0.2 },
      uFar: { value: 320 },
      uInk: { value: new T.Color(theme.toon.ink).convertSRGBToLinear() },
      uWidth: { value: 1.0 }
    },
    vertexShader: 'varying vec2 vUv;\nvoid main() { vUv = uv; gl_Position = vec4(position.xy, 0.0, 1.0); }',
    fragmentShader: [
      'uniform sampler2D tColor;',
      'uniform sampler2D tDepth;',
      'uniform vec2 uTexel;',
      'uniform float uNear;',
      'uniform float uFar;',
      'uniform vec3 uInk;',
      'uniform float uWidth;',
      'varying vec2 vUv;',
      'float invZ(vec2 uv) {',
      '  float z = texture2D(tDepth, uv).x * 2.0 - 1.0;',
      '  float lin = (2.0 * uNear * uFar) / (uFar + uNear - z * (uFar - uNear));',
      '  return 1.0 / lin;',
      '}',
      'void main() {',
      '  vec2 o = uTexel * uWidth;',
      '  float c = invZ(vUv);',
      '  float l = invZ(vUv - vec2(o.x, 0.0));',
      '  float r = invZ(vUv + vec2(o.x, 0.0));',
      '  float d = invZ(vUv - vec2(0.0, o.y));',
      '  float u = invZ(vUv + vec2(0.0, o.y));',
      '  float lap = abs(l + r + d + u - 4.0 * c) / max(c, 1e-5);',
      '  float jump = max(max(abs(l - c), abs(r - c)), max(abs(d - c), abs(u - c))) / max(c, 1e-5);',
      '  float ink = max(smoothstep(0.010, 0.030, lap), smoothstep(0.035, 0.09, jump));',
      '  vec4 col = texture2D(tColor, vUv);',
      '  gl_FragColor = vec4(mix(col.rgb, uInk, ink * 0.92), 1.0);',
      '  #include <tonemapping_fragment>',
      '  #include <colorspace_fragment>',
      '}'
    ].join('\n'),
    depthTest: false,
    depthWrite: false
  });
  const quadScene = new T.Scene();
  const quadGeo = new T.PlaneGeometry(2, 2);
  quadScene.add(new T.Mesh(quadGeo, mat));
  const quadCam = new T.OrthographicCamera(-1, 1, 1, -1, 0, 1);
  return {
    setSize(w, h, dpr) {
      const pw = Math.max(1, Math.round(w * dpr));
      const ph = Math.max(1, Math.round(h * dpr));
      rt.setSize(pw, ph);
      mat.uniforms.uTexel.value.set(1 / pw, 1 / ph);
      mat.uniforms.uWidth.value = Math.max(1.0, dpr * 0.9);
    },
    render(scene, camera) {
      renderer.setRenderTarget(rt);
      renderer.render(scene, camera);
      renderer.setRenderTarget(null);
      mat.uniforms.uNear.value = camera.near;
      mat.uniforms.uFar.value = camera.far;
      renderer.render(quadScene, quadCam);
    },
    dispose() {
      rt.dispose();
      rt.depthTexture?.dispose();
      mat.dispose();
      quadGeo.dispose();
    }
  };
}

// Flat banded sky with big rounded cartoon clouds (screen-space background).
function buildToonSkyTexture(theme) {
  const s = theme.toon;
  const w = 1024;
  const h = 512;
  const canvas = document.createElement('canvas');
  canvas.width = w;
  canvas.height = h;
  const ctx = canvas.getContext('2d');
  const grad = ctx.createLinearGradient(0, 0, 0, h);
  grad.addColorStop(0, s.sky[0]);
  grad.addColorStop(0.55, s.sky[1]);
  grad.addColorStop(1, s.sky[2]);
  ctx.fillStyle = grad;
  ctx.fillRect(0, 0, w, h);
  const cloud = (cx, cy, scale) => {
    const puffs = [[0, 0, 1], [-0.9, 0.18, 0.72], [0.95, 0.16, 0.78], [-0.42, -0.42, 0.7], [0.4, -0.5, 0.8]];
    ctx.fillStyle = s.cloudShade;
    for (const [dx, dy, r] of puffs) {
      ctx.beginPath();
      ctx.arc(cx + dx * 44 * scale, cy + dy * 44 * scale + 7 * scale, r * 44 * scale, 0, Math.PI * 2);
      ctx.fill();
    }
    ctx.fillStyle = s.cloud;
    for (const [dx, dy, r] of puffs) {
      ctx.beginPath();
      ctx.arc(cx + dx * 44 * scale, cy + dy * 44 * scale, r * 44 * scale, 0, Math.PI * 2);
      ctx.fill();
    }
  };
  const seedBase = theme.key.length * 7;
  for (let k = 0; k < 7; k++) {
    const x = hash01(seedBase + k * 13) * w;
    const y = h * (0.12 + 0.62 * hash01(seedBase + k * 29));
    cloud(x, y, 0.55 + 0.75 * hash01(seedBase + k * 41));
  }
  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  return tex;
}

// Tileable flat-color pattern for a ground, deck or void surface.
function buildToonPatternTexture(kind, base, alt, ink, size = 256) {
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  ctx.fillStyle = base;
  ctx.fillRect(0, 0, size, size);
  const S = size;
  const rnd = (k) => hash01(k * 7919 + kind.length * 31);
  const wrapCircle = (x, y, r, fill) => {
    ctx.fillStyle = fill;
    for (const ox of [-S, 0, S]) {
      for (const oy of [-S, 0, S]) {
        ctx.beginPath();
        ctx.arc(x + ox, y + oy, r, 0, Math.PI * 2);
        ctx.fill();
      }
    }
  };
  if (kind === 'checker') {
    ctx.fillStyle = alt;
    ctx.fillRect(S / 2, 0, S / 2, S / 2);
    ctx.fillRect(0, S / 2, S / 2, S / 2);
  } else if (kind === 'chips') {
    for (let k = 0; k < 9; k++) wrapCircle(rnd(k) * S, rnd(k + 50) * S, 7 + rnd(k + 90) * 7, k % 4 === 0 ? alt : ink);
  } else if (kind === 'dots' || kind === 'stars') {
    for (let k = 0; k < 26; k++) wrapCircle(rnd(k) * S, rnd(k + 50) * S, 1.5 + rnd(k + 90) * (kind === 'stars' ? 2.5 : 7), alt);
  } else if (kind === 'studs') {
    ctx.fillStyle = alt;
    for (let i = 0; i < 2; i++) {
      for (let j = 0; j < 2; j++) {
        const cx = S * (0.25 + 0.5 * i);
        const cy = S * (0.25 + 0.5 * j);
        ctx.beginPath();
        ctx.arc(cx, cy, S * 0.15, 0, Math.PI * 2);
        ctx.fill();
        ctx.strokeStyle = ink;
        ctx.lineWidth = 4;
        ctx.stroke();
      }
    }
  } else if (kind === 'grid') {
    ctx.strokeStyle = ink;
    ctx.lineWidth = 4;
    ctx.strokeRect(2, 2, S - 4, S - 4);
    ctx.globalAlpha = 0.35;
    ctx.beginPath();
    ctx.moveTo(S / 2, 0);
    ctx.lineTo(S / 2, S);
    ctx.moveTo(0, S / 2);
    ctx.lineTo(S, S / 2);
    ctx.stroke();
    ctx.globalAlpha = 1;
  } else if (kind === 'rivets') {
    ctx.strokeStyle = ink;
    ctx.lineWidth = 3;
    ctx.strokeRect(1.5, 1.5, S - 3, S - 3);
    for (const [x, y] of [[0.12, 0.12], [0.88, 0.12], [0.12, 0.88], [0.88, 0.88]]) {
      wrapCircle(x * S, y * S, 7, ink);
      wrapCircle(x * S - 2, y * S - 2, 3, alt);
    }
  } else if (kind === 'veins') {
    ctx.strokeStyle = ink;
    ctx.lineWidth = 3;
    for (let k = 0; k < 3; k++) {
      const y = S * (0.2 + 0.3 * k);
      ctx.beginPath();
      ctx.moveTo(0, y);
      ctx.bezierCurveTo(S * 0.33, y - 16, S * 0.66, y + 16, S, y);
      ctx.stroke();
    }
    for (let k = 0; k < 10; k++) wrapCircle(rnd(k) * S, rnd(k + 40) * S, 2.5, alt);
  } else if (kind === 'leaves') {
    for (let k = 0; k < 16; k++) {
      const x = rnd(k) * S;
      const y = rnd(k + 30) * S;
      const r = 6 + rnd(k + 60) * 9;
      ctx.save();
      ctx.translate(x, y);
      ctx.rotate(rnd(k + 90) * Math.PI * 2);
      ctx.fillStyle = k % 2 ? ink : alt;
      ctx.beginPath();
      for (let p = 0; p < 5; p++) {
        const a = (p / 5) * Math.PI * 2;
        ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r);
        ctx.lineTo(Math.cos(a + 0.63) * r * 0.45, Math.sin(a + 0.63) * r * 0.45);
      }
      ctx.closePath();
      ctx.fill();
      ctx.restore();
    }
  } else if (kind === 'sand') {
    for (let k = 0; k < 60; k++) wrapCircle(rnd(k) * S, rnd(k + 70) * S, 1.2 + rnd(k + 140) * 1.8, k % 3 ? ink : alt);
  } else if (kind === 'ripples' || kind === 'waves') {
    ctx.strokeStyle = alt;
    ctx.lineWidth = 5;
    ctx.lineCap = 'round';
    for (let k = 0; k < 6; k++) {
      const x = rnd(k) * S;
      const y = rnd(k + 20) * S;
      ctx.beginPath();
      if (kind === 'ripples') {
        ctx.arc(x, y, 10 + rnd(k + 40) * 14, Math.PI * 1.1, Math.PI * 1.9);
      } else {
        ctx.moveTo(x - 22, y);
        ctx.quadraticCurveTo(x - 11, y - 10, x, y);
        ctx.quadraticCurveTo(x + 11, y + 10, x + 22, y);
      }
      ctx.stroke();
    }
  } else if (kind === 'gears') {
    ctx.strokeStyle = alt;
    ctx.lineWidth = 6;
    for (let k = 0; k < 3; k++) {
      const x = rnd(k) * S;
      const y = rnd(k + 9) * S;
      const r = 18 + rnd(k + 18) * 16;
      ctx.beginPath();
      ctx.arc(x, y, r, 0, Math.PI * 2);
      ctx.stroke();
      for (let t = 0; t < 8; t++) {
        const a = (t / 8) * Math.PI * 2;
        ctx.beginPath();
        ctx.moveTo(x + Math.cos(a) * r, y + Math.sin(a) * r);
        ctx.lineTo(x + Math.cos(a) * (r + 8), y + Math.sin(a) * (r + 8));
        ctx.stroke();
      }
    }
  } else if (kind === 'grass') {
    // Grass tufts in two greens, plus a few tiny flowers.
    ctx.lineCap = 'round';
    for (let k = 0; k < 70; k++) {
      const x = rnd(k) * S;
      const y = rnd(k + 300) * S;
      ctx.strokeStyle = k % 3 === 0 ? alt : ink;
      ctx.lineWidth = 2.2;
      ctx.beginPath();
      ctx.moveTo(x - 3, y - 6);
      ctx.lineTo(x, y);
      ctx.lineTo(x + 3, y - 7);
      ctx.moveTo(x, y);
      ctx.lineTo(x + 0.5, y - 8);
      ctx.stroke();
    }
    for (let k = 0; k < 7; k++) wrapCircle(rnd(k + 600) * S, rnd(k + 700) * S, 2.6, k % 2 ? '#fff7b0' : '#ffffff');
  } else if (kind === 'snow') {
    // Soft snow with patches of rock showing through and a few sparkles.
    for (let k = 0; k < 6; k++) wrapCircle(rnd(k) * S, rnd(k + 40) * S, 10 + rnd(k + 80) * 16, alt);
    for (let k = 0; k < 4; k++) wrapCircle(rnd(k + 120) * S, rnd(k + 160) * S, 4 + rnd(k + 200) * 5, ink);
    for (let k = 0; k < 18; k++) wrapCircle(rnd(k + 240) * S, rnd(k + 280) * S, 1.4, '#ffffff');
  } else if (kind === 'ice') {
    // Clear ice with hairline cracks.
    for (let k = 0; k < 5; k++) wrapCircle(rnd(k) * S, rnd(k + 40) * S, 16 + rnd(k + 80) * 20, alt);
    ctx.strokeStyle = ink;
    ctx.lineWidth = 2;
    for (let k = 0; k < 7; k++) {
      let x = rnd(k + 300) * S;
      let y = rnd(k + 340) * S;
      ctx.beginPath();
      ctx.moveTo(x, y);
      for (let j = 0; j < 4; j++) {
        x += (rnd(k * 9 + j) - 0.5) * 70;
        y += (rnd(k * 9 + j + 50) - 0.5) * 70;
        ctx.lineTo(x, y);
      }
      ctx.stroke();
    }
  } else if (kind === 'dunes') {
    // Wind ripples across the sand.
    ctx.strokeStyle = ink;
    ctx.lineWidth = 3;
    ctx.lineCap = 'round';
    for (let k = 0; k < 7; k++) {
      const y0 = (k + 0.5) * (S / 7);
      ctx.beginPath();
      for (let x = -10; x <= S + 10; x += 8) {
        const y = y0 + Math.sin((x / S) * Math.PI * 2 * 2 + k) * 6;
        if (x === -10) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.stroke();
    }
    for (let k = 0; k < 30; k++) wrapCircle(rnd(k + 400) * S, rnd(k + 450) * S, 1.3, alt);
  } else if (kind === 'moss') {
    // Forest floor: moss patches, clover dots and fallen leaves.
    for (let k = 0; k < 8; k++) wrapCircle(rnd(k) * S, rnd(k + 40) * S, 12 + rnd(k + 80) * 14, alt);
    for (let k = 0; k < 24; k++) wrapCircle(rnd(k + 200) * S, rnd(k + 240) * S, 2.2, ink);
    for (let k = 0; k < 6; k++) wrapCircle(rnd(k + 500) * S, rnd(k + 540) * S, 3.2, k % 2 ? '#d9b44a' : '#c9863a');
  } else if (kind === 'basalt') {
    // Dark basalt plates split by glowing cracks.
    for (let k = 0; k < 6; k++) wrapCircle(rnd(k) * S, rnd(k + 40) * S, 18 + rnd(k + 80) * 18, alt);
    ctx.strokeStyle = ink;
    ctx.lineWidth = 3;
    ctx.lineJoin = 'round';
    for (let k = 0; k < 6; k++) {
      let x = rnd(k + 300) * S;
      let y = rnd(k + 340) * S;
      ctx.beginPath();
      ctx.moveTo(x, y);
      for (let j = 0; j < 5; j++) {
        x += (rnd(k * 11 + j) - 0.5) * 80;
        y += (rnd(k * 11 + j + 60) - 0.5) * 80;
        ctx.lineTo(x, y);
      }
      ctx.stroke();
    }
  } else if (kind === 'planks') {
    ctx.strokeStyle = ink;
    ctx.lineWidth = 4;
    for (let k = 0; k <= 4; k++) {
      ctx.beginPath();
      ctx.moveTo((k * S) / 4, 0);
      ctx.lineTo((k * S) / 4, S);
      ctx.stroke();
    }
  }
  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  tex.wrapS = T.RepeatWrapping;
  tex.wrapT = T.RepeatWrapping;
  tex.anisotropy = 4;
  return tex;
}

// Contour of a platform/pit footprint in world XZ (engine x, engine y).
function toonContour(pf, pad = 0, segs = 72, cornerR = 0.45) {
  const pts = [];
  if (pf.kind === 'rect') {
    const hx = Math.max(0.05, pf.hx + pad);
    const hy = Math.max(0.05, pf.hy + pad);
    const cr = Math.min(cornerR, hx * 0.3, hy * 0.3);
    const local = makeRoundedRectContourPoints(hx, hy, cr, 6);
    for (const p of local) {
      const lx = p[0] ?? p.x;
      const ly = p[1] ?? p.y;
      pts.push([pf.x + pf.ux * lx - pf.uy * ly, pf.y + pf.uy * lx + pf.ux * ly]);
    }
  } else {
    const r = Math.max(0.05, pf.r + pad);
    for (let k = 0; k < segs; k++) {
      const a = (k / segs) * Math.PI * 2;
      pts.push([pf.x + Math.cos(a) * r, pf.y + Math.sin(a) * r]);
    }
  }
  return pts;
}

function toonPointInFootprint(x, z, pf, pad = 0) {
  if (pf.kind === 'rect') {
    const dx = x - pf.x;
    const dz = z - pf.y;
    const lx = dx * pf.ux + dz * pf.uy;
    const lz = -dx * pf.uy + dz * pf.ux;
    return Math.abs(lx) <= pf.hx + pad && Math.abs(lz) <= pf.hy + pad;
  }
  return Math.hypot(x - pf.x, z - pf.y) <= pf.r + pad;
}

function toonFootprintInside(inner, outer, margin = 0.05) {
  return toonContour(inner, 0, 24).every(([x, z]) => toonPointInFootprint(x, z, outer, -margin));
}

// Extruded slab whose top face sits at y = topY; shape coordinates are (x, -z).
function toonSlabGeometry(outerPts, holes, depth, topY) {
  const shape = new T.Shape(outerPts.map(([x, z]) => new T.Vector2(x, -z)));
  for (const h of holes) {
    const path = new T.Path(h.map(([x, z]) => new T.Vector2(x, -z)));
    shape.holes.push(path);
  }
  const geo = new T.ExtrudeGeometry(shape, {
    depth,
    bevelEnabled: true,
    bevelThickness: 0.08,
    bevelSize: 0.08,
    bevelSegments: 1,
    curveSegments: 1
  });
  geo.rotateX(-Math.PI / 2);
  geo.translate(0, topY - depth - 0.08, 0);
  geo.computeVertexNormals();
  return geo;
}

// Thin flat band along a contour (rim paint), offset inward perpendicular to each edge and
// skipping stretches that lie inside `skip` footprints (where another platform continues).
function toonBandGeometry(contour, width, y, skip = []) {
  const pos = [];
  const n = contour.length;
  let area = 0;
  for (let k = 0; k < n; k++) {
    const a = contour[k];
    const b = contour[(k + 1) % n];
    area += a[0] * b[1] - b[0] * a[1];
  }
  const inward = area > 0 ? 1 : -1;  // CCW in (x, z): inward normal is the left normal
  for (let k = 0; k < n; k++) {
    const a = contour[k];
    const b = contour[(k + 1) % n];
    const mx = 0.5 * (a[0] + b[0]);
    const mz = 0.5 * (a[1] + b[1]);
    if (skip.some((pf) => toonPointInFootprint(mx, mz, pf, -0.02))) continue;
    const ex = b[0] - a[0];
    const ez = b[1] - a[1];
    const l = Math.hypot(ex, ez) || 1;
    const nx = (-ez / l) * inward * width;
    const nz = (ex / l) * inward * width;
    const ai = [a[0] + nx, a[1] + nz];
    const bi = [b[0] + nx, b[1] + nz];
    pos.push(a[0], y, a[1], b[0], y, b[1], bi[0], y, bi[1]);
    pos.push(a[0], y, a[1], bi[0], y, bi[1], ai[0], y, ai[1]);
  }
  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(pos, 3));
  geo.computeVertexNormals();
  return geo;
}

// Tileable soft-blob noise (grey) that animates liquid surfaces.
function buildToonNoiseTexture(seed = 7, size = 256) {
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  ctx.fillStyle = '#000';
  ctx.fillRect(0, 0, size, size);
  for (let k = 0; k < 46; k++) {
    const x = hash01(seed * 131 + k * 17) * size;
    const y = hash01(seed * 173 + k * 29) * size;
    const r = size * (0.05 + 0.13 * hash01(seed * 197 + k * 41));
    for (const ox of [-size, 0, size]) {
      for (const oy of [-size, 0, size]) {
        const g = ctx.createRadialGradient(x + ox, y + oy, 0, x + ox, y + oy, r);
        g.addColorStop(0, 'rgba(255,255,255,0.55)');
        g.addColorStop(1, 'rgba(255,255,255,0)');
        ctx.fillStyle = g;
        ctx.fillRect(x + ox - r, y + oy - r, 2 * r, 2 * r);
      }
    }
  }
  const tex = new T.CanvasTexture(canvas);
  tex.wrapS = T.RepeatWrapping;
  tex.wrapT = T.RepeatWrapping;
  return tex;
}

// Shore mask over the square [-S, S]^2: 1 on island ground, 0 on open liquid (pits included),
// blurred so the liquid can draw foam / hot rims along every shoreline.
function buildToonShoreMask(islands, pits, S, size = 1024) {
  const toPx = (x, z) => [((x + S) / (2 * S)) * size, ((z + S) / (2 * S)) * size];
  const sharp = document.createElement('canvas');
  sharp.width = size;
  sharp.height = size;
  const c = sharp.getContext('2d');
  c.fillStyle = '#000';
  c.fillRect(0, 0, size, size);
  const fillContour = (pts, color) => {
    c.fillStyle = color;
    c.beginPath();
    pts.forEach(([x, z], i) => {
      const [px, py] = toPx(x, z);
      if (i === 0) c.moveTo(px, py);
      else c.lineTo(px, py);
    });
    c.closePath();
    c.fill();
  };
  islands.forEach((pf) => fillContour(toonContour(pf, 0, 72), '#fff'));
  pits.forEach((pit) => fillContour(toonContour(pit, 0, 48, 0.06), '#000'));
  const soft = document.createElement('canvas');
  soft.width = size;
  soft.height = size;
  const s2 = soft.getContext('2d');
  const pxPerM = size / (2 * S);
  s2.filter = `blur(${Math.max(2, Math.round(pxPerM * 0.55))}px)`;
  s2.drawImage(sharp, 0, 0);
  const tex = new T.CanvasTexture(soft);
  tex.flipY = false;
  tex.wrapS = T.ClampToEdgeWrapping;
  tex.wrapT = T.ClampToEdgeWrapping;
  return tex;
}

const TOON_HAZARD_KIND = { water: 0, lava: 1, quicksand: 2, swamp: 3, clouds: 4, ice: 5 };

function makeToonHazardMaterial(h, noiseTex, shoreTex, S, fogColor, fogNear, fogFar, collapseUniforms = null) {
  const uniforms = {
      tNoise: { value: noiseTex },
      tShore: { value: shoreTex },
      uTime: { value: 0 },
      uC0: { value: new T.Color(h.c0) },
      uC1: { value: new T.Color(h.c1) },
      uFoam: { value: new T.Color(h.foam) },
      uFlow: { value: h.flow ?? 0.02 },
      uScale: { value: h.scale ?? 0.08 },
      uS: { value: S },
      uKind: { value: TOON_HAZARD_KIND[h.kind] ?? 0 },
      uFogColor: { value: new T.Color(fogColor) },
      uFogNear: { value: fogNear },
      uFogFar: { value: fogFar }
  };
  if (collapseUniforms) {
    uniforms.uCollapseR = collapseUniforms.uCollapseR;
  }
  return new T.ShaderMaterial({
    uniforms,
    vertexShader: [
      'varying vec3 vWorld;',
      'varying float vView;',
      'void main() {',
      '  vec4 w = modelMatrix * vec4(position, 1.0);',
      '  vWorld = w.xyz;',
      '  vec4 mv = viewMatrix * w;',
      '  vView = -mv.z;',
      '  gl_Position = projectionMatrix * mv;',
      '}'
    ].join('\n'),
    fragmentShader: [
      'uniform sampler2D tNoise;',
      'uniform sampler2D tShore;',
      'uniform float uTime;',
      'uniform vec3 uC0;',
      'uniform vec3 uC1;',
      'uniform vec3 uFoam;',
      'uniform float uFlow;',
      'uniform float uScale;',
      'uniform float uS;',
      'uniform int uKind;',
      'uniform vec3 uFogColor;',
      'uniform float uFogNear;',
      'uniform float uFogFar;',
      collapseUniforms ? 'uniform float uCollapseR;' : '',
      'varying vec3 vWorld;',
      'varying float vView;',
      'void main() {',
      '  vec2 p = vWorld.xz;',
      collapseUniforms
        ? '  float cLen = length(p); float cAng = cLen > 1e-4 ? atan(p.y, p.x) : 0.0; float cJag = 0.18 * sin(cAng * 9.0 + 1.3) + 0.10 * sin(cAng * 19.0 - 0.7) + 0.06 * cos(cAng * 31.0 + 2.1); if (cLen + cJag > uCollapseR) discard;'
        : '',
      '  float t = uTime;',
      '  float n1 = texture2D(tNoise, p * uScale + vec2(t * uFlow, t * uFlow * 0.7)).r;',
      '  float n2 = texture2D(tNoise, p * uScale * 1.9 + vec2(-t * uFlow * 0.8, t * uFlow * 0.5) + 0.37).r;',
      '  float n = n1 * 0.6 + n2 * 0.4;',
      '  vec2 suv = (p + uS) / (2.0 * uS);',
      '  float shore = (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) ? 0.0 : texture2D(tShore, suv).r;',
      '  float band = smoothstep(0.03, 0.42, shore);',
      '  float wave = 0.06 * sin(t * 2.2 + p.x * 0.7 + p.y * 0.5);',
      '  vec3 col;',
      '  if (uKind == 1) {',
      // lava: molten base, dark drifting crust plates, a hot bright rim at every shore, slow pulse
      '    float crust = step(0.5, n);',
      '    col = mix(uC0 * (1.05 + 0.12 * sin(t * 3.0 + n * 9.0)), uC1, crust * (1.0 - band));',
      '    col = mix(col, uFoam, band * step(0.45, n + band * 0.6 + wave));',
      '  } else if (uKind == 4) {',
      // clouds: soft two-tone puffs, no shoreline
      '    col = mix(uC0, uC1, smoothstep(0.38, 0.6, n));',
      '  } else {',
      '    col = mix(uC0, uC1, step(0.5, n));',
      '    float foamLine = band * step(0.66, n + band * 0.55 + wave);',
      '    if (uKind == 5) foamLine = max(foamLine, step(0.86, n2) * (1.0 - step(0.3, shore)));',  // small floes, none hugging the ice
      '    if (uKind == 3) foamLine = max(foamLine * 0.8, step(0.9, n2));',  // algae and bubbles
      '    if (uKind == 2) foamLine *= 0.85;',                                 // wet sand ring
      '    col = mix(col, uFoam, foamLine);',
      '  }',
      '  float f = smoothstep(uFogNear, uFogFar, vView);',
      '  gl_FragColor = vec4(mix(col, uFogColor, f), 1.0);',
      '  #include <tonemapping_fragment>',
      '  #include <colorspace_fragment>',
      '}'
    ].join('\n')
  });
}

function buildToonWorld(scene, initialPlatforms = [], initialRadius = 14, minRadius = 3.5, shrinkRate = 0.44,
  shrinkEndSec = Infinity, theme, initialPits = [], replay = null) {
  const s = theme.toon;
  const group = new T.Group();
  const textures = [];
  const geos = [];
  const mats = [];
  const track = (o, list) => {
    list.push(o);
    return o;
  };

  const collapseUniforms = {
    uCollapseR: { value: 999.0 },
    uCrackColor: { value: new T.Color(s.crack) },
    uCrackCoreColor: { value: new T.Color(s.crackCore) },
    uTime: { value: 0 },
    uShrinking: { value: 0 }
  };

  // Pattern UVs follow the map's own rotation (taken from its first rectangle) so that, e.g.,
  // the chessboard squares line up with the square holes.
  const firstRect = [...initialPits, ...initialPlatforms].find((p) => p.kind === 'rect');
  const patAngle = firstRect ? Math.atan2(firstRect.uy, firstRect.ux) : 0;
  const groundTex = track(buildToonPatternTexture(s.pattern, s.ground, s.groundAlt, s.patternInk), textures);
  const tile = s.tile || 3;
  groundTex.repeat.set(1 / tile, 1 / tile);
  groundTex.rotation = patAngle;
  if (s.pattern === 'checker') groundTex.offset.set(0.25, 0.25);
  const deckTex = track(buildToonPatternTexture('planks', s.deck, s.deck, s.deckLine), textures);

  const topMat = track(applyCollapseShader(toonMat(0xffffff, { map: groundTex }), collapseUniforms), mats);
  const sideMat = track(applyCollapseShader(toonMat(s.side[0]), collapseUniforms, { edgeGlow: false }), mats);
  const underMat = track(applyCollapseShader(toonMat(s.side[1]), collapseUniforms, { edgeGlow: false }), mats);
  const rimMat = track(applyCollapseShader(new T.MeshBasicMaterial({ color: s.rim, side: T.DoubleSide }),
    collapseUniforms, { edgeGlow: false }), mats);
  const pitRimMat = track(applyCollapseShader(new T.MeshBasicMaterial({ color: s.pitRim, side: T.DoubleSide }),
    collapseUniforms, { edgeGlow: false }), mats);
  const deckMat = track(applyCollapseShader(toonMat(0xffffff, { map: deckTex }), collapseUniforms), mats);
  const railMat = track(applyCollapseShader(toonMat(s.rail), collapseUniforms, { edgeGlow: false }), mats);

  const islands = initialPlatforms.filter((p) => p.role !== 'bridge');
  const bridges = initialPlatforms.filter((p) => p.role === 'bridge');

  const addMesh = (geo, mat, cast = true) => {
    track(geo, geos);
    const m = new T.Mesh(geo, mat);
    m.castShadow = cast;
    m.receiveShadow = true;
    group.add(m);
    return m;
  };

  // Islands: slab with holes for every pit that lies fully inside, a darker keel underneath and
  // a painted rim band along the outside edge (skipped where another platform continues).
  islands.forEach((pf, idx) => {
    const outer = toonContour(pf, 0);
    const inside = initialPits.filter((pit) => toonFootprintInside(pit, pf));
    const holes = inside.map((pit) => toonContour(pit, 0, 40, 0.06));
    const topY = idx * 0.002;
    addMesh(toonSlabGeometry(outer, holes, 1.1, topY), [topMat, sideMat]);
    if (inside.length === 0) {
      // A darker keel under solid slabs; slabs with holes stay open so the drop shows through.
      const keel = toonContour(pf, pf.kind === 'rect' ? -0.6 : -0.12 * (pf.r || 4), 40);
      addMesh(toonSlabGeometry(keel, [], 1.6, topY - 1.15), [underMat, underMat], false);
    }
    const others = initialPlatforms.filter((o) => o !== pf);
    addMesh(toonBandGeometry(outer, 0.32, topY + 0.012, others), rimMat, false);
  });
  initialPits.forEach((pit) => {
    const inner = toonContour(pit, 0.32, 40, 0.06);
    const geo = toonBandGeometry(inner, 0.32, 0.014, bridges);
    addMesh(geo, pitRimMat, false);
  });

  // Bridges: plank deck, posts and a rope rail over the stretches that span open air.
  const onIsland = (x, z) => islands.some((pf) => toonPointInFootprint(x, z, pf, -0.05)) &&
    !initialPits.some((pit) => toonPointInFootprint(x, z, pit, 0));
  const postGeo = track(new T.CylinderGeometry(0.09, 0.11, 0.55, 8), geos);
  bridges.forEach((pf, idx) => {
    const outer = toonContour(pf, 0);
    addMesh(toonSlabGeometry(outer, [], 0.32, 0.03 + idx * 0.002), [deckMat, railMat]);
    if (pf.kind !== 'rect') return;
    const side = (sgn) => {
      const lz = sgn * (pf.hy - 0.12);
      let prev = null;
      for (let lx = -pf.hx; lx <= pf.hx + 1e-6; lx += 1.1) {
        const x = pf.x + pf.ux * lx - pf.uy * lz;
        const z = pf.y + pf.uy * lx + pf.ux * lz;
        if (onIsland(x, z)) {
          prev = null;
          continue;
        }
        const post = new T.Mesh(postGeo, railMat);
        post.position.set(x, 0.3, z);
        post.castShadow = true;
        group.add(post);
        if (prev) {
          const len = Math.hypot(x - prev[0], z - prev[1]);
          const rail = new T.Mesh(track(new T.CylinderGeometry(0.045, 0.045, len, 6), geos), railMat);
          rail.position.set((x + prev[0]) / 2, 0.52, (z + prev[1]) / 2);
          rail.rotation.z = Math.PI / 2;
          rail.rotation.y = -Math.atan2(z - prev[1], x - prev[0]);
          group.add(rail);
        }
        prev = [x, z];
      }
    };
    side(1);
    side(-1);
  });

  // The drop is a real hazard surface (lava, river, lake, quicksand, swamp, icy water or a sea of
  // clouds) lying just below the islands, with foam / hot rims along every shore and inside pits.
  const hz = s.hazard;
  const shoreS = initialRadius + 6;
  const noiseTex = track(buildToonNoiseTexture(theme.key.length * 3 + 1), textures);
  const shoreTex = track(buildToonShoreMask(islands, initialPits, shoreS), textures);
  const hazardMat = track(makeToonHazardMaterial(hz, noiseTex, shoreTex, shoreS, s.sky[2],
    Math.max(60, initialRadius * 3.0), Math.max(190, initialRadius * 8.5)), mats);
  const hazardMesh = new T.Mesh(track(new T.CircleGeometry(240, 96), geos), hazardMat);
  hazardMesh.rotation.x = -Math.PI / 2;
  hazardMesh.position.y = hz.y;
  group.add(hazardMesh);

  // Splash rings where eliminated players hit the hazard surface.
  const splashGeo = track(new T.RingGeometry(0.55, 0.85, 40), geos);
  const splashMat = track(new T.MeshBasicMaterial({ color: hz.foam, transparent: true, opacity: 0.9, side: T.DoubleSide, depthWrite: false }), mats);
  const tickHz = replay?.tickHz || 20;
  const splashes = (replay?.events || [])
    .filter((e) => e.type === 'ko' && (e.cause === 'cliff_ko' || e.cause === 'self_cliff'))
    .map((e) => {
      const ring = new T.Mesh(splashGeo, splashMat.clone());
      mats.push(ring.material);
      ring.rotation.x = -Math.PI / 2;
      ring.visible = false;
      group.add(ring);
      const d = Math.hypot(e.x, e.y) || 1;
      return { ring, t0: e.tick / tickHz + (hz.kind === 'clouds' ? 0.9 : 0.45), x: e.x + (e.x / d) * 0.6, z: e.y + (e.y / d) * 0.6 };
    });

  // Drifting confetti-like particles in the theme's colours (purely decorative).
  const pCount = 70;
  const pPos = new Float32Array(pCount * 3);
  const pCol = new Float32Array(pCount * 3);
  const pBase = [];
  const palette = s.particles.colors.map((c) => new T.Color(c));
  for (let k = 0; k < pCount; k++) {
    const a = hash01(k * 17 + 3) * Math.PI * 2;
    const r = 4 + hash01(k * 29 + 5) * (initialRadius + 6);
    pBase.push({ x: Math.cos(a) * r, z: Math.sin(a) * r, y: -4 + hash01(k * 37) * 12, sp: 0.25 + hash01(k * 41) * 0.5, ph: hash01(k * 43) * 6.28 });
    const c = palette[k % palette.length];
    pCol[k * 3] = c.r;
    pCol[k * 3 + 1] = c.g;
    pCol[k * 3 + 2] = c.b;
  }
  const pGeo = track(new T.BufferGeometry(), geos);
  pGeo.setAttribute('position', new T.BufferAttribute(pPos, 3));
  pGeo.setAttribute('color', new T.BufferAttribute(pCol, 3));
  const pMat = track(new T.PointsMaterial({ size: 0.22, vertexColors: true, sizeAttenuation: true, transparent: true, opacity: 0.9 }), mats);
  const points = new T.Points(pGeo, pMat);
  group.add(points);

  const collapseDepthMat = attachCollapseShadowClip(group, collapseUniforms);
  mats.push(collapseDepthMat);
  scene.add(group);

  return {
    update(currentRadius, sec, shrinking) {
      collapseUniforms.uCollapseR.value = shrinking ? currentRadius : 999.0;
      collapseUniforms.uShrinking.value = shrinking ? 1.0 : 0.0;
      collapseUniforms.uTime.value = sec;
      hazardMat.uniforms.uTime.value = sec;
      for (const sp of splashes) {
        const age = sec - sp.t0;
        if (age < 0 || age > 0.9) {
          sp.ring.visible = false;
          continue;
        }
        const u = age / 0.9;
        sp.ring.visible = true;
        sp.ring.position.set(sp.x, hz.y + 0.03, sp.z);
        sp.ring.scale.setScalar(0.6 + u * 2.6);
        sp.ring.material.opacity = 0.9 * (1 - u);
      }
      // Particle motion follows the environment: snow and leaves fall, embers and spray rise,
      // pollen, fireflies and dust drift.
      const ptype = s.particles.type;
      const dirY = (ptype === 'snow' || ptype === 'leaves') ? -1 : ((ptype === 'embers' || ptype === 'spray') ? 1 : 0.15);
      for (let k = 0; k < pCount; k++) {
        const b = pBase[k];
        const y = ((((b.y + dirY * sec * b.sp + 6) % 14) + 14) % 14) - 6 + Math.max(hz.y, -6) + 5;
        const drift = ptype === 'dust' ? ((sec * 0.8) % 20) - 10 : 0;
        pPos[k * 3] = b.x + Math.sin(sec * 0.7 + b.ph) * 0.6 + drift;
        pPos[k * 3 + 1] = y;
        pPos[k * 3 + 2] = b.z + Math.cos(sec * 0.6 + b.ph) * 0.6;
      }
      pGeo.attributes.position.needsUpdate = true;
    },
    dispose() {
      scene.remove(group);
      textures.forEach((t) => t.dispose());
      geos.forEach((g) => g.dispose());
      mats.forEach((m) => m.dispose());
    }
  };
}

// ---------------------------------------------------------------------------
// Diorama renderer for the chain-0.3 map pack: floating sky islands with layered cliffs and a
// tapered rock underside, hand-painted natural ground, liquid in enclosed pits (lava, water, icy
// water), an optional lake/sea basin outside the arena, round trees and rocks as obstacles,
// distant decorative islands and 3D clouds. Soft light and shadows, no ink outlines.
// ---------------------------------------------------------------------------

// Union outline of all island platforms (role != bridge) as closed loops, by marching squares on
// the signed-distance field max_i sd_i(p) with step h (sub-0.1 m accuracy against the engine).
function dioramaUnionLoops(islands, S, h = 0.1) {
  const n = Math.ceil((2 * S) / h) + 1;
  const field = new Float32Array(n * n);
  for (let j = 0; j < n; j++) {
    const z = -S + j * h;
    for (let i = 0; i < n; i++) {
      const x = -S + i * h;
      let f = -1e9;
      for (const pf of islands) {
        const sd = pf.kind === 'rect'
          ? (() => {
              const dx = x - pf.x;
              const dz = z - pf.y;
              const lx = dx * pf.ux + dz * pf.uy;
              const lz = -dx * pf.uy + dz * pf.ux;
              return Math.min(pf.hx - Math.abs(lx), pf.hy - Math.abs(lz));
            })()
          : pf.r - Math.hypot(x - pf.x, z - pf.y);
        if (sd > f) f = sd;
      }
      field[j * n + i] = f;
    }
  }
  const segs = [];
  const P = (i, j) => [-S + i * h, -S + j * h];
  const fAt = (i, j) => field[j * n + i];
  // Crossing points are keyed by the grid edge they lie on, so neighbouring cells link exactly.
  const edgePoint = new Map();
  const edgeKey = (horizontal, i, j) => (horizontal ? 'h' : 'v') + i + ',' + j;
  const crossing = (horizontal, i, j) => {
    const k = edgeKey(horizontal, i, j);
    if (!edgePoint.has(k)) {
      const a = P(i, j);
      const b = horizontal ? P(i + 1, j) : P(i, j + 1);
      const fa = fAt(i, j);
      const fb = horizontal ? fAt(i + 1, j) : fAt(i, j + 1);
      const t = fa / (fa - fb);
      edgePoint.set(k, [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t]);
    }
    return k;
  };
  for (let j = 0; j < n - 1; j++) {
    for (let i = 0; i < n - 1; i++) {
      const f0 = field[j * n + i];
      const f1 = field[j * n + i + 1];
      const f2 = field[(j + 1) * n + i + 1];
      const f3 = field[(j + 1) * n + i];
      const c = (f0 > 0 ? 1 : 0) | (f1 > 0 ? 2 : 0) | (f2 > 0 ? 4 : 0) | (f3 > 0 ? 8 : 0);
      if (c === 0 || c === 15) continue;
      const e = [
        () => crossing(true, i, j),
        () => crossing(false, i + 1, j),
        () => crossing(true, i, j + 1),
        () => crossing(false, i, j)
      ];
      const table = {
        1: [[3, 0]], 2: [[0, 1]], 3: [[3, 1]], 4: [[1, 2]], 5: [[3, 0], [1, 2]], 6: [[0, 2]], 7: [[3, 2]],
        8: [[2, 3]], 9: [[2, 0]], 10: [[0, 1], [2, 3]], 11: [[2, 1]], 12: [[1, 3]], 13: [[1, 0]], 14: [[0, 3]]
      };
      for (const [a, b] of table[c]) segs.push([e[a](), e[b]()]);
    }
  }
  // Link segments into loops by endpoint (edge ids).
  const key = (k) => k;
  const byStart = new Map();
  segs.forEach((s, idx) => byStart.set(s[0], idx));
  const used = new Uint8Array(segs.length);
  const loops = [];
  for (let s0 = 0; s0 < segs.length; s0++) {
    if (used[s0]) continue;
    const loop = [];
    let cur = s0;
    while (cur !== undefined && !used[cur]) {
      used[cur] = 1;
      loop.push(edgePoint.get(segs[cur][0]));
      cur = byStart.get(key(segs[cur][1]));
    }
    if (loop.length >= 8) {
      // Thin to roughly 0.25 m spacing.
      const thin = [];
      let last = null;
      for (const p of loop) {
        if (!last || Math.hypot(p[0] - last[0], p[1] - last[1]) >= 0.22) {
          thin.push(p);
          last = p;
        }
      }
      loops.push(thin);
    }
  }
  return loops;
}

function dioramaArea(loop) {
  let a = 0;
  for (let k = 0; k < loop.length; k++) {
    const p = loop[k];
    const q = loop[(k + 1) % loop.length];
    a += p[0] * q[1] - q[0] * p[1];
  }
  return a / 2;
}

function dioramaInside(x, z, loop) {
  let inside = false;
  for (let i = 0, j = loop.length - 1; i < loop.length; j = i++) {
    const [xi, zi] = loop[i];
    const [xj, zj] = loop[j];
    if ((zi > z) !== (zj > z) && x < ((xj - xi) * (z - zi)) / (zj - zi) + xi) inside = !inside;
  }
  return inside;
}

// Flat top: Shape in (x, -z), rotated to lie at y = 0, with world-space UVs over [-S, S]^2.
function dioramaTopGeometry(outer, holes, S, y = 0) {
  const shape = new T.Shape(outer.map(([x, z]) => new T.Vector2(x, -z)));
  holes.forEach((h) => shape.holes.push(new T.Path(h.map(([x, z]) => new T.Vector2(x, -z)))));
  const geo = new T.ShapeGeometry(shape, 1);
  geo.rotateX(-Math.PI / 2);
  geo.translate(0, y, 0);
  const pos = geo.attributes.position;
  const uv = new Float32Array(pos.count * 2);
  for (let k = 0; k < pos.count; k++) {
    uv[k * 2] = (pos.getX(k) + S) / (2 * S);
    uv[k * 2 + 1] = (pos.getZ(k) + S) / (2 * S);
  }
  geo.setAttribute('uv', new T.BufferAttribute(uv, 2));
  geo.computeVertexNormals();
  return geo;
}

// Cliff: vertical strata strip along a loop from yTop to yBot, then (for outer loops) a tapered,
// jittered rock underside down to a point. Vertex colours carry the strata.
function dioramaCliffGeometry(loop, yTop, yBot, keelDepth, cols, seed, facingOut) {
  const pos = [];
  const col = [];
  const n = loop.length;
  let cx = 0;
  let cz = 0;
  for (const [x, z] of loop) {
    cx += x / n;
    cz += z / n;
  }
  const span = Math.max(0.3, yTop - yBot);
  const bands = [
    { y: yTop, c: cols.lip },
    { y: yTop - Math.min(0.22, span * 0.15), c: cols.soil },
    { y: yTop - span * 0.32, c: cols.rockA },
    { y: yTop - span * 0.62, c: cols.rockB },
    { y: yBot, c: cols.rockC }
  ];
  const rings = bands.map((b, bi) => loop.map(([x, z], k) => {
    const j = bi === 0 ? 0 : (hash01(seed + k * 7 + bi * 131) - 0.5) * 0.12;
    const dx = x - cx;
    const dz = z - cz;
    const l = Math.hypot(dx, dz) || 1;
    return [x + (dx / l) * j, b.y, z + (dz / l) * j];
  }));
  const ringCols = bands.map((b) => new T.Color(b.c));
  if (keelDepth > 0) {
    const steps = 5;
    for (let s = 1; s <= steps; s++) {
      const t = s / steps;
      const shrink = Math.pow(1 - t, 0.85) * 0.92 + 0.02;
      rings.push(loop.map(([x, z], k) => {
        const jr = 1 + (hash01(seed + k * 13 + s * 977) - 0.5) * 0.18;
        return [cx + (x - cx) * shrink * jr, yBot - keelDepth * Math.pow(t, 1.15), cz + (z - cz) * shrink * jr];
      }));
      ringCols.push(new T.Color(cols.rockC).lerp(new T.Color(cols.deep), t));
    }
  }
  const push = (p, c) => {
    pos.push(p[0], p[1], p[2]);
    col.push(c.r, c.g, c.b);
  };
  for (let r = 0; r < rings.length - 1; r++) {
    const A = rings[r];
    const B = rings[r + 1];
    for (let k = 0; k < n; k++) {
      const k2 = (k + 1) % n;
      const quad = facingOut
        ? [A[k], B[k], B[k2], A[k], B[k2], A[k2]]
        : [A[k], A[k2], B[k2], A[k], B[k2], B[k]];
      const cq = [ringCols[r], ringCols[r + 1], ringCols[r + 1], ringCols[r], ringCols[r + 1], ringCols[r]];
      if (!facingOut) {
        cq[1] = ringCols[r];
        cq[2] = ringCols[r + 1];
        cq[5] = ringCols[r + 1];
      }
      for (let q = 0; q < 6; q++) push(quad[q], cq[q]);
    }
  }
  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(pos, 3));
  geo.setAttribute('color', new T.Float32BufferAttribute(col, 3));
  geo.computeVertexNormals();
  return geo;
}

// Hand-painted ground over [-S, S]^2 (one big texture for the whole map).
function paintDioramaGround(env, S, size, islands, pits, spawns, loops) {
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const glowCanvas = env.glowCracks ? document.createElement('canvas') : null;
  if (glowCanvas) {
    glowCanvas.width = size;
    glowCanvas.height = size;
  }
  const gctx = glowCanvas ? glowCanvas.getContext('2d') : null;
  if (gctx) {
    gctx.fillStyle = '#000';
    gctx.fillRect(0, 0, size, size);
  }
  const pxm = size / (2 * S);
  const X = (x) => ((x + S) / (2 * S)) * size;
  const Z = (z) => ((z + S) / (2 * S)) * size;
  const rnd = (k) => hash01(k * 7919 + env.seed);
  const blob = (x, z, r, color, alpha) => {
    const g = ctx.createRadialGradient(X(x), Z(z), 0, X(x), Z(z), r * pxm);
    g.addColorStop(0, color);
    g.addColorStop(1, 'rgba(0,0,0,0)');
    ctx.globalAlpha = alpha;
    ctx.fillStyle = g;
    ctx.beginPath();
    ctx.arc(X(x), Z(z), r * pxm, 0, Math.PI * 2);
    ctx.fill();
    ctx.globalAlpha = 1;
  };
  ctx.fillStyle = env.ground;
  ctx.fillRect(0, 0, size, size);
  for (let k = 0; k < 110; k++) {
    const x = (rnd(k) * 2 - 1) * S;
    const z = (rnd(k + 500) * 2 - 1) * S;
    blob(x, z, 1.2 + rnd(k + 900) * 3.8, k % 3 === 0 ? env.groundLight : env.groundDark, 0.45);
  }
  const strokeCurve = (pts, width, color, alpha = 1) => {
    ctx.globalAlpha = alpha;
    ctx.strokeStyle = color;
    ctx.lineWidth = width * pxm;
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    pts.forEach(([x, z], i) => (i ? ctx.lineTo(X(x), Z(z)) : ctx.moveTo(X(x), Z(z))));
    ctx.stroke();
    ctx.globalAlpha = 1;
  };
  const wobblyPath = (a, b, seed) => {
    const pts = [];
    const nx = -(b[1] - a[1]);
    const nz = b[0] - a[0];
    const l = Math.hypot(nx, nz) || 1;
    for (let t = 0; t <= 1.0001; t += 0.05) {
      const w = Math.sin(t * Math.PI) * (Math.sin(t * 6.3 + seed) * 0.9 + Math.sin(t * 13.1 + seed * 2) * 0.35);
      pts.push([a[0] + (b[0] - a[0]) * t + (nx / l) * w, a[1] + (b[1] - a[1]) * t + (nz / l) * w]);
    }
    return pts;
  };
  if (env.paths && spawns.length) {
    spawns.forEach((sp, i) => {
      const pts = wobblyPath(sp, [0, 0], i * 1.7 + 0.4);
      strokeCurve(pts, 1.35, env.pathEdge, 0.9);
      strokeCurve(pts, 0.95, env.path, 1);
      strokeCurve(pts, 0.35, env.pathLight, 0.6);
    });
    blob(0, 0, 2.6, env.path, 0.85);
  }
  const style = env.style;
  if (style === 'contours') {
    ctx.lineWidth = Math.max(1.5, pxm * 0.05);
    for (let c = 0; c < 5; c++) {
      const cx = (rnd(c + 40) * 2 - 1) * S * 0.6;
      const cz = (rnd(c + 80) * 2 - 1) * S * 0.6;
      for (let ring = 1; ring < 9; ring++) {
        ctx.strokeStyle = env.groundDark;
        ctx.globalAlpha = 0.55;
        ctx.beginPath();
        for (let a = 0; a <= 64; a++) {
          const ang = (a / 64) * Math.PI * 2;
          const r = ring * 1.1 + Math.sin(ang * 3 + c) * 0.35 + Math.sin(ang * 5 + ring) * 0.2;
          const x = cx + Math.cos(ang) * r;
          const z = cz + Math.sin(ang) * r;
          a ? ctx.lineTo(X(x), Z(z)) : ctx.moveTo(X(x), Z(z));
        }
        ctx.stroke();
      }
    }
    ctx.globalAlpha = 1;
  }
  if (style === 'veins') {
    for (const pf of islands) {
      if (pf.kind !== 'circle') continue;
      for (let v = 0; v < 12; v++) {
        const a = (v / 12) * Math.PI * 2 + pf.x * 0.3;
        strokeCurve([[pf.x, pf.y], [pf.x + Math.cos(a) * pf.r * 0.95, pf.y + Math.sin(a) * pf.r * 0.95]], 0.08, env.groundDark, 0.7);
      }
      blob(pf.x, pf.y, pf.r * 0.35, env.groundLight, 0.35);
    }
  }
  if (style === 'stream') {
    for (let s = 0; s < 3; s++) {
      const a = (rnd(s + 300) * 2 - 1) * S;
      const pts = wobblyPath([-S, a * 0.6], [S, -a * 0.6], s * 3.1);
      strokeCurve(pts, 1.4, env.pathEdge, 0.8);
      strokeCurve(pts, 0.8, env.path, 0.9);
    }
  }
  if (style === 'cracks' || env.glowCracks) {
    for (let k = 0; k < 34; k++) {
      let x = (rnd(k + 700) * 2 - 1) * S * 0.9;
      let z = (rnd(k + 760) * 2 - 1) * S * 0.9;
      const pts = [[x, z]];
      for (let s = 0; s < 6; s++) {
        x += (rnd(k * 17 + s) - 0.5) * 1.6;
        z += (rnd(k * 17 + s + 40) - 0.5) * 1.6;
        pts.push([x, z]);
      }
      strokeCurve(pts, 0.07, env.crack, 0.9);
      if (gctx) {
        gctx.strokeStyle = env.crack;
        gctx.lineWidth = 0.06 * pxm;
        gctx.lineCap = 'round';
        gctx.beginPath();
        pts.forEach(([px, pz], i) => (i ? gctx.lineTo(X(px), Z(pz)) : gctx.moveTo(X(px), Z(pz))));
        gctx.stroke();
      }
    }
  }
  // Small details: tufts, flowers, pebbles.
  for (let k = 0; k < env.ticks; k++) {
    const x = (rnd(k + 1100) * 2 - 1) * S;
    const z = (rnd(k + 1900) * 2 - 1) * S;
    ctx.strokeStyle = k % 2 ? env.tickDark : env.tickLight;
    ctx.globalAlpha = 0.7;
    ctx.lineWidth = Math.max(1, pxm * 0.04);
    ctx.beginPath();
    ctx.moveTo(X(x), Z(z));
    ctx.lineTo(X(x + 0.05), Z(z - 0.22));
    ctx.stroke();
  }
  ctx.globalAlpha = 1;
  for (let k = 0; k < env.flowers; k++) {
    const x = (rnd(k + 2600) * 2 - 1) * S;
    const z = (rnd(k + 2700) * 2 - 1) * S;
    ctx.fillStyle = env.flowerCols[k % env.flowerCols.length];
    ctx.beginPath();
    ctx.arc(X(x), Z(z), pxm * 0.07, 0, Math.PI * 2);
    ctx.fill();
  }
  // Edge treatment: a lighter lip just inside every outline, a darker damp ring around pits.
  ctx.save();
  for (const loop of loops) {
    strokeCurve([...loop, loop[0]], 0.5, env.rim, 0.75);
  }
  for (const pit of pits) {
    const c = toonContour(pit, 0.2, 48, 0.06);
    strokeCurve([...c, c[0]], 0.55, env.pitRim, 0.8);
  }
  ctx.restore();
  const map = new T.CanvasTexture(canvas);
  map.colorSpace = T.SRGBColorSpace;
  map.flipY = false;
  map.anisotropy = 8;
  let emissiveMap = null;
  if (glowCanvas) {
    emissiveMap = new T.CanvasTexture(glowCanvas);
    emissiveMap.colorSpace = T.SRGBColorSpace;
    emissiveMap.flipY = false;
  }
  return { map, emissiveMap };
}

// Decorative props (never placed inside the arena's playable ground).
function dioramaTree(parent, x, y, z, s, pal, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const trunk = new T.Mesh(new T.CylinderGeometry(0.12 * s, 0.18 * s, 0.9 * s, 8), new T.MeshStandardMaterial({ color: pal.trunk, roughness: 0.9 }));
  trunk.position.y = 0.45 * s;
  g.add(trunk);
  const leaf = new T.MeshStandardMaterial({ color: pal.leaf, roughness: 0.85 });
  const leaf2 = new T.MeshStandardMaterial({ color: pal.leafLight, roughness: 0.85 });
  const puffs = [[0, 1.25, 0, 0.62], [0.32, 1.05, 0.12, 0.45], [-0.3, 1.1, -0.1, 0.48], [0.05, 1.55, -0.05, 0.42]];
  puffs.forEach(([px, py, pz, pr], i) => {
    const m = new T.Mesh(new T.SphereGeometry(pr * s, 12, 10), i === 3 ? leaf2 : leaf);
    m.position.set(px * s, py * s, pz * s);
    g.add(m);
  });
  g.rotation.y = hash01(seed) * 6.28;
  g.traverse((o) => { if (o.isMesh) { o.castShadow = true; o.receiveShadow = true; } });
  parent.add(g);
}

function dioramaPine(parent, x, y, z, s, pal, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const trunk = new T.Mesh(new T.CylinderGeometry(0.1 * s, 0.14 * s, 0.5 * s, 6), new T.MeshStandardMaterial({ color: pal.trunk }));
  trunk.position.y = 0.25 * s;
  g.add(trunk);
  const mat = new T.MeshStandardMaterial({ color: pal.pine, roughness: 0.85 });
  const snow = pal.snowcap ? new T.MeshStandardMaterial({ color: '#ffffff', roughness: 0.7 }) : null;
  for (let k = 0; k < 3; k++) {
    const c = new T.Mesh(new T.ConeGeometry((0.62 - k * 0.15) * s, 0.75 * s, 8), mat);
    c.position.y = (0.6 + k * 0.42) * s;
    g.add(c);
    if (snow) {
      const cap = new T.Mesh(new T.ConeGeometry((0.34 - k * 0.08) * s, 0.3 * s, 8), snow);
      cap.position.y = (0.83 + k * 0.42) * s;
      g.add(cap);
    }
  }
  g.rotation.y = hash01(seed) * 6.28;
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaRock(parent, x, y, z, s, color, seed) {
  const m = new T.Mesh(new T.DodecahedronGeometry(0.45 * s, 0), new T.MeshStandardMaterial({ color, roughness: 0.95, flatShading: true }));
  m.position.set(x, y + 0.2 * s, z);
  m.scale.set(1, 0.7 + hash01(seed) * 0.4, 1);
  m.rotation.set(hash01(seed + 1) * 3, hash01(seed + 2) * 3, 0);
  m.castShadow = true;
  parent.add(m);
}

function dioramaHouse(parent, x, y, z, s, pal, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const body = new T.Mesh(new T.BoxGeometry(1.1 * s, 0.8 * s, 0.9 * s), new T.MeshStandardMaterial({ color: pal.wall, roughness: 0.9 }));
  body.position.y = 0.4 * s;
  const roof = new T.Mesh(new T.ConeGeometry(0.85 * s, 0.6 * s, 4), new T.MeshStandardMaterial({ color: hash01(seed) > 0.5 ? pal.roof : pal.roof2, roughness: 0.8 }));
  roof.position.y = 1.1 * s;
  roof.rotation.y = Math.PI / 4;
  g.add(body, roof);
  g.rotation.y = hash01(seed + 3) * 6.28;
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaCactus(parent, x, y, z, s, pal, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const mat = new T.MeshStandardMaterial({ color: pal.cactus, roughness: 0.8 });
  const body = new T.Mesh(new T.CapsuleGeometry(0.18 * s, 0.9 * s, 4, 10), mat);
  body.position.y = 0.6 * s;
  const arm = new T.Mesh(new T.CapsuleGeometry(0.1 * s, 0.35 * s, 4, 8), mat);
  arm.position.set(0.22 * s, 0.75 * s, 0);
  g.add(body, arm);
  g.rotation.y = hash01(seed) * 6.28;
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaPalm(parent, x, y, z, s, pal, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const trunk = new T.Mesh(new T.CylinderGeometry(0.08 * s, 0.13 * s, 1.6 * s, 6), new T.MeshStandardMaterial({ color: pal.trunk }));
  trunk.position.y = 0.8 * s;
  trunk.rotation.z = 0.12;
  g.add(trunk);
  const leaf = new T.MeshStandardMaterial({ color: pal.leaf, roughness: 0.8, side: T.DoubleSide });
  for (let k = 0; k < 6; k++) {
    const f = new T.Mesh(new T.ConeGeometry(0.16 * s, 0.9 * s, 4), leaf);
    const a = (k / 6) * Math.PI * 2;
    f.position.set(Math.cos(a) * 0.4 * s + 0.15 * s, 1.55 * s, Math.sin(a) * 0.4 * s);
    f.rotation.set(Math.sin(a) * 1.2, 0, -Math.cos(a) * 1.2);
    g.add(f);
  }
  g.rotation.y = hash01(seed) * 6.28;
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaVolcano(parent, x, y, z, s, pal) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const cone = new T.Mesh(new T.CylinderGeometry(0.5 * s, 2.0 * s, 2.2 * s, 10), new T.MeshStandardMaterial({ color: pal.rock, roughness: 0.95, flatShading: true }));
  cone.position.y = 1.1 * s;
  const lava = new T.Mesh(new T.CylinderGeometry(0.42 * s, 0.42 * s, 0.05 * s, 10), new T.MeshStandardMaterial({ color: '#ff7a1a', emissive: '#ff5a00', emissiveIntensity: 2.2 }));
  lava.position.y = 2.2 * s;
  g.add(cone, lava);
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaMushroom(parent, x, y, z, s) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const stem = new T.Mesh(new T.CylinderGeometry(0.12 * s, 0.16 * s, 0.6 * s, 8), new T.MeshStandardMaterial({ color: '#f4ead8' }));
  stem.position.y = 0.3 * s;
  const cap = new T.Mesh(new T.SphereGeometry(0.45 * s, 12, 8, 0, Math.PI * 2, 0, Math.PI / 2), new T.MeshStandardMaterial({ color: '#e0453a', roughness: 0.6 }));
  cap.position.y = 0.55 * s;
  g.add(stem, cap);
  g.traverse((o) => { if (o.isMesh) o.castShadow = true; });
  parent.add(g);
}

function dioramaCloud(parent, x, y, z, s, color, seed) {
  const g = new T.Group();
  g.position.set(x, y, z);
  const mat = new T.MeshStandardMaterial({ color, roughness: 1, emissive: color, emissiveIntensity: 0.18 });
  const n = 4 + Math.floor(hash01(seed) * 3);
  for (let k = 0; k < n; k++) {
    const m = new T.Mesh(new T.SphereGeometry((0.9 + hash01(seed + k) * 0.8) * s, 14, 10), mat);
    m.position.set((k - n / 2) * 0.95 * s, hash01(seed + k * 3) * 0.4 * s, (hash01(seed + k * 5) - 0.5) * 1.0 * s);
    m.scale.y = 0.62;
    g.add(m);
  }
  parent.add(g);
}

function dioramaProp(kind, parent, x, y, z, s, env, seed) {
  if (kind === 'tree') dioramaTree(parent, x, y, z, s, env.trees, seed);
  else if (kind === 'pine') dioramaPine(parent, x, y, z, s, env.trees, seed);
  else if (kind === 'rock') dioramaRock(parent, x, y, z, s, env.rockColor, seed);
  else if (kind === 'house') dioramaHouse(parent, x, y, z, s, env.houses, seed);
  else if (kind === 'cactus') dioramaCactus(parent, x, y, z, s, env.trees, seed);
  else if (kind === 'palm') dioramaPalm(parent, x, y, z, s, env.trees, seed);
  else if (kind === 'volcano') dioramaVolcano(parent, x, y, z, s, env.trees);
  else if (kind === 'mushroom') dioramaMushroom(parent, x, y, z, s);
}

function buildDioramaWorld(scene, initialPlatforms = [], initialRadius = 14, minRadius = 3.5, shrinkRate = 0.44,
  shrinkEndSec = Infinity, theme, initialPits = [], replay = null) {
  const s = theme.toon;
  const env = s.env;
  const group = new T.Group();
  const textures = [];
  const extraMats = [];
  const islands = initialPlatforms.filter((p) => p.role !== 'bridge');
  const bridges = initialPlatforms.filter((p) => p.role === 'bridge');
  const S = initialRadius + (env.basin ? 5.5 : 3);
  const liquidY = env.liquidY ?? -0.45;

  const collapseUniforms = {
    uCollapseR: { value: 999.0 },
    uCrackColor: { value: new T.Color(s.crack) },
    uCrackCoreColor: { value: new T.Color(s.crackCore) },
    uTime: { value: 0 },
    uShrinking: { value: 0 }
  };

  const loops = dioramaUnionLoops(islands, initialRadius + 1.5, 0.1);
  const outerLoops = loops.filter((l) => Math.abs(dioramaArea(l)) > 0.5);
  const spawns = (replay?.frames?.[0]?.players || []).map((p) => [p.x, p.y]);
  const painted = paintDioramaGround(env, S, 2048, islands, initialPits, spawns, outerLoops);
  textures.push(painted.map);
  if (painted.emissiveMap) textures.push(painted.emissiveMap);

  const topMat = applyCollapseShader(new T.MeshStandardMaterial({
    map: painted.map,
    roughness: 0.92,
    metalness: 0.0,
    emissive: painted.emissiveMap ? new T.Color('#ffffff') : new T.Color('#000000'),
    emissiveMap: painted.emissiveMap,
    emissiveIntensity: painted.emissiveMap ? 0.9 : 0
  }), collapseUniforms);
  const cliffMat = applyCollapseShader(new T.MeshStandardMaterial({ vertexColors: true, roughness: 0.95, flatShading: true, side: T.DoubleSide }), collapseUniforms, { edgeGlow: false });
  const deckTex = buildToonPatternTexture('planks', s.deck, s.deck, s.deckLine);
  textures.push(deckTex);
  const deckMat = applyCollapseShader(new T.MeshStandardMaterial({ map: deckTex, roughness: 0.85 }), collapseUniforms);
  const railMat = applyCollapseShader(new T.MeshStandardMaterial({ color: s.rail, roughness: 0.85 }), collapseUniforms, { edgeGlow: false });
  extraMats.push(topMat, cliffMat, deckMat, railMat);

  const cols = env.cliff;
  const add = (geo, mat, cast = true) => {
    const m = new T.Mesh(geo, mat);
    m.castShadow = cast;
    m.receiveShadow = true;
    group.add(m);
    return m;
  };

  // Playable ground: one top per connected landmass, pits cut as holes.
  outerLoops.forEach((loop, li) => {
    const holes = initialPits.filter((pit) => dioramaInside(pit.x, pit.y, loop)).map((pit) => toonContour(pit, 0, 48, 0.06));
    add(dioramaTopGeometry(loop, holes, S, 0), topMat);
    const keel = env.basin ? 0 : Math.max(2.2, Math.sqrt(Math.abs(dioramaArea(loop))) * 0.55);
    const yBot = env.basin ? liquidY - 0.4 : -2.4;
    add(dioramaCliffGeometry(loop, 0, yBot, keel, cols, 100 + li * 37, dioramaArea(loop) > 0), cliffMat);
    holes.forEach((h, hi) => {
      add(dioramaCliffGeometry(h, 0, liquidY - 0.15, 0, cols, 300 + hi * 41, dioramaArea(h) < 0), cliffMat);
    });
  });

  // Liquid: inside pits always; around the whole arena when the map sits in a lake or sea basin.
  const hz = s.hazard;
  const noiseTex = buildToonNoiseTexture(theme.key.length * 3 + 1);
  const shoreTex = buildToonShoreMask(islands, initialPits, S);
  textures.push(noiseTex, shoreTex);
  const liquidMat = makeToonHazardMaterial(hz, noiseTex, shoreTex, S, s.sky[2], 400, 900);
  const pitLiquidMat = !env.basin
    ? makeToonHazardMaterial(hz, noiseTex, shoreTex, S, s.sky[2], 400, 900, collapseUniforms)
    : liquidMat;
  extraMats.push(liquidMat);
  if (pitLiquidMat !== liquidMat) extraMats.push(pitLiquidMat);
  const hasLiquid = env.liquidInPits && initialPits.length > 0;
  if (hasLiquid) {
    initialPits.forEach((pit) => {
      const c = toonContour(pit, 0.05, 48, 0.06);
      add(dioramaTopGeometry(c, [], S, liquidY), pitLiquidMat, false);
    });
  }
  if (env.basin) {
    const rIn = initialRadius + 0.35;
    const rOut = rIn + 4.2;
    const ring = (r, n = 128) => Array.from({ length: n }, (_, k) => [Math.cos((k / n) * Math.PI * 2) * r, Math.sin((k / n) * Math.PI * 2) * r]);
    const outer = ring(rOut).map(([x, z], k) => {
      const w = 1 + (hash01(k * 13 + 5) - 0.5) * 0.06;
      return [x * w, z * w];
    });
    const inner = ring(rIn);
    // Non-playable outer bank stays grounded while the inner playable island collapses into the water.
    const bankTopMat = new T.MeshStandardMaterial({
      map: painted.map,
      roughness: 0.92,
      metalness: 0.0,
      emissive: painted.emissiveMap ? new T.Color('#ffffff') : new T.Color('#000000'),
      emissiveMap: painted.emissiveMap,
      emissiveIntensity: painted.emissiveMap ? 0.9 : 0
    });
    const bankCliffMat = new T.MeshStandardMaterial({ vertexColors: true, roughness: 0.95, flatShading: true, side: T.DoubleSide });
    extraMats.push(bankTopMat, bankCliffMat);
    add(dioramaTopGeometry(outer, [inner], S, -0.12), bankTopMat);
    add(dioramaCliffGeometry(outer, -0.12, -2.4, Math.max(4, rOut * 0.5), cols, 777, true), bankCliffMat);
    add(dioramaCliffGeometry(inner, -0.12, liquidY - 0.2, 0, cols, 778, false), bankCliffMat);
    add(dioramaTopGeometry(ring(rIn + 0.05), [], S, liquidY), liquidMat, false);
    // Bank decoration, all outside the arena.
    const bankKinds = env.bankProps;
    for (let k = 0; k < 34; k++) {
      const a = (k / 34) * Math.PI * 2 + hash01(k + 40) * 0.12;
      const r = rIn + 1.0 + hash01(k * 7) * (rOut - rIn - 1.6);
      const kind = bankKinds[k % bankKinds.length];
      dioramaProp(kind, group, Math.cos(a) * r, -0.12, Math.sin(a) * r, 0.9 + hash01(k * 11) * 0.5, env, k * 31);
    }
  }

  // Bridges: plank deck with posts and rope rails over open stretches.
  const onIsland = (x, z) => outerLoops.some((l) => dioramaInside(x, z, l));
  const postGeo = new T.CylinderGeometry(0.07, 0.09, 0.62, 8);
  bridges.forEach((pf, idx) => {
    const outer = toonContour(pf, 0);
    add(toonSlabGeometry(outer, [], 0.28, 0.04 + idx * 0.002), [deckMat, railMat]);
    if (pf.kind !== 'rect') return;
    for (const sgn of [1, -1]) {
      const lz = sgn * (pf.hy - 0.1);
      let prev = null;
      for (let lx = -pf.hx; lx <= pf.hx + 1e-6; lx += 1.2) {
        const x = pf.x + pf.ux * lx - pf.uy * lz;
        const z = pf.y + pf.uy * lx + pf.ux * lz;
        if (onIsland(x, z)) {
          prev = null;
          continue;
        }
        const post = new T.Mesh(postGeo, railMat);
        post.position.set(x, 0.33, z);
        post.castShadow = true;
        group.add(post);
        if (prev) {
          const len = Math.hypot(x - prev[0], z - prev[1]);
          const rope = new T.Mesh(new T.CylinderGeometry(0.03, 0.03, len, 5), railMat);
          rope.position.set((x + prev[0]) / 2, 0.55, (z + prev[1]) / 2);
          rope.rotation.z = Math.PI / 2;
          rope.rotation.y = -Math.atan2(z - prev[1], x - prev[0]);
          group.add(rope);
        }
        prev = [x, z];
      }
    }
  });

  // Low ground detail on the playable top (never taller than ~0.3 m, so nothing looks like cover).
  const tuftMat = applyCollapseShader(new T.MeshStandardMaterial({ color: env.tuft, roughness: 0.9 }), collapseUniforms, { edgeGlow: false });
  const tuftMat2 = applyCollapseShader(new T.MeshStandardMaterial({ color: env.tuftLight, roughness: 0.9 }), collapseUniforms, { edgeGlow: false });
  const pebbleMat = applyCollapseShader(new T.MeshStandardMaterial({ color: env.pebble, roughness: 0.95, flatShading: true }), collapseUniforms, { edgeGlow: false });
  extraMats.push(tuftMat, tuftMat2, pebbleMat);
  const tuftGeo = new T.ConeGeometry(0.07, 0.28, 5);
  const pebbleGeo = new T.DodecahedronGeometry(0.09, 0);
  const nearPit = (x, z) => initialPits.some((p) => toonPointInFootprint(x, z, p, 0.35));
  const decoCount = env.detailCount ?? 220;
  const groundDecos = [];
  let placed = 0;
  for (let k = 0; k < decoCount * 4 && placed < decoCount; k++) {
    const x = (hash01(k * 3 + 1) * 2 - 1) * initialRadius;
    const z = (hash01(k * 3 + 2) * 2 - 1) * initialRadius;
    if (!onIsland(x, z) || nearPit(x, z)) continue;
    placed++;
    const rEff = Math.hypot(x, z) + computeCollapseJag(x, z);
    if (k % 4 === 0) {
      const m = new T.Mesh(pebbleGeo, pebbleMat);
      m.position.set(x, 0.04, z);
      m.rotation.set(k, k * 2, 0);
      group.add(m);
      groundDecos.push({ obj: m, rEff });
    } else {
      const cluster = new T.Group();
      for (let b = 0; b < 3; b++) {
        const m = new T.Mesh(tuftGeo, b % 2 ? tuftMat2 : tuftMat);
        m.position.set(x + (b - 1) * 0.07, 0.12, z + ((b * 7) % 3 - 1) * 0.05);
        m.rotation.z = (b - 1) * 0.3;
        cluster.add(m);
      }
      group.add(cluster);
      groundDecos.push({ obj: cluster, rEff });
    }
  }

  // Distant decorative islands and 3D clouds.
  const decoIslands = env.bgIslands ?? 6;
  for (let k = 0; k < decoIslands; k++) {
    const a = (k / decoIslands) * Math.PI * 2 + 0.3;
    const d = S + 3 + hash01(k * 5) * 7;
    const cx = Math.cos(a) * d;
    const cz = Math.sin(a) * d;
    const r = 3 + hash01(k * 9) * 3;
    const y = -2 + hash01(k * 13) * 3;
    const loop = Array.from({ length: 40 }, (_, j) => {
      const aa = (j / 40) * Math.PI * 2;
      const rr = r * (1 + (hash01(k * 100 + j) - 0.5) * 0.18);
      return [cx + Math.cos(aa) * rr, cz + Math.sin(aa) * rr];
    });
    const topGeo = dioramaTopGeometry(loop, [], S, y);
    const deco = new T.Mesh(topGeo, new T.MeshStandardMaterial({ color: env.bgGround, roughness: 0.95 }));
    deco.receiveShadow = true;
    group.add(deco);
    extraMats.push(deco.material);
    const cl = new T.Mesh(dioramaCliffGeometry(loop, y, y - 1.2, r * 1.1, cols, 900 + k, true),
      new T.MeshStandardMaterial({ vertexColors: true, roughness: 0.95, flatShading: true }));
    group.add(cl);
    extraMats.push(cl.material);
    const kinds = env.bgProps;
    const count = 4 + Math.floor(hash01(k * 17) * 5);
    for (let j = 0; j < count; j++) {
      const aa = hash01(k * 31 + j) * Math.PI * 2;
      const rr = Math.sqrt(hash01(k * 37 + j)) * r * 0.75;
      dioramaProp(kinds[(k + j) % kinds.length], group, cx + Math.cos(aa) * rr, y, cz + Math.sin(aa) * rr, 1.0 + hash01(k * 41 + j) * 0.7, env, k * 97 + j);
    }
  }
  const cloudCount = env.clouds ?? 22;
  for (let k = 0; k < cloudCount; k++) {
    const a = hash01(k * 3 + 700) * Math.PI * 2;
    const d = S + 1 + hash01(k * 5 + 701) * 30;
    dioramaCloud(group, Math.cos(a) * d, -7 - hash01(k * 7 + 702) * 8, Math.sin(a) * d, 1.4 + hash01(k * 11) * 1.8, s.cloud, k * 13);
  }

  // Ambient particles (snow falls, embers rise, pollen drifts).
  const pCount = 60;
  const pPos = new Float32Array(pCount * 3);
  const pCol = new Float32Array(pCount * 3);
  const pBase = [];
  const palette = s.particles.colors.map((c) => new T.Color(c));
  for (let k = 0; k < pCount; k++) {
    const a = hash01(k * 17 + 3) * Math.PI * 2;
    const r = hash01(k * 29 + 5) * (initialRadius + 4);
    pBase.push({ x: Math.cos(a) * r, z: Math.sin(a) * r, y: hash01(k * 37) * 8, sp: 0.25 + hash01(k * 41) * 0.5, ph: hash01(k * 43) * 6.28 });
    const c = palette[k % palette.length];
    pCol[k * 3] = c.r;
    pCol[k * 3 + 1] = c.g;
    pCol[k * 3 + 2] = c.b;
  }
  const pGeo = new T.BufferGeometry();
  pGeo.setAttribute('position', new T.BufferAttribute(pPos, 3));
  pGeo.setAttribute('color', new T.BufferAttribute(pCol, 3));
  const pMat = new T.PointsMaterial({ size: 0.16, vertexColors: true, transparent: true, opacity: 0.9 });
  extraMats.push(pMat);
  group.add(new T.Points(pGeo, pMat));

  // Splash rings where eliminated players drop into liquid.
  const splashGeo = new T.RingGeometry(0.55, 0.85, 40);
  const tickHz = replay?.tickHz || 20;
  const splashes = (replay?.events || [])
    .filter((e) => e.type === 'ko' && (e.cause === 'cliff_ko' || e.cause === 'self_cliff'))
    .filter((e) => env.basin || initialPits.some((p) => toonPointInFootprint(e.x, e.y, p, 0.6)))
    .map((e) => {
      const mat = new T.MeshBasicMaterial({ color: hz.foam, transparent: true, opacity: 0.9, side: T.DoubleSide, depthWrite: false });
      extraMats.push(mat);
      const ring = new T.Mesh(splashGeo, mat);
      ring.rotation.x = -Math.PI / 2;
      ring.visible = false;
      group.add(ring);
      return { ring, t0: e.tick / tickHz + 0.4, x: e.x, z: e.y };
    });

  const collapseDepthMat = attachCollapseShadowClip(group, collapseUniforms);
  extraMats.push(collapseDepthMat);
  scene.add(group);

  return {
    update(currentRadius, sec, shrinking) {
      collapseUniforms.uCollapseR.value = shrinking ? currentRadius : 999.0;
      collapseUniforms.uShrinking.value = shrinking ? 1.0 : 0.0;
      collapseUniforms.uTime.value = sec;
      liquidMat.uniforms.uTime.value = sec;
      if (pitLiquidMat !== liquidMat) pitLiquidMat.uniforms.uTime.value = sec;
      for (let k = 0; k < groundDecos.length; k++) {
        const gd = groundDecos[k];
        gd.obj.visible = !shrinking || gd.rEff <= currentRadius - 0.08;
      }
      for (const sp of splashes) {
        const age = sec - sp.t0;
        if (age < 0 || age > 0.9) {
          sp.ring.visible = false;
          continue;
        }
        const u = age / 0.9;
        sp.ring.visible = true;
        sp.ring.position.set(sp.x, liquidY + 0.03, sp.z);
        sp.ring.scale.setScalar(0.6 + u * 2.6);
        sp.ring.material.opacity = 0.9 * (1 - u);
      }
      const ptype = s.particles.type;
      const dirY = (ptype === 'snow' || ptype === 'leaves') ? -1 : ((ptype === 'embers' || ptype === 'spray') ? 1 : 0.15);
      for (let k = 0; k < pCount; k++) {
        const b = pBase[k];
        const y = ((((b.y + dirY * sec * b.sp) % 8) + 8) % 8) - 0.5;
        pPos[k * 3] = b.x + Math.sin(sec * 0.7 + b.ph) * 0.6;
        pPos[k * 3 + 1] = y;
        pPos[k * 3 + 2] = b.z + Math.cos(sec * 0.6 + b.ph) * 0.6;
      }
      pGeo.attributes.position.needsUpdate = true;
    },
    dispose() {
      scene.remove(group);
      textures.forEach((t) => t.dispose());
      const geos = new Set();
      const mats = new Set(extraMats);
      group.traverse((o) => {
        if (o.geometry) geos.add(o.geometry);
        if (Array.isArray(o.material)) o.material.forEach((m) => mats.add(m));
        else if (o.material) mats.add(o.material);
      });
      geos.forEach((g) => g.dispose());
      mats.forEach((m) => m.dispose());
    }
  };
}

function buildChamferedHexGeo(radius, height, bevel = 0.065) {
  const b = Math.min(bevel, radius * 0.28, height * 0.18);
  const pts = [
    new T.Vector2(0, 0),
    new T.Vector2(Math.max(0.02, radius - b), 0),
    new T.Vector2(radius, b),
    new T.Vector2(radius, Math.max(b, height - b)),
    new T.Vector2(Math.max(0.02, radius - b), height),
    new T.Vector2(0, height)
  ];
  const geo = new T.LatheGeometry(pts, 6);
  geo.computeVertexNormals();
  return geo;
}

function buildCrystalShardGeo(radius, height) {
  const tipH = Math.min(height * 0.34, radius * 2.1);
  const bodyH = Math.max(0.1, height - tipH);
  const pts = [
    new T.Vector2(0, 0),
    new T.Vector2(radius * 0.88, 0),
    new T.Vector2(radius, bodyH * 0.55),
    new T.Vector2(radius * 0.92, bodyH),
    new T.Vector2(0.015, height)
  ];
  const geo = new T.LatheGeometry(pts, 6);
  geo.computeVertexNormals();
  return geo;
}

function addMiniatureStoneLantern(parent, x, y, z, scale, stoneMat, glowMat) {
  const g = new T.Group();
  g.position.set(x, y, z);
  g.scale.setScalar(scale);
  const base = new T.Mesh(new T.CylinderGeometry(0.16, 0.22, 0.14, 6), stoneMat);
  base.position.y = 0.07;
  const firebox = new T.Mesh(new T.CylinderGeometry(0.13, 0.13, 0.20, 6), glowMat);
  firebox.position.y = 0.24;
  const roof = new T.Mesh(new T.ConeGeometry(0.28, 0.18, 6), stoneMat);
  roof.position.y = 0.41;
  roof.castShadow = true;
  const finial = new T.Mesh(new T.SphereGeometry(0.055, 6, 6), stoneMat);
  finial.position.y = 0.52;
  g.add(base, firebox, roof, finial);
  parent.add(g);
}

// ---------------------------------------------------------------------------
// Obstacle props: what a pillar (circle) or wall (capsule) looks like, by the `kind` the map gives
// it. The solid part at body height always fills the collision footprint, so nothing that looks
// passable blocks and nothing that looks solid lets players through.
// ---------------------------------------------------------------------------

let CURRENT_OBSTACLE_KINDS = { pillars: [], walls: [] };

function obstacleKindForPillar(x, z) {
  let best = '';
  let bestD = 0.05;
  for (const e of CURRENT_OBSTACLE_KINDS.pillars) {
    const d = Math.hypot(e.x - x, e.z - z);
    if (d < bestD) {
      bestD = d;
      best = e.kind;
    }
  }
  return best;
}

function makePropMats(env) {
  const cache = new Map();
  const mat = (color, extra = {}) => {
    const key = color + JSON.stringify(extra);
    if (!cache.has(key)) {
      cache.set(key, litMat({ color, roughness: 0.88, metalness: 0.0, ...extra }));
    }
    return cache.get(key);
  };
  return { mat, all: () => [...cache.values()] };
}

function propMesh(group, geo, material, x, y, z, rx = 0, ry = 0, rz = 0) {
  const m = new T.Mesh(geo, material);
  m.position.set(x, y, z);
  m.rotation.set(rx, ry, rz);
  m.castShadow = true;
  m.receiveShadow = true;
  group.add(m);
  return m;
}

function buildPillarProp(kind, r, seed, env, M) {
  const g = new T.Group();
  const h = (k) => hash01(seed * 31 + k * 17);
  const stone = env?.rockColor || '#a9a39a';
  const leaf = env?.trees?.leaf || '#4fa64a';
  const leafLight = env?.trees?.leafLight || '#8fd46a';
  const snowy = Boolean(env?.trees?.snowcap);
  const k = kind === 'ice' ? 'ice_spire' : kind;
  if (k === 'tree') {
    propMesh(g, new T.CylinderGeometry(r * 0.95, r * 1.05, 0.32, 14), M.mat('#6e4e32'), 0, 0.16, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.42, r * 0.58, 2.0, 10), M.mat('#7a5232'), 0, 1.2, 0);
    const crown = M.mat(leaf);
    const crown2 = M.mat(leafLight);
    propMesh(g, new T.SphereGeometry(r * 1.2, 16, 12), crown, 0, 2.7, 0);
    propMesh(g, new T.SphereGeometry(r * 0.75, 14, 10), crown, r * 0.6, 2.35, r * 0.2);
    propMesh(g, new T.SphereGeometry(r * 0.7, 14, 10), crown, -r * 0.6, 2.4, -r * 0.25);
    propMesh(g, new T.SphereGeometry(r * 0.8, 14, 10), crown2, r * 0.15, 3.4, -r * 0.1);
  } else if (k === 'pine') {
    propMesh(g, new T.CylinderGeometry(r * 0.95, r * 1.02, 0.28, 12), M.mat('#6b5a4a'), 0, 0.14, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.25, r * 0.32, 0.9, 8), M.mat('#6a4a32'), 0, 0.6, 0);
    for (let i = 0; i < 3; i++) {
      const cr = r * (1.35 - i * 0.32);
      propMesh(g, new T.ConeGeometry(cr, 1.15, 10), M.mat(env?.trees?.pine || '#2f6f4a'), 0, 1.25 + i * 0.7, 0, 0, i * 0.5);
      if (snowy) propMesh(g, new T.ConeGeometry(cr * 0.55, 0.42, 10), M.mat('#ffffff'), 0, 1.6 + i * 0.7, 0, 0, i * 0.5);
    }
  } else if (k === 'well') {
    const st = M.mat('#b9b2a6', { flatShading: true });
    propMesh(g, new T.CylinderGeometry(r, r * 1.04, 0.85, 14), st, 0, 0.42, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.72, r * 0.72, 0.04, 14), M.mat('#2b5a7a'), 0, 0.86, 0);
    propMesh(g, new T.BoxGeometry(0.12, 1.3, 0.12), M.mat('#7a5232'), r * 0.78, 1.45, 0);
    propMesh(g, new T.BoxGeometry(0.12, 1.3, 0.12), M.mat('#7a5232'), -r * 0.78, 1.45, 0);
    propMesh(g, new T.ConeGeometry(r * 1.2, 0.7, 4), M.mat(env?.houses?.roof || '#c8534a'), 0, 2.35, 0, 0, Math.PI / 4);
    propMesh(g, new T.CylinderGeometry(0.06, 0.06, r * 1.6, 6), M.mat('#6a4a32'), 0, 1.75, 0, 0, 0, Math.PI / 2);
  } else if (k === 'hut') {
    propMesh(g, new T.CylinderGeometry(r, r * 1.03, 0.25, 16), M.mat('#9a8a74'), 0, 0.12, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.94, r * 0.96, 1.45, 16), M.mat('#d8c39a'), 0, 0.95, 0);
    propMesh(g, new T.ConeGeometry(r * 1.32, 1.35, 16), M.mat('#b88a4a'), 0, 2.33, 0);
    propMesh(g, new T.BoxGeometry(0.5, 0.95, 0.12), M.mat('#5a3a22'), 0, 0.72, r * 0.93);
  } else if (k === 'tower') {
    const st = M.mat(snowy ? '#b8bec8' : '#a79f94', { flatShading: true });
    const st2 = M.mat(snowy ? '#9aa2ae' : '#8e867c', { flatShading: true });
    propMesh(g, new T.CylinderGeometry(r * 0.92, r, 2.5, 12), st, 0, 1.25, 0);
    propMesh(g, new T.CylinderGeometry(r * 1.0, r * 1.02, 0.3, 12), st2, 0, 0.15, 0);
    for (let i = 0; i < 8; i++) {
      const a = (i / 8) * Math.PI * 2;
      const hh = 0.25 + h(i) * 0.6;
      if (h(i + 20) < 0.3) continue;  // fallen merlons: a broken crown
      propMesh(g, new T.BoxGeometry(r * 0.42, hh, r * 0.3), st2, Math.cos(a) * r * 0.8, 2.5 + hh / 2, Math.sin(a) * r * 0.8, 0, -a);
    }
    propMesh(g, new T.BoxGeometry(0.16, 0.5, 0.1), M.mat('#2a2622'), 0, 1.6, r * 0.93);
    if (snowy) propMesh(g, new T.CylinderGeometry(r * 0.8, r * 0.8, 0.06, 12), M.mat('#ffffff'), 0, 2.52, 0);
  } else if (k === 'hill') {
    const base = M.mat(stone, { flatShading: true });
    const top = M.mat(snowy ? '#ffffff' : (env?.ground || '#7cc552'), { flatShading: true });
    const main = propMesh(g, new T.DodecahedronGeometry(r * 1.02, 1), base, 0, r * 0.32, 0, h(1) * 3, h(2) * 3, 0);
    main.scale.set(1, 0.62, 1);
    const knob = propMesh(g, new T.DodecahedronGeometry(r * 0.62, 0), base, r * 0.18, r * 0.85, -r * 0.1, h(3) * 3, h(4) * 3, 0);
    knob.scale.set(1, 0.8, 1);
    const cap = propMesh(g, new T.SphereGeometry(r * 0.5, 10, 6, 0, Math.PI * 2, 0, Math.PI / 2), top, r * 0.18, r * 1.18, -r * 0.1);
    cap.scale.set(1, 0.45, 1);
  } else if (k === 'cinder_cone') {
    propMesh(g, new T.CylinderGeometry(r * 0.38, r, r * 1.1, 12), M.mat('#4a3e44', { flatShading: true }), 0, r * 0.55, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.3, r * 0.3, 0.06, 12),
      M.mat('#ff7a1a', { emissive: new T.Color('#ff5a00'), emissiveIntensity: 2.0 }), 0, r * 1.11, 0);
  } else if (k === 'rock') {
    const st = M.mat(stone, { flatShading: true });
    const a = propMesh(g, new T.DodecahedronGeometry(r * 0.95, 0), st, 0, r * 0.55, 0, h(1) * 3, h(2) * 3, 0);
    a.scale.set(1.05, 0.78, 1.05);
    propMesh(g, new T.DodecahedronGeometry(r * 0.55, 0), st, r * 0.5, r * 1.15, -r * 0.2, h(3) * 3, h(4) * 3, 0);
    if (snowy) propMesh(g, new T.SphereGeometry(r * 0.55, 10, 6, 0, Math.PI * 2, 0, Math.PI / 2), M.mat('#ffffff'), 0, r * 1.05, 0).scale.set(1, 0.4, 1);
  } else if (k === 'ice_spire') {
    const ice = M.mat('#c8ecff', { roughness: 0.25, emissive: new T.Color('#5aa8d8'), emissiveIntensity: 0.15, flatShading: true });
    const ice2 = M.mat('#9ad2f2', { roughness: 0.3, flatShading: true });
    propMesh(g, new T.CylinderGeometry(r * 0.7, r, 2.2, 6), ice, 0, 1.1, 0, 0, h(1) * 2);
    propMesh(g, new T.ConeGeometry(r * 0.7, 0.8, 6), ice, 0, 2.6, 0, 0, h(1) * 2);
    propMesh(g, new T.CylinderGeometry(r * 0.3, r * 0.42, 1.2, 6), ice2, r * 0.6, 0.6, r * 0.3, 0.25, 0, -0.2);
    propMesh(g, new T.CylinderGeometry(r * 0.26, r * 0.36, 0.9, 6), ice2, -r * 0.55, 0.45, -r * 0.4, -0.2, 0, 0.25);
  } else if (k === 'column') {
    const ss = M.mat('#e2cc9a', { flatShading: true });
    const ss2 = M.mat('#cdb27c', { flatShading: true });
    propMesh(g, new T.CylinderGeometry(r, r * 1.05, 0.32, 12), ss2, 0, 0.16, 0);
    const shaftH = 1.3 + h(1) * 1.3;
    propMesh(g, new T.CylinderGeometry(r * 0.62, r * 0.66, shaftH, 14), ss, 0, 0.32 + shaftH / 2, 0);
    if (h(2) > 0.5) {
      propMesh(g, new T.BoxGeometry(r * 1.5, 0.25, r * 1.5), ss2, 0, 0.32 + shaftH + 0.12, 0, 0, h(3), 0);
    } else {
      propMesh(g, new T.CylinderGeometry(r * 0.62, r * 0.62, 0.45, 14), ss, r * 0.1, 0.32 + shaftH + 0.18, 0, 0.35, 0, 0.3);
    }
  } else if (k === 'cactus') {
    propMesh(g, new T.CylinderGeometry(r, r * 1.08, 0.2, 14), M.mat('#d9b47a'), 0, 0.1, 0);
    const c = M.mat(env?.trees?.cactus || '#5f9a46');
    propMesh(g, new T.CapsuleGeometry(r * 0.5, 1.7, 6, 12), c, 0, 1.25, 0);
    propMesh(g, new T.CapsuleGeometry(r * 0.26, 0.6, 4, 10), c, -r * 0.7, 1.4, 0, 0, 0, 0.3);
    propMesh(g, new T.CapsuleGeometry(r * 0.24, 0.5, 4, 10), c, r * 0.68, 1.7, 0, 0, 0, -0.3);
    propMesh(g, new T.SphereGeometry(r * 0.18, 8, 6), M.mat('#ff7aa2'), 0, 2.42, 0);
  } else if (k === 'basalt') {
    const b1 = M.mat('#4a4448', { flatShading: true });
    const b2 = M.mat('#5c5458', { flatShading: true });
    propMesh(g, new T.CylinderGeometry(r, r * 1.04, 0.22, 6), M.mat('#ff7a2a', { emissive: new T.Color('#ff5a00'), emissiveIntensity: 0.9 }), 0, 0.11, 0);
    propMesh(g, new T.CylinderGeometry(r * 0.55, r * 0.58, 2.2, 6), b1, 0, 1.2, 0, 0, 0.3);
    propMesh(g, new T.CylinderGeometry(r * 0.4, r * 0.42, 1.5, 6), b2, r * 0.52, 0.85, r * 0.25, 0, 0.9);
    propMesh(g, new T.CylinderGeometry(r * 0.38, r * 0.4, 1.1, 6), b1, -r * 0.5, 0.65, -r * 0.38, 0, 0.5);
  } else if (k === 'lighthouse') {
    propMesh(g, new T.CylinderGeometry(r, r * 1.06, 0.45, 16), M.mat('#9aa4b0', { flatShading: true }), 0, 0.22, 0);
    const white = M.mat('#f6f4ee');
    const red = M.mat('#d8453a');
    const H = 3.6;
    for (let i = 0; i < 4; i++) {
      const y0 = 0.45 + (i * H) / 4;
      const ra = r * (0.82 - 0.06 * i);
      const rb = r * (0.82 - 0.06 * (i + 1));
      propMesh(g, new T.CylinderGeometry(rb, ra, H / 4, 16), i % 2 ? red : white, 0, y0 + H / 8, 0);
    }
    propMesh(g, new T.CylinderGeometry(r * 0.48, r * 0.48, 0.55, 12),
      M.mat('#fff2a8', { emissive: new T.Color('#ffd34a'), emissiveIntensity: 1.2 }), 0, 0.45 + H + 0.28, 0);
    propMesh(g, new T.ConeGeometry(r * 0.6, 0.55, 12), red, 0, 0.45 + H + 0.82, 0);
  } else if (k === 'barrels') {
    const wood = M.mat('#9a6a3a');
    const band = M.mat('#4a4a4a');
    const spots = [[-0.35, -0.25], [0.35, -0.2], [0, 0.35]];
    spots.forEach(([dx, dz], i) => {
      propMesh(g, new T.CylinderGeometry(r * 0.38, r * 0.38, 0.85, 12), wood, dx * r, 0.42, dz * r);
      propMesh(g, new T.TorusGeometry(r * 0.38, 0.03, 6, 16), band, dx * r, 0.62, dz * r, Math.PI / 2, 0, 0);
      if (i === 2) propMesh(g, new T.CylinderGeometry(r * 0.36, r * 0.36, 0.8, 12), wood, dx * r, 1.25, dz * r);
    });
  } else if (k === 'reeds') {
    propMesh(g, new T.CylinderGeometry(r, r * 1.05, 0.18, 16), M.mat('#4b9b36'), 0, 0.09, 0);
    for (let i = 0; i < 6; i++) {
      const a = (i / 6) * Math.PI * 2 + h(i) * 0.6;
      const rr = i === 0 ? 0 : r * 0.55;
      const hh = 1.5 + h(i + 7) * 0.8;
      propMesh(g, new T.CylinderGeometry(0.05, 0.07, hh, 6), M.mat('#7fbf4a'), Math.cos(a) * rr, hh / 2, Math.sin(a) * rr);
      propMesh(g, new T.CapsuleGeometry(0.11, 0.32, 4, 8), M.mat('#7a4a2a'), Math.cos(a) * rr, hh + 0.05, Math.sin(a) * rr);
    }
  } else {
    propMesh(g, new T.CylinderGeometry(r * 0.9, r, 2.0, 14), M.mat(stone, { flatShading: true }), 0, 1.0, 0);
  }
  return g;
}

// Wall props are built along +x from -halfL to +halfL (capsule axis), half-width r, ground at y=0.
function buildWallProp(kind, halfL, r, seed, env, M) {
  const g = new T.Group();
  const h = (k) => hash01(seed * 37 + k * 13);
  const stone = env?.rockColor || '#a9a39a';
  const snowy = Boolean(env?.trees?.snowcap);
  if (kind === 'house') {
    // Largest box that fits the capsule: half-width 0.85 r, half-length halfL + 0.52 r.
    const bw = r * 0.85;
    const bl = halfL + r * 0.52;
    const H = 1.55;
    const wallCol = snowy ? '#cfc6ba' : (env?.houses?.wall || '#f2e6d0');
    propMesh(g, new T.BoxGeometry(bl * 2, 0.22, bw * 2), M.mat('#8a8278', { flatShading: true }), 0, 0.11, 0);
    propMesh(g, new T.BoxGeometry(bl * 2, H, bw * 2), M.mat(wallCol), 0, 0.22 + H / 2, 0);
    const roofCol = h(1) > 0.5 ? (env?.houses?.roof || '#e0563f') : (env?.houses?.roof2 || '#4a7fd0');
    const tri = new T.Shape([new T.Vector2(-bw - 0.1, 0), new T.Vector2(bw + 0.1, 0), new T.Vector2(0, 1.05)]);
    const roofGeo = new T.ExtrudeGeometry(tri, { depth: bl * 2 + 0.16, bevelEnabled: false });
    roofGeo.translate(0, 0, -(bl + 0.08));
    roofGeo.rotateY(Math.PI / 2);
    propMesh(g, roofGeo, M.mat(roofCol), 0, 0.22 + H, 0);
    if (snowy) {
      const sGeo = new T.ExtrudeGeometry(new T.Shape([new T.Vector2(-bw - 0.12, 0.02), new T.Vector2(bw + 0.12, 0.02), new T.Vector2(0, 1.09)]),
        { depth: bl * 2 + 0.2, bevelEnabled: false });
      sGeo.translate(0, 0, -(bl + 0.1));
      sGeo.rotateY(Math.PI / 2);
      const sm = propMesh(g, sGeo, M.mat('#ffffff'), 0, 0.22 + H + 0.05, 0);
      sm.scale.set(1, 0.9, 0.7);
    }
    propMesh(g, new T.BoxGeometry(0.3, 0.7, 0.3), M.mat('#8a5a4a'), bl * 0.45, 0.22 + H + 0.75, bw * 0.4);
    propMesh(g, new T.BoxGeometry(0.5, 0.95, 0.06), M.mat('#6a4428'), -bl * 0.3, 0.22 + 0.48, bw + 0.02);
    for (const sx of [-0.65, 0.35]) {
      propMesh(g, new T.BoxGeometry(0.42, 0.38, 0.05), M.mat('#9ad0ee', { roughness: 0.3 }), bl * sx + 0.4, 0.22 + 0.95, bw + 0.03);
      propMesh(g, new T.BoxGeometry(0.42, 0.38, 0.05), M.mat('#9ad0ee', { roughness: 0.3 }), bl * sx + 0.4, 0.22 + 0.95, -bw - 0.03);
    }
    // Round ends of the footprint: low shrubs fill the capsule caps.
    for (const sx of [-1, 1]) {
      const bush = propMesh(g, new T.SphereGeometry(r * 0.55, 10, 8), M.mat(env?.trees?.leaf || '#4fa64a'), sx * (halfL + r * 0.55), r * 0.35, 0);
      bush.scale.set(0.9, 0.8, 1.2);
    }
  } else if (kind === 'ruin_wall') {
    // A collapsed building wall: a rubble heap fills the whole footprint, and the broken stub of the
    // wall (with a window gap) stands on it.
    const sandy = env?.style === 'contours';
    const st = M.mat(sandy ? '#e2c894' : '#c9bfae', { flatShading: true });
    const st2 = M.mat(sandy ? '#c9a870' : '#a89e8e', { flatShading: true });
    const moss = M.mat(env?.trees?.leaf || '#6aa646');
    propMesh(g, buildExtrudedStadium(halfL, r, 0.42, 0.12, 0.12, 0.0), st2, 0, 0, 0);
    const span = halfL * 2 + r * 0.9;
    const thick = r * 1.0;
    const n = Math.max(4, Math.round(span / 0.42));
    const tallEnd = h(2) > 0.5;
    const win = tallEnd ? n - 3 - Math.floor(h(1) * Math.max(1, n * 0.3)) : 1 + Math.floor(h(1) * Math.max(1, n * 0.3));
    for (let i = 0; i < n; i++) {
      const x = -span / 2 + (span * (i + 0.5)) / n;
      const u = i / (n - 1);
      // Tallest at one end, crumbling toward the other, with a jagged top.
      let top = 0.75 + (tallEnd ? u : 1 - u) * 1.35 + (h(i + 10) - 0.5) * 0.35;
      if (i >= win - 1 && i <= win + 2) top = Math.max(top, i === win || i === win + 1 ? 1.9 : 1.7);
      const w = span / n - 0.02;
      if (i === win || i === win + 1) {
        propMesh(g, new T.BoxGeometry(w, 0.55, thick), st, x, 0.42 + 0.27, 0);
        propMesh(g, new T.BoxGeometry(w, top - 1.56, thick), st, x, 0.42 + 1.56 + (top - 1.56) / 2, 0);
      } else {
        propMesh(g, new T.BoxGeometry(w, top, thick), i % 2 ? st : st2, x, 0.42 + top / 2 - 0.02, (h(i + 30) - 0.5) * 0.05);
      }
    }
    propMesh(g, new T.BoxGeometry((span / n) * 2.3, 0.14, thick * 1.06), st2, -span / 2 + (span * (win + 1)) / n, 0.42 + 1.5, 0);
    for (let k = 0; k < 5; k++) {
      const x = (h(k + 40) - 0.5) * span * 0.9;
      const side = h(k + 50) > 0.5 ? 1 : -1;
      const b = propMesh(g, new T.BoxGeometry(0.32, 0.2, 0.24), k % 2 ? st : st2, x, 0.5, side * r * 0.75, 0, h(k + 60) * 3, (h(k + 70) - 0.5) * 0.4);
      b.scale.setScalar(0.8 + h(k + 80) * 0.5);
    }
    if (!sandy) {
      for (let k = 0; k < 2; k++) {
        const x = (h(k + 90) - 0.5) * span * 0.7;
        propMesh(g, new T.SphereGeometry(r * 0.32, 8, 6), moss, x, 0.46, (k ? 1 : -1) * r * 0.55).scale.set(1.4, 0.45, 0.8);
      }
    }
  } else if (kind === 'crates') {
    // Cargo on a pallet: the pallet fills the footprint, crates and sacks stack on top.
    const wood = M.mat('#b07a44');
    const wood2 = M.mat('#8a5a32');
    const sack = M.mat('#d8c8a0');
    propMesh(g, buildExtrudedStadium(halfL, r, 0.22, 0.04, 0.04, 0.0), wood2, 0, 0, 0);
    const n = Math.max(2, Math.round((halfL * 2 + r) / 0.95));
    const span = halfL * 2 + r * 0.6;
    for (let i = 0; i < n; i++) {
      const x = -span / 2 + (span * (i + 0.5)) / n;
      const sz = Math.min(r * 1.6, span / n - 0.06);
      propMesh(g, new T.BoxGeometry(sz, sz * 0.9, sz), i % 2 ? wood : wood2, x, 0.22 + sz * 0.45, 0, 0, (h(i) - 0.5) * 0.3, 0);
      propMesh(g, new T.BoxGeometry(sz * 1.02, 0.06, sz * 0.2), wood2, x, 0.22 + sz * 0.45, 0, 0, (h(i) - 0.5) * 0.3, 0);
      if (h(i + 5) > 0.45) {
        const s2 = sz * 0.75;
        propMesh(g, new T.BoxGeometry(s2, s2 * 0.9, s2), i % 2 ? wood2 : wood, x + (h(i + 7) - 0.5) * 0.2, 0.22 + sz * 0.9 + s2 * 0.45, 0, 0, h(i + 9), 0);
      }
    }
    propMesh(g, new T.SphereGeometry(r * 0.42, 10, 8), sack, halfL + r * 0.45, 0.42, 0).scale.set(0.9, 0.75, 1.1);
    propMesh(g, new T.SphereGeometry(r * 0.4, 10, 8), sack, -halfL - r * 0.45, 0.4, r * 0.1).scale.set(0.9, 0.75, 1.1);
  } else if (kind === 'log') {
    const bark = M.mat('#7a5232', { flatShading: true });
    const cut = M.mat('#d9b47a');
    const len = halfL * 2 + r * 1.6;
    const log = propMesh(g, new T.CylinderGeometry(r * 0.98, r, len, 12), bark, 0, r * 0.98, 0, 0, 0, Math.PI / 2);
    log.material = bark;
    propMesh(g, new T.CylinderGeometry(r * 0.9, r * 0.9, 0.04, 12), cut, len / 2 + 0.01, r * 0.98, 0, 0, 0, Math.PI / 2);
    propMesh(g, new T.CylinderGeometry(r * 0.9, r * 0.9, 0.04, 12), cut, -len / 2 - 0.01, r * 0.98, 0, 0, 0, Math.PI / 2);
    propMesh(g, new T.SphereGeometry(r * 0.45, 8, 6), M.mat('#5f9e3c'), halfL * 0.2, r * 1.75, 0).scale.set(1.6, 0.45, 1);
    propMesh(g, new T.CylinderGeometry(0.08, 0.12, 0.8, 6), bark, -halfL * 0.4, r * 1.7, r * 0.3, 0.6, 0, 0.4);
  } else if (kind === 'boat') {
    const hullCol = snowy ? '#9a7a5a' : '#a86e3e';
    const hull = propMesh(g, new T.SphereGeometry(r, 18, 10, 0, Math.PI * 2, Math.PI / 2, Math.PI / 2), M.mat(hullCol), 0, r * 0.62, 0);
    hull.scale.set((halfL + r) / r, 0.62, 0.95);
    propMesh(g, new T.CylinderGeometry(r * 0.95, r * 0.95, 0.06, 18), M.mat('#c89a62'), 0, r * 0.6, 0).scale.set((halfL + r) / r * 0.98, 1, 0.98);
    propMesh(g, new T.TorusGeometry(r * 0.95, 0.07, 6, 24), M.mat('#f2efe6'), 0, r * 0.6, 0, Math.PI / 2, 0, 0).scale.set((halfL + r) / r * 0.98, 0.98, 1);
    propMesh(g, new T.BoxGeometry(0.16, 0.12, r * 1.6), M.mat('#7a5232'), halfL * 0.2, r * 0.68, 0);
    if (snowy) propMesh(g, new T.SphereGeometry(r * 0.7, 10, 6, 0, Math.PI * 2, 0, Math.PI / 2), M.mat('#ffffff'), -halfL * 0.3, r * 0.6, 0).scale.set(1.4, 0.25, 0.9);
  } else if (kind === 'basalt_wall') {
    const b1 = M.mat('#4a4448', { flatShading: true });
    const b2 = M.mat('#5c5458', { flatShading: true });
    propMesh(g, new T.BoxGeometry(halfL * 2 + r * 1.4, 0.18, r * 1.9), M.mat('#ff7a2a', { emissive: new T.Color('#ff5a00'), emissiveIntensity: 0.9 }), 0, 0.09, 0);
    const n = Math.max(3, Math.round((halfL * 2 + r * 1.6) / 0.55));
    for (let i = 0; i < n; i++) {
      const x = -(halfL + r * 0.7) + ((halfL * 2 + r * 1.4) * (i + 0.5)) / n;
      const hh = 1.0 + h(i) * 0.9;
      propMesh(g, new T.CylinderGeometry(0.32, 0.34, hh, 6), i % 2 ? b1 : b2, x, hh / 2, (h(i + 9) - 0.5) * r * 0.6, 0, h(i + 3));
    }
  } else if (kind === 'breakwater') {
    const st = M.mat(stone, { flatShading: true });
    const st2 = M.mat('#c4cbd3', { flatShading: true });
    propMesh(g, buildExtrudedStadium(halfL, r, 0.95, 0.12, 0.12, 0.0), st, 0, 0, 0);
    const n = Math.max(2, Math.round((halfL * 2) / 0.85));
    for (let i = 0; i <= n; i++) {
      const lx = -halfL + (2 * halfL * i) / n;
      propMesh(g, new T.DodecahedronGeometry(r * (0.7 + 0.25 * h(i)), 0), i % 2 ? st2 : st, lx, 0.95 + r * 0.3, (h(i + 3) - 0.5) * r * 0.5, h(i) * 3, h(i + 5) * 3, 0);
    }
  } else {
    propMesh(g, buildExtrudedStadium(halfL, r, 1.3, 0.1, 0.1, 0.0), M.mat(stone, { flatShading: true }), 0, 0, 0);
  }
  return g;
}

function makePillarsManager(scene, initialPillars = [], theme = THEMES.emerald_coast) {
  const group = new T.Group();
  scene.add(group);
  let builtKey = '';
  let entries = [];
  let floatingRunes = [];

  const pt = theme.pillar;
  const style = pt.style || 'coastal_ruin';
  const pillarTex = buildWallTexture(theme);
  const propMats = makePropMats(theme.toon?.env);

  const plinthMat = litMat({
    color: pt.plinth,
    roughness: clamp(pt.roughness + 0.08, 0.2, 0.98),
    metalness: pt.metalness,
    flatShading: true
  });
  const plainShaft = style === 'basalt' || style === 'toon';
  const shaftMat = litMat({
    color: plainShaft ? pt.shaft : 0xffffff,
    map: plainShaft ? null : pillarTex,
    roughness: pt.roughness,
    metalness: pt.metalness,
    flatShading: style === 'basalt'
  });
  const basaltDarkMat = style === 'basalt'
    ? litMat({
        color: pt.plinth,
        roughness: 0.80,
        metalness: 0.18,
        flatShading: true
      })
    : null;
  const trimMat = litMat({
    color: pt.trim,
    emissive: pt.trimEmissive ?? 0x000000,
    emissiveIntensity: pt.trimEmissiveIntensity ?? 0,
    roughness: Math.max(0.22, pt.roughness - 0.22),
    metalness: Math.min(0.88, pt.metalness + 0.30),
    flatShading: true
  });
  const capMat = litMat({
    color: pt.cap,
    roughness: Math.max(0.2, pt.roughness - 0.08),
    metalness: pt.metalness,
    flatShading: true
  });
  const mossMat = pt.moss
    ? litMat({ color: pt.moss, roughness: 0.92 })
    : null;
  const fernMat = pt.moss
    ? litMat({ color: 0x4f8446, roughness: 0.88 })
    : null;
  const crystalCyanMat = style === 'ice_crystal'
    ? litMat({
        color: pt.shaft,
        emissive: 0x16a3c7,
        emissiveIntensity: 0.45,
        roughness: 0.16,
        metalness: 0.12,
        transparent: true,
        opacity: 0.84,
        flatShading: true
      })
    : null;
  const crystalVioletMat = style === 'ice_crystal'
    ? litMat({
        color: pt.violetCrystal ?? 0xa79cf8,
        emissive: 0x6d4aff,
        emissiveIntensity: 0.38,
        roughness: 0.18,
        metalness: 0.14,
        transparent: true,
        opacity: 0.80,
        flatShading: true
      })
    : null;
  const lanternMat = litMat({
    color: pt.lanternColor ?? pt.runeColor ?? theme.wall?.lanternColor ?? 0xfff0a6,
    emissive: pt.lanternEmissive ?? pt.runeEmissive ?? theme.wall?.lanternEmissive ?? 0xf59e0b,
    emissiveIntensity: 1.50,
    roughness: 0.20
  });
  const obeliskTipMat = pt.obeliskTip
    ? litMat({
        color: pt.obeliskTip,
        emissive: 0x6b4710,
        emissiveIntensity: 0.32,
        roughness: 0.28,
        metalness: 0.78,
        flatShading: true
      })
    : null;
  const rockRootMat = litMat({
    color: pt.rockRoot,
    roughness: 0.94,
    metalness: 0.04,
    flatShading: true
  });

  const scaleCylinderWallUVs = (geo, radius, height) => {
    const uv = geo.attributes.uv;
    const norm = geo.attributes.normal;
    if (!uv || !norm) return;
    const uRep = Math.max(2, Math.round((2 * Math.PI * radius) / 2.4));
    const vRep = Math.max(1, height / 2.4);
    for (let i = 0; i < uv.count; i++) {
      if (Math.abs(norm.getY(i)) < 0.5) {
        uv.setXY(i, uv.getX(i) * uRep, uv.getY(i) * vRep);
      }
    }
    uv.needsUpdate = true;
  };

  const FOOTPRINT_CALM = new T.Color(pt.footprintCalm);
  const FOOTPRINT_CRACK = new T.Color(pt.footprintCrack);
  const tmpQuatTilt = new T.Quaternion();
  const tmpQuatRoll = new T.Quaternion();

  function clearEntries() {
    for (const item of entries) {
      item.pg.traverse((o) => {
        if (o.isMesh) o.geometry?.dispose();
      });
      item.footprintMat.dispose();
      group.remove(item.pg);
    }
    entries = [];
    floatingRunes = [];
  }

  function sync(pillars) {
    const list = Array.isArray(pillars) ? pillars : [];
    const key = JSON.stringify(list);
    if (key === builtKey) return;
    builtKey = key;

    clearEntries();

    list.forEach((pil, idx) => {
      const r = Math.max(0.25, Number(pil.r ?? 1.15));
      const x = Number(pil.x ?? 0);
      const z = Number(pil.y ?? 0);
      const dist = Math.hypot(x, z);
      const dirX = dist > 1e-4 ? x / dist : 1;
      const dirZ = dist > 1e-4 ? z / dist : 0;
      const tiltAxis = new T.Vector3(dirZ, 0, -dirX).normalize();
      const rollAxis = new T.Vector3(dirX, 0, dirZ).normalize();
      const seed = idx * 137 + 19;

      const pg = new T.Group();
      pg.position.set(x, 0, z);

      const rootRock = new T.Mesh(new T.CylinderGeometry(r * 0.94, r * 0.42, 1.15, 8), rockRootMat);
      rootRock.position.y = -0.575;
      rootRock.castShadow = true;
      rootRock.receiveShadow = true;
      pg.add(rootRock);

      if (style === 'toon') {
        // Natural obstacle shapes. The solid part at body height always fills the physics circle r.
        const shape = theme.toon?.pillar?.shape || 'post';
        const propKind = obstacleKindForPillar(x, z);
        const add = (geo, mat, x, y, z, ry = 0) => {
          const m = new T.Mesh(geo, mat);
          m.position.set(x, y, z);
          m.rotation.y = ry;
          pg.add(m);
          return m;
        };
        if (propKind) {
          pg.add(buildPillarProp(propKind, r, seed, theme.toon?.env, propMats));
        } else if (shape === 'rock') {
          add(new T.DodecahedronGeometry(r * 1.08, 0), shaftMat, 0, r * 0.62, 0, hash01(seed) * 3);
          add(new T.DodecahedronGeometry(r * 0.72, 0), capMat, r * 0.12, r * 1.35, -r * 0.08, hash01(seed + 1) * 3);
          add(new T.DodecahedronGeometry(r * 0.42, 0), plinthMat, r * 0.85, r * 0.2, r * 0.55, hash01(seed + 2) * 3);
        } else if (shape === 'reeds') {
          add(new T.CylinderGeometry(r * 1.0, r * 1.05, 0.18, 16), plinthMat, 0, 0.09, 0);
          for (let k = 0; k < 6; k++) {
            const a = (k / 6) * Math.PI * 2 + hash01(seed + k) * 0.6;
            const rr = k === 0 ? 0 : r * 0.55;
            const h = 1.5 + hash01(seed + k * 7) * 0.8;
            const stalk = add(new T.CylinderGeometry(0.05, 0.07, h, 6), shaftMat, Math.cos(a) * rr, h / 2, Math.sin(a) * rr);
            stalk.rotation.z = (hash01(seed + k * 3) - 0.5) * 0.25;
            add(new T.CapsuleGeometry(0.11, 0.32, 4, 8), capMat, Math.cos(a) * rr, h + 0.05, Math.sin(a) * rr);
          }
        } else if (shape === 'pine') {
          add(new T.CylinderGeometry(r * 0.32, r * 0.42, 0.9, 10), plinthMat, 0, 0.45, 0);
          for (let k = 0; k < 3; k++) {
            const cr = r * (1.25 - k * 0.3);
            add(new T.ConeGeometry(cr, 1.05, 10), shaftMat, 0, 1.0 + k * 0.62, 0, k * 0.4);
            add(new T.ConeGeometry(cr * 0.55, 0.42, 10), trimMat, 0, 1.0 + k * 0.62 + 0.36, 0, k * 0.4);
          }
          add(new T.CylinderGeometry(r * 1.0, r * 1.0, 0.5, 16), plinthMat, 0, 0.25, 0).visible = false;
        } else if (shape === 'ice') {
          add(new T.CylinderGeometry(r * 0.75, r * 1.0, 2.1, 6), shaftMat, 0, 1.05, 0, hash01(seed) * 2);
          add(new T.ConeGeometry(r * 0.75, 0.7, 6), capMat, 0, 2.45, 0, hash01(seed) * 2);
          add(new T.CylinderGeometry(r * 0.32, r * 0.45, 1.1, 6), capMat, r * 0.85, 0.55, r * 0.3, 0.4);
          add(new T.CylinderGeometry(r * 0.28, r * 0.38, 0.8, 6), plinthMat, -r * 0.7, 0.4, -r * 0.55, 0.9);
        } else if (shape === 'cactus') {
          add(new T.CylinderGeometry(r * 1.0, r * 1.1, 0.25, 16), plinthMat, 0, 0.12, 0);
          add(new T.CapsuleGeometry(r * 0.55, 1.6, 6, 12), shaftMat, 0, 1.25, 0);
          const armL = add(new T.CapsuleGeometry(r * 0.28, 0.55, 4, 10), shaftMat, -r * 0.75, 1.35, 0);
          armL.rotation.z = 0.25;
          const armR = add(new T.CapsuleGeometry(r * 0.26, 0.45, 4, 10), shaftMat, r * 0.72, 1.6, 0);
          armR.rotation.z = -0.25;
          add(new T.SphereGeometry(r * 0.22, 10, 8), capMat, 0, 2.38, 0);
        } else if (shape === 'tree') {
          add(new T.CylinderGeometry(r * 0.95, r * 1.08, 0.35, 14), plinthMat, 0, 0.17, 0);
          add(new T.CylinderGeometry(r * 0.62, r * 0.78, 2.0, 14), shaftMat, 0, 1.2, 0);
          add(new T.SphereGeometry(r * 1.35, 16, 12), capMat, 0, 2.75, 0);
          add(new T.SphereGeometry(r * 0.95, 14, 10), capMat, r * 0.85, 2.45, r * 0.3);
          add(new T.SphereGeometry(r * 0.9, 14, 10), capMat, -r * 0.8, 2.5, -r * 0.35);
          add(new T.SphereGeometry(r * 0.85, 14, 10), trimMat, r * 0.1, 3.35, -r * 0.1);
        } else if (shape === 'basalt') {
          add(new T.CylinderGeometry(r * 1.0, r * 1.06, 0.22, 6), trimMat, 0, 0.11, 0);
          add(new T.CylinderGeometry(r * 0.6, r * 0.62, 2.3, 6), shaftMat, 0, 1.15, 0, 0.3);
          add(new T.CylinderGeometry(r * 0.38, r * 0.4, 1.5, 6), capMat, r * 0.55, 0.75, r * 0.25, 0.9);
          add(new T.CylinderGeometry(r * 0.36, r * 0.38, 1.1, 6), plinthMat, -r * 0.5, 0.55, -r * 0.4, 0.5);
        } else {
          add(new T.CylinderGeometry(r * 1.0, r * 1.08, 0.32, 24), plinthMat, 0, 0.16, 0);
          add(new T.CylinderGeometry(r * 0.8, r * 0.86, 1.9, 24), shaftMat, 0, 1.27, 0);
          add(new T.SphereGeometry(r * 0.9, 24, 12, 0, Math.PI * 2, 0, Math.PI * 0.5), capMat, 0, 2.22, 0);
        }
        pg.traverse((o) => {
          if (o.isMesh) {
            o.castShadow = true;
            o.receiveShadow = true;
          }
        });
      } else if (style === 'basalt') {
        // Clustered dark hexagonal basalt columns of varied heights + glowing amber base seams
        const centerH = 2.15 + hash01(seed) * 0.55;
        const centerCol = new T.Mesh(buildChamferedHexGeo(r * 0.52, centerH, 0.06), shaftMat);
        centerCol.rotation.y = hash01(seed + 3) * Math.PI;
        centerCol.castShadow = true;
        centerCol.receiveShadow = true;
        pg.add(centerCol);

        const glowCore = new T.Mesh(new T.CylinderGeometry(r * 0.72, r * 0.80, 0.24, 6), trimMat);
        glowCore.position.y = 0.14;
        pg.add(glowCore);

        const ringCount = 6;
        for (let k = 0; k < ringCount; k++) {
          const a = (k / ringCount) * Math.PI * 2 + hash01(seed + k * 13) * 0.22;
          const colR = r * (0.34 + hash01(seed + k * 23) * 0.12);
          const colH = 0.95 + hash01(seed + k * 37) * 1.15;
          const rad = r * 0.56;
          const col = new T.Mesh(buildChamferedHexGeo(colR, colH, 0.05), k % 2 === 0 ? basaltDarkMat : shaftMat);
          col.position.set(Math.cos(a) * rad, 0, Math.sin(a) * rad);
          col.rotation.y = a;
          col.castShadow = true;
          col.receiveShadow = true;
          pg.add(col);
        }
      } else if (style === 'ice_crystal') {
        // Sculpted translucent cyan-violet faceted ice crystal cluster with inner glow
        const plinth = new T.Mesh(new T.CylinderGeometry(r * 0.95, r * 1.06, 0.30, 7), plinthMat);
        plinth.position.y = 0.15;
        plinth.castShadow = true;
        plinth.receiveShadow = true;
        pg.add(plinth);

        const mainH = 2.65 + hash01(seed) * 0.45;
        const mainShard = new T.Mesh(buildCrystalShardGeo(r * 0.54, mainH), crystalCyanMat);
        mainShard.position.y = 0.22;
        mainShard.rotation.set((hash01(seed + 5) - 0.5) * 0.12, hash01(seed + 7) * Math.PI, (hash01(seed + 11) - 0.5) * 0.12);
        mainShard.castShadow = true;
        pg.add(mainShard);

        const coreGlow = new T.Mesh(new T.OctahedronGeometry(r * 0.32, 0), trimMat);
        coreGlow.position.y = 0.85;
        pg.add(coreGlow);

        const shardCount = 5;
        for (let k = 0; k < shardCount; k++) {
          const a = (k / shardCount) * Math.PI * 2 + hash01(seed + k * 17) * 0.4;
          const shR = r * (0.28 + hash01(seed + k * 29) * 0.14);
          const shH = 1.25 + hash01(seed + k * 41) * 0.95;
          const shard = new T.Mesh(buildCrystalShardGeo(shR, shH), k % 2 === 0 ? crystalVioletMat : crystalCyanMat);
          shard.position.set(Math.cos(a) * r * 0.46, 0.18, Math.sin(a) * r * 0.46);
          shard.rotation.y = -a;
          shard.rotation.z = -(0.18 + hash01(seed + k * 53) * 0.22);
          shard.castShadow = true;
          pg.add(shard);
        }
      } else if (style === 'sandstone_obelisk') {
        // Tapered relief sandstone obelisk with bronze bands & gilded pyramidion
        const plinth = new T.Mesh(new T.CylinderGeometry(r * 0.98, r * 1.08, 0.34, 4), plinthMat);
        plinth.position.y = 0.17;
        plinth.rotation.y = Math.PI / 4;
        plinth.castShadow = true;
        plinth.receiveShadow = true;

        const isTall = r >= 1.0 || dist < 0.6;
        const shaftH = isTall ? 2.75 : 2.15;
        const shaftGeo = new T.CylinderGeometry(r * 0.60, r * 0.92, shaftH, 4);
        scaleCylinderWallUVs(shaftGeo, r * 0.8, shaftH);
        const shaft = new T.Mesh(shaftGeo, shaftMat);
        shaft.position.y = 0.34 + shaftH * 0.5;
        shaft.rotation.y = Math.PI / 4;
        shaft.castShadow = true;
        shaft.receiveShadow = true;

        const band = new T.Mesh(new T.CylinderGeometry(r * 0.78, r * 0.83, 0.22, 4), trimMat);
        band.position.y = 0.34 + shaftH * 0.45;
        band.rotation.y = Math.PI / 4;
        band.castShadow = true;

        const tip = new T.Mesh(new T.CylinderGeometry(0.02, r * 0.62, 0.78, 4), obeliskTipMat || capMat);
        tip.position.y = 0.34 + shaftH + 0.39;
        tip.rotation.y = Math.PI / 4;
        tip.castShadow = true;

        pg.add(plinth, shaft, band, tip);
      } else if (style === 'jade_screen') {
        // Sculpted celadon monolith with glowing jade filigree & miniature stone lantern
        const plinth = new T.Mesh(new T.CylinderGeometry(r * 0.98, r * 1.08, 0.30, 8), plinthMat);
        plinth.position.y = 0.15;
        plinth.castShadow = true;
        plinth.receiveShadow = true;

        const shaftGeo = new T.CylinderGeometry(r * 0.84, r * 0.92, 1.95, 8);
        scaleCylinderWallUVs(shaftGeo, r * 0.88, 1.95);
        const shaft = new T.Mesh(shaftGeo, shaftMat);
        shaft.position.y = 1.25;
        shaft.castShadow = true;
        shaft.receiveShadow = true;

        const band = new T.Mesh(new T.CylinderGeometry(r * 0.94, r * 0.94, 0.18, 8), trimMat);
        band.position.y = 1.25;
        band.castShadow = true;

        const eave = new T.Mesh(new T.CylinderGeometry(r * 0.62, r * 1.14, 0.28, 6), capMat);
        eave.position.y = 2.34;
        eave.castShadow = true;

        pg.add(plinth, shaft, band, eave);
        addMiniatureStoneLantern(pg, 0, 2.48, 0, clamp(r * 0.95, 0.75, 1.25), capMat, lanternMat);
      } else if (style === 'astral_monolith') {
        // Dark obsidian & brushed-brass monolith with gently floating glowing rune
        const plinth = new T.Mesh(new T.CylinderGeometry(r * 0.98, r * 1.06, 0.30, 8), plinthMat);
        plinth.position.y = 0.15;
        plinth.castShadow = true;
        plinth.receiveShadow = true;

        const shaftGeo = buildChamferedHexGeo(r * 0.88, 2.05, 0.08);
        const shaft = new T.Mesh(shaftGeo, shaftMat);
        shaft.position.y = 0.28;
        shaft.castShadow = true;
        shaft.receiveShadow = true;

        const brassLower = new T.Mesh(new T.TorusGeometry(r * 0.86, 0.06, 8, 6), trimMat);
        brassLower.rotation.x = Math.PI / 2;
        brassLower.position.y = 0.85;
        const brassUpper = new T.Mesh(new T.TorusGeometry(r * 0.84, 0.06, 8, 6), trimMat);
        brassUpper.rotation.x = Math.PI / 2;
        brassUpper.position.y = 1.88;

        const rune = new T.Mesh(new T.OctahedronGeometry(r * 0.34, 0), lanternMat);
        rune.position.y = 2.86;
        floatingRunes.push({ mesh: rune, baseY: 2.86, phase: seed * 0.13 });

        pg.add(plinth, shaft, brassLower, brassUpper, rune);
      } else {
        // coastal_ruin: Weathered cream-limestone monolith with terracotta cornice & moss tufts
        const plinth = new T.Mesh(new T.CylinderGeometry(r * 1.0, r * 1.08, 0.32, 12), plinthMat);
        plinth.position.y = 0.16;
        plinth.castShadow = true;
        plinth.receiveShadow = true;

        const shaftGeo = new T.CylinderGeometry(r * 0.86, r * 0.94, 2.0, 12);
        scaleCylinderWallUVs(shaftGeo, r * 0.9, 2.0);
        const shaft = new T.Mesh(shaftGeo, shaftMat);
        shaft.position.y = 1.30;
        shaft.castShadow = true;
        shaft.receiveShadow = true;

        const band = new T.Mesh(new T.CylinderGeometry(r * 0.98, r * 0.96, 0.22, 12), trimMat);
        band.position.y = 2.18;
        band.castShadow = true;

        const cap = new T.Mesh(new T.CylinderGeometry(r * 1.04, r * 0.94, 0.24, 12), capMat);
        cap.position.y = 2.40;
        cap.castShadow = true;
        cap.receiveShadow = true;
        pg.add(plinth, shaft, band, cap);

        if (mossMat && fernMat) {
          // Natural asymmetric coastal moss patches & tucked fern sprigs hugging one weathered rim edge
          const edgeAng = hash01(seed * 13 + 5) * Math.PI * 2;
          for (let m = 0; m < 5; m++) {
            const ms = seed + m * 31;
            const spread = (hash01(ms + 3) - 0.5) * 1.15;
            const a = edgeAng + spread;
            const radDist = r * (0.52 + hash01(ms + 7) * 0.36);
            const sz = r * (0.09 + hash01(ms + 11) * 0.11);
            const patch = new T.Mesh(new T.SphereGeometry(sz, 8, 6), m % 2 === 0 ? mossMat : fernMat);
            patch.scale.set(1.25 + hash01(ms + 17) * 0.5, 0.32 + hash01(ms + 19) * 0.18, 0.85 + hash01(ms + 23) * 0.4);
            patch.position.set(Math.cos(a) * radDist, 2.52 + sz * 0.12, Math.sin(a) * radDist);
            patch.rotation.y = a + hash01(ms + 29) * 1.2;
            pg.add(patch);
          }
          for (let f = 0; f < 3; f++) {
            const fs = seed + 211 + f * 19;
            const fa = edgeAng + (hash01(fs) - 0.5) * 0.85;
            const fDist = r * (0.64 + hash01(fs + 5) * 0.24);
            const blade = new T.Mesh(new T.ConeGeometry(r * 0.055, r * 0.26, 5), fernMat);
            blade.scale.set(1.0, 1.0, 0.45);
            blade.position.set(Math.cos(fa) * fDist, 2.56, Math.sin(fa) * fDist);
            blade.rotation.set(0.35 + hash01(fs + 9) * 0.35, -fa, (hash01(fs + 13) - 0.5) * 0.4);
            pg.add(blade);
          }
        }
      }

      const footprintMat = new T.MeshBasicMaterial({
        color: pt.footprintCalm,
        transparent: true,
        opacity: 0.40,
        side: T.DoubleSide,
        depthWrite: false
      });
      const footprint = new T.Mesh(new T.RingGeometry(r * 0.96, r * 1.06, 32), footprintMat);
      footprint.rotation.x = -Math.PI / 2;
      footprint.position.y = 0.024;

      pg.add(footprint);
      group.add(pg);

      entries.push({
        pg,
        footprint,
        footprintMat,
        x,
        z,
        dist,
        dirX,
        dirZ,
        tiltAxis,
        rollAxis,
        collapseR: dist - 0.25,
        driftSpeed: 1.35 + hash01(idx * 29 + 7) * 0.55,
        tumbleSpeed: 1.55 + hash01(idx * 41 + 13) * 0.65,
        rollSpeed: (hash01(idx * 67 + 5) - 0.5) * 1.4,
        phase: idx * 2.13
      });
    });
  }

  sync(initialPillars);

  function update(currentRadius, sec, shrinking, shrinkRate = 0.35, minRadius = 5.5, shrinkEndSec = Infinity) {
    const safeRate = Math.max(0.05, shrinkRate);
    const postEndSec = currentRadius <= minRadius + 1e-3 && Number.isFinite(shrinkEndSec)
      ? Math.max(0, sec - shrinkEndSec)
      : 0;
    for (let i = 0; i < floatingRunes.length; i++) {
      const fr = floatingRunes[i];
      fr.mesh.position.y = fr.baseY + Math.sin(sec * 2.4 + fr.phase) * 0.14;
      fr.mesh.rotation.y = sec * 1.3 + fr.phase;
    }
    for (let i = 0; i < entries.length; i++) {
      const item = entries[i];
      const margin = currentRadius - item.collapseR;
      if (margin > 0.9 || (!shrinking && margin > 0)) {
        item.pg.visible = true;
        item.pg.position.set(item.x, 0, item.z);
        item.pg.quaternion.identity();
        item.footprint.visible = true;
        item.footprintMat.color.copy(FOOTPRINT_CALM);
        item.footprintMat.opacity = 0.40;
      } else if (margin > 0) {
        const crackU = clamp(1 - margin / 0.9, 0, 1);
        const shakeAmp = 0.012 + 0.048 * crackU * crackU;
        const jx = Math.sin(sec * 53 + item.phase * 7.1) * shakeAmp;
        const jz = Math.cos(sec * 61 + item.phase * 4.3) * shakeAmp;
        const lean = crackU * crackU * 0.16;
        item.pg.visible = true;
        item.pg.position.set(item.x + jx, -crackU * crackU * 0.045, item.z + jz);
        item.pg.quaternion.setFromAxisAngle(item.tiltAxis, lean);
        item.footprint.visible = true;
        item.footprintMat.color.copy(FOOTPRINT_CALM).lerp(FOOTPRINT_CRACK, crackU * 0.85);
        item.footprintMat.opacity = 0.48 + crackU * 0.38;
      } else {
        const fallSec = (-margin) / safeRate + postEndSec;
        if (fallSec > 2.5) {
          item.pg.visible = false;
          continue;
        }
        item.pg.visible = true;
        item.footprint.visible = false;
        const drift = fallSec * item.driftSpeed;
        const py = -0.045 - 0.5 * 14.5 * fallSec * fallSec;
        item.pg.position.set(item.x + item.dirX * drift, py, item.z + item.dirZ * drift);
        const tiltAngle = 0.16 + fallSec * item.tumbleSpeed;
        tmpQuatTilt.setFromAxisAngle(item.tiltAxis, tiltAngle);
        tmpQuatRoll.setFromAxisAngle(item.rollAxis, fallSec * item.rollSpeed);
        item.pg.quaternion.copy(tmpQuatTilt).multiply(tmpQuatRoll);
      }
    }
  }

  return {
    sync,
    update,
    dispose() {
      clearEntries();
      pillarTex.dispose();
      plinthMat.dispose();
      shaftMat.dispose();
      basaltDarkMat?.dispose();
      trimMat.dispose();
      capMat.dispose();
      mossMat?.dispose();
      fernMat?.dispose();
      crystalCyanMat?.dispose();
      crystalVioletMat?.dispose();
      lanternMat.dispose();
      obeliskTipMat?.dispose();
      rockRootMat.dispose();
    }
  };
}

// ---------------------------------------------------------------------------
// Real 3D Architectural Wide/Long Rounded-End Walls (Exact Engine Capsule)
// ---------------------------------------------------------------------------

function makeStadiumShape(halfLen, radius) {
  const shape = new T.Shape();
  if (halfLen < 1e-4) {
    shape.absarc(0, 0, radius, 0, Math.PI * 2, false);
    return shape;
  }
  shape.absarc(halfLen, 0, radius, -Math.PI / 2, Math.PI / 2, false);
  shape.absarc(-halfLen, 0, radius, Math.PI / 2, (Math.PI * 3) / 2, false);
  shape.closePath();
  return shape;
}

function makeStadiumHolePath(halfLen, radius) {
  const path = new T.Path();
  if (halfLen < 1e-4) {
    path.absarc(0, 0, radius, 0, Math.PI * 2, true);
    return path;
  }
  path.absarc(halfLen, 0, radius, Math.PI / 2, -Math.PI / 2, true);
  path.absarc(-halfLen, 0, radius, -Math.PI / 2, Math.PI / 2, true);
  path.closePath();
  return path;
}

function buildExtrudedStadium(halfLen, radius, height, bevelSize, bevelThickness, yBase) {
  const effBevelSize = Math.min(bevelSize, radius * 0.28);
  const effBevelThick = Math.min(bevelThickness, height * 0.35);
  const effR = Math.max(0.05, radius - effBevelSize);
  const effDepth = Math.max(0.02, height - 2 * effBevelThick);
  const shape = makeStadiumShape(halfLen, effR);
  const geo = new T.ExtrudeGeometry(shape, {
    depth: effDepth,
    bevelEnabled: effBevelSize > 0 && effBevelThick > 0,
    bevelSize: effBevelSize,
    bevelThickness: effBevelThick,
    bevelSegments: 2,
    curveSegments: 16
  });
  // ExtrudeGeometry extrudes along +Z; rotateX(-PI/2) maps local +Z to +Y while preserving X and stadium Z symmetry
  geo.rotateX(-Math.PI / 2);
  geo.translate(0, yBase + effBevelThick, 0);
  geo.computeVertexNormals();
  return geo;
}

function buildWallRootGeometry(halfLen, radius, depth = 1.6, seed = 1) {
  // Craggy tapered bedrock root directly beneath the stadium wall (y = 0 down to -depth)
  const arcSteps = 7;
  const basePts = [];
  for (let i = 0; i <= arcSteps; i++) {
    const a = -Math.PI / 2 + (i / arcSteps) * Math.PI;
    basePts.push([halfLen + Math.cos(a) * radius, Math.sin(a) * radius]);
  }
  for (let i = 0; i <= arcSteps; i++) {
    const a = Math.PI / 2 + (i / arcSteps) * Math.PI;
    basePts.push([-halfLen + Math.cos(a) * radius, Math.sin(a) * radius]);
  }
  const count = basePts.length;

  function makeRing(y, scaleX, scaleZ, jitterAmp, rSeed) {
    const pts = [];
    for (let i = 0; i < count; i++) {
      const [bx, bz] = basePts[i];
      const jx = jitterAmp ? (hash01(rSeed + i * 19) - 0.5) * jitterAmp : 0;
      const jz = jitterAmp ? (hash01(rSeed + i * 31) - 0.5) * jitterAmp : 0;
      const jy = jitterAmp ? (hash01(rSeed + i * 47) - 0.5) * jitterAmp * 0.55 : 0;
      pts.push([bx * scaleX + jx, y + jy, bz * scaleZ + jz]);
    }
    return pts;
  }

  const topRing = makeRing(0, 0.96, 0.94, 0, seed * 3);
  const midRing = makeRing(-depth * 0.48, 0.84, 0.70, 0.16, seed * 11);
  const botRing = makeRing(-depth, 0.58, 0.28, 0.14, seed * 23);
  const botCenter = [0, -depth - 0.14, 0];

  const positions = [];
  function pushTri(a, b, c) {
    positions.push(a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
  }
  function pushStrip(upper, lower) {
    for (let i = 0; i < count; i++) {
      const j = (i + 1) % count;
      // Outward normal for CCW perimeter in (X, Z) as angle increases from -PI/2 -> +PI/2 -> +3PI/2
      pushTri(upper[i], upper[j], lower[i]);
      pushTri(upper[j], lower[j], lower[i]);
    }
  }
  pushStrip(topRing, midRing);
  pushStrip(midRing, botRing);
  for (let i = 0; i < count; i++) {
    const j = (i + 1) % count;
    pushTri(botCenter, botRing[i], botRing[j]);
  }

  const geo = new T.BufferGeometry();
  geo.setAttribute('position', new T.Float32BufferAttribute(positions, 3));
  geo.computeVertexNormals();
  return geo;
}

function buildWallFootprintGeometry(halfLen, innerR, outerR) {
  const outer = makeStadiumShape(halfLen, outerR);
  outer.holes.push(makeStadiumHolePath(halfLen, Math.max(0.05, innerR)));
  const geo = new T.ShapeGeometry(outer, 16);
  geo.rotateX(-Math.PI / 2);
  return geo;
}

function makeWallsManager(scene, initialWalls = [], wallCollapseTicks = [], theme = THEMES.emerald_coast, tickHz = 20) {
  const group = new T.Group();
  scene.add(group);

  const wt = theme.wall;
  const style = wt.style || 'coastal_ruin';
  const wallTex = buildWallTexture(theme);
  const propMats = makePropMats(theme.toon?.env);
  wallTex.repeat.set(0.36, 0.36);

  const plinthMat = litMat({
    color: wt.plinth,
    roughness: clamp(wt.roughness + 0.08, 0.2, 0.98),
    metalness: wt.metalness,
    flatShading: true
  });
  const plainBody = style === 'basalt' || style === 'toon';
  const bodyMat = litMat({
    color: plainBody ? wt.body : 0xffffff,
    map: plainBody ? null : wallTex,
    roughness: wt.roughness,
    metalness: wt.metalness,
    flatShading: style === 'basalt'
  });
  const basaltAltMat = style === 'basalt'
    ? litMat({ color: wt.plinth, roughness: 0.80, metalness: 0.18, flatShading: true })
    : null;
  const strataMat = wt.strataBand
    ? litMat({ color: wt.strataBand, roughness: 0.90, metalness: 0.04, flatShading: true })
    : null;
  const trimMat = litMat({
    color: wt.trim,
    emissive: wt.trimEmissive ?? 0x000000,
    emissiveIntensity: wt.trimEmissiveIntensity ?? 0,
    roughness: Math.max(0.22, wt.roughness - 0.22),
    metalness: Math.min(0.88, wt.metalness + 0.30),
    flatShading: true
  });
  const capMat = litMat({
    color: wt.cap,
    roughness: Math.max(0.24, wt.roughness - 0.08),
    metalness: wt.metalness,
    flatShading: true
  });
  const mossMat = wt.moss
    ? litMat({ color: wt.moss, roughness: 0.92 })
    : null;
  const fernMat = wt.moss
    ? litMat({ color: 0x4f8446, roughness: 0.88 })
    : null;
  const lanternMat = litMat({
    color: wt.lanternColor ?? 0xfff0a6,
    emissive: wt.lanternEmissive ?? 0xf59e0b,
    emissiveIntensity: 1.50,
    roughness: 0.20
  });
  const crystalCyanMat = style === 'ice_crystal'
    ? litMat({
        color: wt.body,
        emissive: 0x16a3c7,
        emissiveIntensity: 0.48,
        roughness: 0.16,
        metalness: 0.12,
        transparent: true,
        opacity: 0.84,
        flatShading: true
      })
    : null;
  const crystalVioletMat = style === 'ice_crystal'
    ? litMat({
        color: wt.violetCrystal ?? 0xa596f6,
        emissive: 0x6d4aff,
        emissiveIntensity: 0.40,
        roughness: 0.18,
        metalness: 0.14,
        transparent: true,
        opacity: 0.80,
        flatShading: true
      })
    : null;
  const rockRootMat = litMat({
    color: wt.rockRoot,
    roughness: 0.95,
    metalness: 0.04,
    flatShading: true
  });

  const FOOTPRINT_CALM = new T.Color(wt.footprintCalm);
  const FOOTPRINT_CRACK = new T.Color(wt.footprintCrack);
  const tmpQuatTilt = new T.Quaternion();
  const tmpQuatRoll = new T.Quaternion();
  const floatingRunes = [];

  const entries = (Array.isArray(initialWalls) ? initialWalls : []).map((w, idx) => {
    const r = Math.max(0.2, Number(w.r ?? 0.8));
    const dx = Number(w.x2 ?? 0) - Number(w.x1 ?? 0);
    const dz = Number(w.y2 ?? 0) - Number(w.y1 ?? 0);
    const segLen = Math.hypot(dx, dz);
    const halfL = segLen * 0.5;
    const midX = 0.5 * (Number(w.x1 ?? 0) + Number(w.x2 ?? 0));
    const midZ = 0.5 * (Number(w.y1 ?? 0) + Number(w.y2 ?? 0));
    const yaw = segLen > 1e-6 ? -Math.atan2(dz, dx) : 0;

    const midDist = Math.hypot(midX, midZ);
    const dirX = midDist > 1e-4 ? midX / midDist : 1;
    const dirZ = midDist > 1e-4 ? midZ / midDist : 0;
    const tiltAxis = new T.Vector3(dirZ, 0, -dirX).normalize();
    const rollAxis = new T.Vector3(dirX, 0, dirZ).normalize();
    const seed = idx * 149 + 31;

    const wg = new T.Group();
    wg.position.set(midX, 0, midZ);

    const oriented = new T.Group();
    oriented.rotation.y = yaw;
    wg.add(oriented);

    const rootRock = new T.Mesh(buildWallRootGeometry(halfL, r, 1.4, idx * 97 + 13), rockRootMat);
    rootRock.castShadow = true;
    rootRock.receiveShadow = true;
    oriented.add(rootRock);

    if (style === 'toon') {
      // Natural barriers on exactly the capsule footprint: a stone or basalt wall, an ice ridge, or
      // a rock breakwater topped with boulders.
      const wshape = theme.toon?.wall?.shape || 'stone';
      const wallKind = CURRENT_OBSTACLE_KINDS.walls[idx] || '';
      const parts = [];
      if (wallKind) {
        oriented.add(buildWallProp(wallKind, halfL, r, seed, theme.toon?.env, propMats));
      } else if (wshape === 'breakwater') {
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r, 1.0, 0.12, 0.12, 0.0), bodyMat));
        const n = Math.max(2, Math.round((halfL * 2) / 0.9));
        for (let k = 0; k <= n; k++) {
          const lx = -halfL + (2 * halfL * k) / n;
          const b = new T.Mesh(new T.DodecahedronGeometry(r * (0.75 + 0.25 * hash01(seed + k)), 0), k % 2 ? capMat : bodyMat);
          b.position.set(lx, 1.0 + r * 0.35, (hash01(seed + k * 3) - 0.5) * r * 0.5);
          b.rotation.set(hash01(seed + k) * 3, hash01(seed + k * 5) * 3, 0);
          parts.push(b);
        }
      } else if (wshape === 'ice') {
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r, 1.35, 0.14, 0.14, 0.0), bodyMat));
        parts.push(new T.Mesh(buildExtrudedStadium(halfL * 0.9, r * 0.7, 0.35, 0.1, 0.1, 1.35), capMat));
      } else if (wshape === 'basalt') {
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r * 1.03, 0.2, 0.02, 0.02, 0.0), trimMat));
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r, 1.5, 0.06, 0.06, 0.12), bodyMat));
        parts.push(new T.Mesh(buildExtrudedStadium(halfL * 0.85, r * 0.8, 0.3, 0.05, 0.05, 1.62), capMat));
      } else {
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r, 1.3, 0.1, 0.1, 0.0), bodyMat));
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r * 1.04, 0.22, 0.05, 0.05, 1.3), capMat));
        parts.push(new T.Mesh(buildExtrudedStadium(halfL, r * 1.02, 0.14, 0.02, 0.02, 0.45), trimMat));
      }
      for (const m of parts) {
        m.castShadow = true;
        m.receiveShadow = true;
        oriented.add(m);
      }
    } else if (style === 'basalt') {
      // Clustered dark hexagonal basalt pillar barricade (varied heights, chamfered hex prisms — NO brick boxes!)
      const glowBase = new T.Mesh(buildExtrudedStadium(halfL, r * 0.86, 0.24, 0.02, 0.02, 0.02), trimMat);
      oriented.add(glowBase);

      const totalSpan = segLen + r * 1.15;
      const colStep = Math.max(0.42, r * 0.72);
      const count = clamp(Math.round(totalSpan / colStep) + 1, 3, 13);
      for (let c = 0; c < count; c++) {
        const u = count === 1 ? 0 : (c / (count - 1)) * 2 - 1;
        const cx = u * (halfL + r * 0.24);
        const archBoost = 1.0 - Math.abs(u) * 0.30;
        const hMain = (1.55 + hash01(seed + c * 29) * 0.95) * archBoost;
        const rMain = r * (0.64 + hash01(seed + c * 17) * 0.20);
        const mainHex = new T.Mesh(buildChamferedHexGeo(rMain, hMain, 0.055), c % 2 === 0 ? bodyMat : basaltAltMat);
        mainHex.position.set(cx, 0, (hash01(seed + c * 43) - 0.5) * r * 0.16);
        mainHex.rotation.y = hash01(seed + c * 11) * Math.PI;
        mainHex.castShadow = true;
        mainHex.receiveShadow = true;
        oriented.add(mainHex);

        // Lower flanking stepped hex buttress columns along sides
        for (const sgn of [-1, 1]) {
          if (hash01(seed + c * 59 + sgn * 7) < 0.28) continue;
          const hSub = 0.65 + hash01(seed + c * 71 + sgn * 13) * 0.95;
          const rSub = r * (0.42 + hash01(seed + c * 83 + sgn * 19) * 0.14);
          const subHex = new T.Mesh(buildChamferedHexGeo(rSub, hSub, 0.045), (c + (sgn > 0 ? 1 : 0)) % 2 === 0 ? basaltAltMat : capMat);
          subHex.position.set(cx + (hash01(seed + c * 97 + sgn) - 0.5) * 0.18, 0, sgn * r * 0.44);
          subHex.rotation.y = hash01(seed + c * 101 + sgn) * Math.PI;
          subHex.castShadow = true;
          subHex.receiveShadow = true;
          oriented.add(subHex);
        }
      }
    } else if (style === 'ice_crystal') {
      // Sculpted translucent cyan-violet faceted ice crystal cluster ridge
      const plinth = new T.Mesh(buildExtrudedStadium(halfL, r + 0.05, 0.34, 0.04, 0.04, 0), plinthMat);
      plinth.castShadow = true;
      plinth.receiveShadow = true;
      oriented.add(plinth);

      const coreGlow = new T.Mesh(buildExtrudedStadium(halfL, r * 0.55, 0.52, 0.04, 0.04, 0.18), trimMat);
      oriented.add(coreGlow);

      const shardCount = clamp(Math.round((segLen + r) / 0.55) + 2, 4, 14);
      for (let c = 0; c < shardCount; c++) {
        const u = shardCount === 1 ? 0 : (c / (shardCount - 1)) * 2 - 1;
        const cx = u * (halfL + r * 0.30);
        const arch = 1.0 - Math.abs(u) * 0.34;
        const shH = (1.65 + hash01(seed + c * 31) * 1.15) * arch;
        const shR = r * (0.46 + hash01(seed + c * 19) * 0.24);
        const shard = new T.Mesh(buildCrystalShardGeo(shR, shH), c % 3 === 0 ? crystalVioletMat : crystalCyanMat);
        shard.position.set(cx, 0.18, (c % 2 === 0 ? 1 : -1) * r * 0.20);
        shard.rotation.set(
          (hash01(seed + c * 47) - 0.5) * 0.28,
          hash01(seed + c * 53) * Math.PI,
          (hash01(seed + c * 61) - 0.5) * 0.24
        );
        shard.castShadow = true;
        oriented.add(shard);
      }
    } else {
      // Sculpted architectural walls: coastal_ruin / jade_screen / sandstone_ruin / astral_monolith
      const wallH = style === 'jade_screen' ? 2.15 : 2.25;
      const plinth = new T.Mesh(buildExtrudedStadium(halfL, r + 0.08, 0.28, 0.03, 0.03, 0), plinthMat);
      plinth.castShadow = true;
      plinth.receiveShadow = true;

      const body = new T.Mesh(buildExtrudedStadium(halfL, r, wallH, 0.04, 0.04, 0.22), bodyMat);
      body.castShadow = true;
      body.receiveShadow = true;

      const trim = new T.Mesh(buildExtrudedStadium(halfL, r + 0.045, 0.18, 0.02, 0.02, wallH * 0.58), trimMat);
      trim.castShadow = true;
      trim.receiveShadow = true;

      const cap = new T.Mesh(buildExtrudedStadium(halfL, r + 0.11, 0.22, 0.04, 0.04, wallH + 0.18), capMat);
      cap.castShadow = true;
      cap.receiveShadow = true;

      oriented.add(plinth, body, trim, cap);

      if (style === 'jade_screen') {
        // Curved slate temple hip-roof eave + warm glowing miniature stone lanterns perched on top
        const eave = new T.Mesh(buildExtrudedStadium(halfL + 0.10, r + 0.20, 0.15, 0.04, 0.04, wallH + 0.34), capMat);
        eave.castShadow = true;
        const ridge = new T.Mesh(buildExtrudedStadium(halfL + 0.04, r * 0.46, 0.18, 0.03, 0.03, wallH + 0.46), capMat);
        ridge.castShadow = true;
        oriented.add(eave, ridge);
        for (const sgn of [-1, 1]) {
          addMiniatureStoneLantern(oriented, sgn * (halfL + r * 0.25), wallH + 0.50, 0, 0.85, capMat, lanternMat);
        }
        if (segLen > 3.2) {
          addMiniatureStoneLantern(oriented, 0, wallH + 0.62, 0, 0.92, capMat, lanternMat);
        }
      } else if (style === 'coastal_ruin') {
        // Terracotta upper frieze + sculpted weathered coping stones + coastal moss cushions
        const frieze = new T.Mesh(buildExtrudedStadium(halfL, r + 0.06, 0.16, 0.02, 0.02, wallH + 0.02), trimMat);
        oriented.add(frieze);
        const copingCount = clamp(Math.round(segLen / 1.1) + 1, 2, 6);
        for (let m = 0; m < copingCount; m++) {
          const u = copingCount === 1 ? 0 : (m / (copingCount - 1)) * 2 - 1;
          const mx = u * Math.max(0, halfL - 0.12);
          const hVar = 0.18 + hash01(seed + m * 23) * 0.18;
          const stone = new T.Mesh(new T.BoxGeometry(0.56, hVar, r * 1.15), capMat);
          stone.position.set(mx, wallH + 0.40 + hVar * 0.5, 0);
          stone.castShadow = true;
          oriented.add(stone);
        }
        if (mossMat && fernMat) {
          // Subtle organic coastal moss cushions & tiny fern sprigs tucked naturally along weathered wall coping edges
          const clusterCount = clamp(Math.round(segLen * 1.1) + 2, 3, 7);
          for (let m = 0; m < clusterCount; m++) {
            const ms = seed + m * 37;
            const mx = (hash01(ms + 5) * 2 - 1) * Math.max(0.15, halfL * 0.90);
            const side = hash01(ms + 11) > 0.5 ? 1 : -1;
            const mz = side * r * (0.48 + hash01(ms + 13) * 0.34);
            const baseR = 0.08 + hash01(ms + 17) * 0.08;
            const mainPatch = new T.Mesh(new T.SphereGeometry(baseR, 8, 6), m % 2 === 0 ? mossMat : fernMat);
            mainPatch.scale.set(1.35 + hash01(ms + 19) * 0.65, 0.30 + hash01(ms + 23) * 0.18, 0.85 + hash01(ms + 29) * 0.45);
            mainPatch.position.set(mx, wallH + 0.40 + baseR * 0.14, mz);
            mainPatch.rotation.y = hash01(ms + 31) * Math.PI;
            oriented.add(mainPatch);

            // Companion small satellite moss puff & tucked fern frond for organic irregularity
            const subR = baseR * (0.55 + hash01(ms + 41) * 0.32);
            const subPatch = new T.Mesh(new T.SphereGeometry(subR, 7, 5), m % 2 === 0 ? fernMat : mossMat);
            subPatch.scale.set(1.15, 0.34, 0.9);
            subPatch.position.set(mx + (hash01(ms + 43) - 0.5) * 0.24, wallH + 0.40 + subR * 0.12, mz - side * 0.08);
            oriented.add(subPatch);

            if (hash01(ms + 53) > 0.45) {
              const sprig = new T.Mesh(new T.ConeGeometry(0.045, 0.20, 5), fernMat);
              sprig.scale.set(1.0, 1.0, 0.45);
              sprig.position.set(mx + (hash01(ms + 59) - 0.5) * 0.12, wallH + 0.44, mz + side * 0.04);
              sprig.rotation.set(side * (0.35 + hash01(ms + 61) * 0.3), hash01(ms + 67) * Math.PI, (hash01(ms + 71) - 0.5) * 0.35);
              oriented.add(sprig);
            }
          }
        }
      } else if (style === 'sandstone_ruin') {
        // Stepped weathered sandstone strata ledges + relief coping blocks
        if (strataMat) {
          const sLow = new T.Mesh(buildExtrudedStadium(halfL, r + 0.05, 0.30, 0.03, 0.03, 0.66), strataMat);
          const sHi = new T.Mesh(buildExtrudedStadium(halfL, r + 0.04, 0.24, 0.03, 0.03, 1.68), strataMat);
          oriented.add(sLow, sHi);
        }
        const topTier = new T.Mesh(buildExtrudedStadium(Math.max(0.1, halfL * 0.78), r * 0.72, 0.26, 0.03, 0.03, wallH + 0.38), capMat);
        topTier.castShadow = true;
        oriented.add(topTier);
        for (const sgn of [-1, 1]) {
          const fin = new T.Mesh(new T.CylinderGeometry(0.04, 0.22, 0.36, 4), trimMat);
          fin.position.set(sgn * (halfL + r * 0.25), wallH + 0.56, 0);
          fin.rotation.y = Math.PI / 4;
          oriented.add(fin);
        }
      } else if (style === 'astral_monolith') {
        // Brushed-brass monolith rail crown + gently levitating glowing crystal runes
        const crown = new T.Mesh(buildExtrudedStadium(halfL, r * 0.76, 0.16, 0.03, 0.03, wallH + 0.38), trimMat);
        crown.castShadow = true;
        oriented.add(crown);
        const runeXs = segLen > 2.6 ? [-halfL * 0.65, 0, halfL * 0.65] : [0];
        runeXs.forEach((rx, ri) => {
          const rune = new T.Mesh(new T.OctahedronGeometry(0.24, 0), lanternMat);
          const by = wallH + 0.92;
          rune.position.set(rx, by, 0);
          oriented.add(rune);
          floatingRunes.push({ mesh: rune, baseY: by, phase: seed * 0.11 + ri * 1.4 });
        });
      }
    }

    const footprintMat = new T.MeshBasicMaterial({
      color: wt.footprintCalm,
      transparent: true,
      opacity: 0.42,
      side: T.DoubleSide,
      depthWrite: false
    });
    const footprint = new T.Mesh(buildWallFootprintGeometry(halfL, r + 0.03, r + 0.14), footprintMat);
    footprint.position.y = 0.024;
    oriented.add(footprint);

    group.add(wg);

    const collapseTick = Number.isFinite(wallCollapseTicks[idx]) ? wallCollapseTicks[idx] : -1;
    return {
      wg,
      footprint,
      footprintMat,
      midX,
      midZ,
      midDist,
      dirX,
      dirZ,
      tiltAxis,
      rollAxis,
      collapseR: midDist - 0.25,
      collapseTick,
      driftSpeed: 1.45 + hash01(idx * 37 + 11) * 0.65,
      tumbleSpeed: 1.35 + hash01(idx * 53 + 17) * 0.55,
      rollSpeed: (hash01(idx * 79 + 5) - 0.5) * 1.1,
      phase: idx * 1.87
    };
  });

  function update(currentRadius, sec, shrinking, sampleTick = 0, shrinkRate = 0.35, minRadius = 2.8, shrinkEndSec = Infinity) {
    const safeRate = Math.max(0.05, shrinkRate);
    const postEndSec = currentRadius <= minRadius + 1e-3 && Number.isFinite(shrinkEndSec)
      ? Math.max(0, sec - shrinkEndSec)
      : 0;

    for (let i = 0; i < floatingRunes.length; i++) {
      const fr = floatingRunes[i];
      fr.mesh.position.y = fr.baseY + Math.sin(sec * 2.3 + fr.phase) * 0.13;
      fr.mesh.rotation.y = sec * 1.2 + fr.phase;
    }

    for (let i = 0; i < entries.length; i++) {
      const item = entries[i];
      const margin = currentRadius - item.collapseR;
      const collapsedByTick = item.collapseTick >= 0 && sampleTick >= item.collapseTick;
      const collapsedByRadius = item.collapseTick < 0 && margin <= 0;

      if (collapsedByTick || collapsedByRadius) {
        const fallSec = collapsedByTick
          ? Math.max(0, (sampleTick - item.collapseTick) / tickHz)
          : ((-margin) / safeRate + postEndSec);
        if (fallSec > 1.55) {
          item.wg.visible = false;
          continue;
        }
        item.wg.visible = true;
        item.footprint.visible = false;
        const drift = fallSec * item.driftSpeed;
        const py = -0.05 - 0.5 * 20.5 * fallSec * fallSec;
        item.wg.position.set(item.midX + item.dirX * drift, py, item.midZ + item.dirZ * drift);
        const tiltAngle = 0.14 + fallSec * item.tumbleSpeed;
        tmpQuatTilt.setFromAxisAngle(item.tiltAxis, tiltAngle);
        tmpQuatRoll.setFromAxisAngle(item.rollAxis, fallSec * item.rollSpeed);
        item.wg.quaternion.copy(tmpQuatTilt).multiply(tmpQuatRoll);
      } else if (shrinking && margin < 0.9) {
        const crackU = clamp(1 - Math.max(0, margin) / 0.9, 0, 1);
        const shakeAmp = 0.014 + 0.052 * crackU * crackU;
        const jx = Math.sin(sec * 51 + item.phase * 7.3) * shakeAmp;
        const jz = Math.cos(sec * 59 + item.phase * 4.7) * shakeAmp;
        const lean = crackU * crackU * 0.14;
        item.wg.visible = true;
        item.wg.position.set(item.midX + jx, -crackU * crackU * 0.05, item.midZ + jz);
        item.wg.quaternion.setFromAxisAngle(item.tiltAxis, lean);
        item.footprint.visible = true;
        item.footprintMat.color.copy(FOOTPRINT_CALM).lerp(FOOTPRINT_CRACK, crackU * 0.88);
        item.footprintMat.opacity = 0.50 + crackU * 0.40;
      } else {
        item.wg.visible = true;
        item.wg.position.set(item.midX, 0, item.midZ);
        item.wg.quaternion.identity();
        item.footprint.visible = true;
        item.footprintMat.color.copy(FOOTPRINT_CALM);
        item.footprintMat.opacity = 0.42;
      }
    }
  }

  return {
    update,
    dispose() {
      const geos = new Set();
      for (const item of entries) {
        item.wg.traverse((o) => {
          if (o.isMesh && o.geometry) geos.add(o.geometry);
        });
        item.footprintMat.dispose();
        group.remove(item.wg);
      }
      geos.forEach((g) => g.dispose());
      wallTex.dispose();
      plinthMat.dispose();
      bodyMat.dispose();
      basaltAltMat?.dispose();
      strataMat?.dispose();
      trimMat.dispose();
      capMat.dispose();
      mossMat?.dispose();
      fernMat?.dispose();
      lanternMat.dispose();
      crystalCyanMat?.dispose();
      crystalVioletMat?.dispose();
      rockRootMat.dispose();
    }
  };
}

// ---------------------------------------------------------------------------
// Actors, Segmented Chains, Spiked Iron Balls & Speed Trails
// ---------------------------------------------------------------------------

function makeSpikedBallMesh(ballRadius) {
  const group = new T.Group();
  const coreMat = new T.MeshStandardMaterial({
    color: 0x475569,
    emissive: 0x0f172a,
    emissiveIntensity: 0.2,
    roughness: 0.35,
    metalness: 0.72
  });
  const spikeMat = new T.MeshStandardMaterial({
    color: 0xdbeafe,
    emissive: 0x1e293b,
    emissiveIntensity: 0.15,
    roughness: 0.28,
    metalness: 0.85
  });

  const coreR = ballRadius * 0.82;
  const coreGeo = new T.IcosahedronGeometry(coreR, 2);
  const core = new T.Mesh(coreGeo, coreMat);
  core.castShadow = true;
  core.receiveShadow = true;
  group.add(core);

  // Distribute 14 metallic spikes symmetrically
  const spikeGeo = new T.ConeGeometry(ballRadius * 0.17, ballRadius * 0.44, 6);
  spikeGeo.translate(0, ballRadius * 0.22, 0);
  const dirs = [
    [1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1],
    [1, 1, 1], [-1, 1, 1], [1, -1, 1], [-1, -1, 1],
    [1, 1, -1], [-1, 1, -1], [1, -1, -1], [-1, -1, -1]
  ];
  const up = new T.Vector3(0, 1, 0);
  for (const [dx, dy, dz] of dirs) {
    const v = new T.Vector3(dx, dy, dz).normalize();
    const spike = new T.Mesh(spikeGeo, spikeMat);
    spike.position.copy(v).multiplyScalar(coreR * 0.92);
    spike.quaternion.setFromUnitVectors(up, v);
    spike.castShadow = true;
    group.add(spike);
  }

  return { group, coreGeo, spikeGeo, coreMat, spikeMat };
}

const BALL_STEEL_LO = new T.Color(0x475569);
const BALL_STEEL_HI = new T.Color(0x92623a);
const BALL_AMBER_HI = new T.Color(0xf59e0b);
const BALL_RED_HI = new T.Color(0xef4444);
const BALL_VIOLET_HI = new T.Color(0xf5e8ff);

const BALL_EMISSIVE_LO = new T.Color(0x0f172a);
const BALL_EMISSIVE_BRONZE = new T.Color(0x78350f);
const BALL_EMISSIVE_AMBER = new T.Color(0xf97316);
const BALL_EMISSIVE_RED = new T.Color(0xff1e2d);
const BALL_EMISSIVE_VIOLET = new T.Color(0xd8b4fe);
const TRAIL_HOT_WHITE = new T.Color(0xf5e8ff);

function ballColorForSpeed(speed, outColor, outEmissive) {
  // Continuous ramp tuned up to 28+ m/s:
  // 0..8 steel -> 8..16 amber -> 16..23 fiery red -> 23..30+ blazing violet-white
  if (speed < 8) {
    const u = clamp(speed / 8, 0, 1);
    outColor.copy(BALL_STEEL_LO).lerp(BALL_STEEL_HI, u);
    outEmissive.copy(BALL_EMISSIVE_LO).lerp(BALL_EMISSIVE_BRONZE, u);
    return 0.15 + u * 0.27;
  }
  if (speed < 16) {
    const u = clamp((speed - 8) / 8, 0, 1);
    outColor.copy(BALL_STEEL_HI).lerp(BALL_AMBER_HI, u);
    outEmissive.copy(BALL_EMISSIVE_BRONZE).lerp(BALL_EMISSIVE_AMBER, u);
    return 0.42 + u * 0.48;
  }
  if (speed < 23) {
    const u = clamp((speed - 16) / 7, 0, 1);
    outColor.copy(BALL_AMBER_HI).lerp(BALL_RED_HI, u);
    outEmissive.copy(BALL_EMISSIVE_AMBER).lerp(BALL_EMISSIVE_RED, u);
    return 0.90 + u * 0.55;
  }
  const uColor = clamp((speed - 23) / 7, 0, 1);
  const uInt = clamp((speed - 23) / 8, 0, 1);
  outColor.copy(BALL_RED_HI).lerp(BALL_VIOLET_HI, uColor);
  outEmissive.copy(BALL_EMISSIVE_RED).lerp(BALL_EMISSIVE_VIOLET, uColor);
  return 1.45 + uInt * 0.75;
}

function makeNameTag(labelsEl, teamColor, name) {
  const el = document.createElement('div');
  el.className = 'actor';
  el.hidden = true;
  el.style.setProperty('--team', teamColor.fill);

  const label = document.createElement('span');
  label.className = 'actor-name';
  label.textContent = name;

  const badge = document.createElement('span');
  badge.className = 'actor-state';
  badge.hidden = true;

  const hpWrap = document.createElement('i');
  hpWrap.className = 'actor-hp';
  const hpFill = document.createElement('b');
  hpWrap.append(hpFill);

  const stamina = document.createElement('i');
  stamina.className = 'actor-hp actor-stamina';
  const staminaFill = document.createElement('b');
  stamina.append(staminaFill);
  el.append(label, badge, hpWrap, stamina);
  labelsEl.append(el);

  const point = new T.Vector3();
  return {
    el,
    project(camera, viewport, worldPos, yOffset, hpRatio, staminaRatio, down, stateTag) {
      point.copy(worldPos);
      point.y += yOffset;
      point.project(camera);
      const offscreen = Math.abs(point.x) > 1.06 || Math.abs(point.y) > 1.06 || point.z > 1 || point.z < -1;
      el.hidden = offscreen;
      if (offscreen) return;

      const sx = (point.x * 0.5 + 0.5) * viewport.w;
      const sy = (0.5 - point.y * 0.5) * viewport.h;
      el.style.left = `${sx}px`;
      el.style.top = `${sy}px`;

      hpFill.style.width = `${clamp(hpRatio, 0, 1) * 100}%`;
      hpFill.style.background = hpRatio > 0.5 ? '#86efac' : (hpRatio > 0.25 ? '#fde047' : '#f87171');
      staminaFill.style.width = `${clamp(staminaRatio, 0, 1) * 100}%`;
      el.dataset.down = down ? 'true' : 'false';

      if (stateTag && !down) {
        badge.hidden = false;
        badge.dataset.kind = stateTag.kind;
        badge.textContent = stateTag.text;
      } else {
        badge.hidden = true;
      }
    }
  };
}

function buildContactShadowTexture() {
  const size = 128;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const cx = size * 0.5;
  const g = ctx.createRadialGradient(cx, cx, size * 0.06, cx, cx, size * 0.48);
  g.addColorStop(0.0, 'rgba(10, 15, 28, 0.62)');
  g.addColorStop(0.55, 'rgba(10, 15, 28, 0.30)');
  g.addColorStop(1.0, 'rgba(10, 15, 28, 0.0)');
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, size, size);
  const tex = new T.CanvasTexture(canvas);
  tex.minFilter = T.LinearMipmapLinearFilter;
  tex.magFilter = T.LinearFilter;
  return tex;
}

function buildDirectionChevronGeometry() {
  const shape = new T.Shape();
  // Points toward +Y in shape space; after rotateX(-PI/2), (x, y) -> (x, 0, -y), so point to -Y to aim along +Z forward!
  shape.moveTo(0, -1.16);
  shape.lineTo(0.24, -0.84);
  shape.lineTo(0.11, -0.84);
  shape.lineTo(0, -0.96);
  shape.lineTo(-0.11, -0.84);
  shape.lineTo(-0.24, -0.84);
  shape.closePath();
  const geo = new T.ShapeGeometry(shape);
  geo.rotateX(-Math.PI / 2);
  return geo;
}

async function makeActorsSystem(scene, labelsEl, replay) {
  const contactShadowTex = buildContactShadowTexture();
  const linkGeo = new T.TorusGeometry(0.11, 0.034, 6, 12);
  const trailGeo = new T.IcosahedronGeometry(replay.ballRadius * 0.72, 1);
  const puffGeo = new T.IcosahedronGeometry(0.16, 0);
  const ringGeo = new T.RingGeometry(0.88, 1.08, 40);
  const teamRingGeo = new T.RingGeometry(0.62, 0.80, 40);
  const teamHaloGeo = new T.RingGeometry(0.56, 0.86, 40);
  const chevronGeo = buildDirectionChevronGeometry();
  const shadowGeo = new T.CircleGeometry(0.95, 32);
  const craterPitGeo = new T.CircleGeometry(replay.ballRadius * 1.12, 24);
  const craterGlowGeo = new T.RingGeometry(replay.ballRadius * 0.96, replay.ballRadius * 1.44, 28);
  const crackFinGeo = new T.BoxGeometry(0.1, 0.03, replay.ballRadius * 0.68);
  const pillarSurfaceRingGeo = new T.RingGeometry(replay.ballRadius * 0.76, replay.ballRadius * 1.18, 24);
  const pillarHaloGeo = new T.RingGeometry(replay.ballRadius * 0.88, replay.ballRadius * 1.24, 24);
  const extractTrackGeo = new T.RingGeometry(replay.ballRadius * 1.32, replay.ballRadius * 1.72, 48);
  const extractArcGeo = new T.RingGeometry(replay.ballRadius * 1.34, replay.ballRadius * 1.70, 48);
  const grappleAnchorGeo = new T.RingGeometry(replay.ballRadius * 1.12, replay.ballRadius * 1.42, 32);

  const tmpVecA = new T.Vector3();
  const tmpVecB = new T.Vector3();
  const tmpHandPos = new T.Vector3();
  const tmpDir = new T.Vector3();
  const tmpPerp = new T.Vector3();
  const tmpUp = new T.Vector3(0, 1, 0);
  const tmpChainPts = Array.from({ length: 12 }, () => new T.Vector3());
  const tmpCumLen = new Float64Array(12);
  const tmpColor = new T.Color();
  const tmpEmissive = new T.Color();
  const tmpLinkColor = new T.Color();
  const tmpLinkEmissive = new T.Color();

  const CHAIN_BASE_COLOR = new T.Color(0x94a3b8);
  const CHAIN_BASE_EMISSIVE = new T.Color(0x1e293b);
  const CHAIN_WHIP_COLOR = new T.Color(0xfbbf24);
  const CHAIN_WHIP_EMISSIVE = new T.Color(0xf59e0b);
  // Braced recall (stance > 0.5): crisp cyan-gold recall glow
  const RECALL_BASE_COLOR = new T.Color(0x38bdf8);
  const RECALL_PULSE_COLOR = new T.Color(0xfef08a);
  const RECALL_EMISSIVE_BASE = new T.Color(0x0284c7);
  const RECALL_EMISSIVE_PULSE = new T.Color(0xfbbf24);
  // Slingshot pull (stance <= 0.5): energetic electric-cyan/orange slingshot pull glow
  const SLING_BASE_COLOR = new T.Color(0x22d3ee);
  const SLING_PULSE_COLOR = new T.Color(0xffedd5);
  const SLING_EMISSIVE_BASE = new T.Color(0x06b6d4);
  const SLING_EMISSIVE_PULSE = new T.Color(0xf97316);
  // Extraction strain (embed !== 'air' && extract > 0): hot amber-gold strain glow
  const EXTRACT_BASE_COLOR = new T.Color(0xf59e0b);
  const EXTRACT_HOT_COLOR = new T.Color(0xfef9c3);
  const EXTRACT_EMISSIVE_BASE = new T.Color(0xd97706);
  const EXTRACT_EMISSIVE_HOT = new T.Color(0xfde047);
  // Light-stance grapple (embed !== 'air' && reel > 0.05 && extract === 0): cyan-gold tether pulse
  const GRAPPLE_BASE_COLOR = new T.Color(0x06b6d4);
  const GRAPPLE_PULSE_COLOR = new T.Color(0xfde047);
  const GRAPPLE_EMISSIVE_BASE = new T.Color(0x0891b2);
  const GRAPPLE_EMISSIVE_PULSE = new T.Color(0xfbbf24);

  const actors = replay.seats.map((seat, i) => {
    const teamColor = TEAM_PALETTE[seat.team % TEAM_PALETTE.length];
    const root = new T.Group();
    const facing = new T.Group();
    const rig = buildFallbackRig(teamColor);
    facing.add(rig.g);
    root.add(facing);

    // Soft radial contact shadow beneath fighter
    const spotMat = new T.MeshBasicMaterial({
      map: contactShadowTex,
      transparent: true,
      opacity: 0.85,
      depthWrite: false
    });
    const spot = new T.Mesh(shadowGeo, spotMat);
    spot.rotation.x = -Math.PI / 2;
    spot.position.y = 0.014;
    root.add(spot);

    // High-contrast dark outline halo + bold team-colored ground ring (y = 0.04)
    const teamHaloMat = new T.MeshBasicMaterial({
      color: 0x0b1120,
      transparent: true,
      opacity: 0.56,
      side: T.DoubleSide,
      depthWrite: false
    });
    const teamHalo = new T.Mesh(teamHaloGeo, teamHaloMat);
    teamHalo.rotation.x = -Math.PI / 2;
    teamHalo.position.y = 0.034;
    root.add(teamHalo);

    const teamRingMat = new T.MeshBasicMaterial({
      color: teamColor.hex,
      transparent: true,
      opacity: 0.96,
      side: T.DoubleSide,
      depthWrite: false
    });
    const teamRing = new T.Mesh(teamRingGeo, teamRingMat);
    teamRing.rotation.x = -Math.PI / 2;
    teamRing.position.y = 0.040;
    root.add(teamRing);

    // Crisp forward directional pointer chevron rotating with fighter facing (+Z)
    const chevronMat = new T.MeshBasicMaterial({
      color: teamColor.light,
      transparent: true,
      opacity: 0.94,
      side: T.DoubleSide,
      depthWrite: false
    });
    const dirChevron = new T.Mesh(chevronGeo, chevronMat);
    dirChevron.position.y = 0.044;
    facing.add(dirChevron);

    // Stance anchor ring (glowing cyan/gold)
    const stanceMat = new T.MeshBasicMaterial({
      color: 0x38bdf8,
      transparent: true,
      opacity: 0.92,
      side: T.DoubleSide,
      depthWrite: false
    });
    const stanceRing = new T.Mesh(ringGeo, stanceMat);
    stanceRing.rotation.x = -Math.PI / 2;
    stanceRing.position.y = 0.050;
    stanceRing.visible = false;
    root.add(stanceRing);

    // Slip warning ring (red)
    const slipMat = new T.MeshBasicMaterial({
      color: 0xff3b30,
      transparent: true,
      opacity: 0.92,
      side: T.DoubleSide,
      depthWrite: false
    });
    const slipRing = new T.Mesh(ringGeo, slipMat);
    slipRing.rotation.x = -Math.PI / 2;
    slipRing.position.y = 0.056;
    slipRing.visible = false;
    root.add(slipRing);

    scene.add(root);

    // Skid dust puffs (world space, deterministic)
    const puffs = Array.from({ length: SLIP_PUFFS }, () => {
      const mat = new T.MeshBasicMaterial({
        color: 0xf8fafc,
        transparent: true,
        opacity: 0.7,
        depthWrite: false
      });
      const m = new T.Mesh(puffGeo, mat);
      m.visible = false;
      scene.add(m);
      return { m, mat };
    });

    // Segmented chain links grouped so eliminated fighters can hide their entire chain immediately
    const chainGroup = new T.Group();
    scene.add(chainGroup);
    const links = Array.from({ length: CHAIN_LINKS }, () => {
      const mat = new T.MeshStandardMaterial({
        color: 0x94a3b8,
        emissive: 0x1e293b,
        emissiveIntensity: 0.22,
        roughness: 0.34,
        metalness: 0.82
      });
      const mesh = new T.Mesh(linkGeo, mat);
      mesh.castShadow = true;
      chainGroup.add(mesh);
      return { mesh, mat };
    });

    // Spiked iron ball + deterministic motion trail
    const ball = makeSpikedBallMesh(replay.ballRadius);
    const ballGroup = ball.group;
    scene.add(ballGroup);

    // Ground embed crater & radial stone crack decal
    const groundEmbedGroup = new T.Group();
    const craterPitMat = new T.MeshBasicMaterial({
      color: 0x1e293b,
      transparent: true,
      opacity: 0.76,
      depthWrite: false
    });
    const craterPit = new T.Mesh(craterPitGeo, craterPitMat);
    craterPit.rotation.x = -Math.PI / 2;
    craterPit.position.y = 0.028;
    const craterGlowMat = new T.MeshBasicMaterial({
      color: 0xf59e0b,
      transparent: true,
      opacity: 0.78,
      side: T.DoubleSide,
      depthWrite: false
    });
    const craterGlow = new T.Mesh(craterGlowGeo, craterGlowMat);
    craterGlow.rotation.x = -Math.PI / 2;
    craterGlow.position.y = 0.036;
    const crackFinMat = new T.MeshBasicMaterial({
      color: 0xfb923c,
      transparent: true,
      opacity: 0.72,
      depthWrite: false
    });
    groundEmbedGroup.add(craterPit, craterGlow);
    for (let k = 0; k < 8; k++) {
      const ang = (k / 8) * Math.PI * 2 + hash01(i * 59 + k * 13) * 0.28;
      const fin = new T.Mesh(crackFinGeo, crackFinMat);
      const dist = replay.ballRadius * (1.16 + hash01(i * 41 + k * 29) * 0.22);
      fin.position.set(Math.sin(ang) * dist, 0.032, Math.cos(ang) * dist);
      fin.rotation.y = ang;
      groundEmbedGroup.add(fin);
    }
    groundEmbedGroup.visible = false;
    scene.add(groundEmbedGroup);

    // Pillar embed impact crack & spark rings (surface-facing + top-down halo)
    const pillarEmbedGroup = new T.Group();
    const pillarSurfaceMat = new T.MeshBasicMaterial({
      color: 0xfbbf24,
      transparent: true,
      opacity: 0.88,
      side: T.DoubleSide,
      depthWrite: false
    });
    const pillarSurfaceRing = new T.Mesh(pillarSurfaceRingGeo, pillarSurfaceMat);
    const pillarHaloMat = new T.MeshBasicMaterial({
      color: 0xf59e0b,
      transparent: true,
      opacity: 0.76,
      side: T.DoubleSide,
      depthWrite: false
    });
    const pillarHaloRing = new T.Mesh(pillarHaloGeo, pillarHaloMat);
    pillarHaloRing.rotation.x = -Math.PI / 2;
    pillarEmbedGroup.add(pillarSurfaceRing, pillarHaloRing);
    pillarEmbedGroup.visible = false;
    scene.add(pillarEmbedGroup);

    // Radial extraction progress ring around embedded ball
    const extractGroup = new T.Group();
    const extractTrackMat = new T.MeshBasicMaterial({
      color: 0x0f172a,
      transparent: true,
      opacity: 0.56,
      side: T.DoubleSide,
      depthWrite: false
    });
    const extractTrack = new T.Mesh(extractTrackGeo, extractTrackMat);
    extractTrack.rotation.x = -Math.PI / 2;
    const extractArcMat = new T.ShaderMaterial({
      transparent: true,
      depthWrite: false,
      side: T.DoubleSide,
      uniforms: {
        uProgress: { value: 0 },
        uPulse: { value: 0 }
      },
      vertexShader: `
        varying vec2 vRingPos;
        void main() {
          vRingPos = position.xy;
          gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
        }
      `,
      fragmentShader: `
        uniform float uProgress;
        uniform float uPulse;
        varying vec2 vRingPos;
        void main() {
          float ang = atan(vRingPos.x, vRingPos.y);
          if (ang < 0.0) ang += 6.2831853;
          float frac = ang / 6.2831853;
          if (frac > uProgress) discard;
          vec3 colA = vec3(0.976, 0.451, 0.086);
          vec3 colB = vec3(0.992, 0.878, 0.278);
          vec3 colC = vec3(1.0, 0.98, 0.82);
          vec3 col = mix(colA, colB, clamp(uProgress * 1.2, 0.0, 1.0));
          col = mix(col, colC, uPulse * 0.45 + smoothstep(0.75, 1.0, uProgress) * 0.35);
          gl_FragColor = vec4(col, 0.96);
        }
      `
    });
    const extractArc = new T.Mesh(extractArcGeo, extractArcMat);
    extractArc.rotation.x = -Math.PI / 2;
    extractArc.position.y = 0.008;
    extractGroup.add(extractTrack, extractArc);
    extractGroup.visible = false;
    scene.add(extractGroup);

    // Light-stance grapple highlight ring at embedded anchor
    const grappleAnchorMat = new T.MeshBasicMaterial({
      color: 0x22d3ee,
      transparent: true,
      opacity: 0.85,
      side: T.DoubleSide,
      depthWrite: false
    });
    const grappleAnchorRing = new T.Mesh(grappleAnchorGeo, grappleAnchorMat);
    grappleAnchorRing.rotation.x = -Math.PI / 2;
    grappleAnchorRing.visible = false;
    scene.add(grappleAnchorRing);

    const trails = Array.from({ length: TRAIL_STEPS }, () => {
      const mat = new T.MeshBasicMaterial({
        color: 0xf59e0b,
        transparent: true,
        opacity: 0.35,
        depthWrite: false
      });
      const m = new T.Mesh(trailGeo, mat);
      m.visible = false;
      scene.add(m);
      return { m, mat };
    });

    const tag = makeNameTag(labelsEl, teamColor, seat.label);

    return {
      seat,
      teamColor,
      root,
      facing,
      rig,
      spot,
      teamHalo,
      teamRing,
      dirChevron,
      stanceRing,
      stanceMat,
      slipRing,
      slipMat,
      puffs,
      chainGroup,
      links,
      ballGroup,
      ball,
      groundEmbedGroup,
      craterPitMat,
      craterGlow,
      craterGlowMat,
      crackFinMat,
      pillarEmbedGroup,
      pillarSurfaceRing,
      pillarSurfaceMat,
      pillarHaloRing,
      pillarHaloMat,
      extractGroup,
      extractTrackMat,
      extractArcMat,
      grappleAnchorRing,
      grappleAnchorMat,
      trails,
      tag
    };
  });

  function update(sample, camera, viewport, victoryInfo = null) {
    const t = sample.t;
    const sec = sample.sec;
    const victoryActive = Boolean(victoryInfo?.active && victoryInfo.winnerSeat >= 0);

    for (let i = 0; i < actors.length; i++) {
      const a = actors[i];
      const p = sample.players[i];
      const hideOtherForVictory = victoryActive && i !== victoryInfo.winnerSeat;
      if (!p || hideOtherForVictory) {
        a.root.visible = false;
        a.ballGroup.visible = false;
        a.chainGroup.visible = false;
        a.groundEmbedGroup.visible = false;
        a.pillarEmbedGroup.visible = false;
        a.extractGroup.visible = false;
        a.grappleAnchorRing.visible = false;
        a.links.forEach((l) => (l.mesh.visible = false));
        a.trails.forEach((tr) => (tr.m.visible = false));
        a.puffs.forEach((pf) => (pf.m.visible = false));
        a.tag.el.hidden = true;
        continue;
      }

      const isCliffKO = !p.alive && (p.cause === 'cliff_ko' || p.cause === 'self_cliff');
      const koAgeSec = !p.alive && p.elimTick >= 0 ? Math.max(0, (t - p.elimTick) / replay.tickHz) : 0;

      // Cleanly vanish dead actors: ball_ko/wall_ko shrink out over 0.25..0.55s;
      // cliff_ko tumbles below the sea (y <= -22m) and tapers out smoothly over 1.35..1.85s
      // Eliminated fighters hide their chain & ball immediately so no chain floats over a pit on the KO tick!
      const visible = p.alive || (isCliffKO ? koAgeSec < 1.85 : koAgeSec < 0.55);
      const isCelebratingWinner = Boolean(victoryActive && victoryInfo.winnerSeat === i && p.alive);
      a.root.visible = visible;
      a.ballGroup.visible = p.alive && !isCelebratingWinner;
      a.chainGroup.visible = p.alive && !isCelebratingWinner;
      if (!visible) {
        a.groundEmbedGroup.visible = false;
        a.pillarEmbedGroup.visible = false;
        a.extractGroup.visible = false;
        a.grappleAnchorRing.visible = false;
        a.links.forEach((l) => (l.mesh.visible = false));
        a.trails.forEach((tr) => (tr.m.visible = false));
        a.puffs.forEach((pf) => (pf.m.visible = false));
        a.tag.el.hidden = true;
        continue;
      }

      let vanishScale = 1;
      if (!p.alive && !isCliffKO && koAgeSec > 0.25) {
        const vu = clamp((koAgeSec - 0.25) / 0.30, 0, 1);
        vanishScale = Math.max(0.001, 1 - vu * vu * (3 - 2 * vu));
      } else if (!p.alive && isCliffKO && koAgeSec > 1.35) {
        const vu = clamp((koAgeSec - 1.35) / 0.50, 0, 1);
        vanishScale = Math.max(0.001, 1 - vu * vu * (3 - 2 * vu));
      }
      // Always reset scale explicitly so timeline scrubbing backward restores living actors cleanly
      a.root.scale.setScalar(vanishScale);
      a.ball.group.scale.setScalar(vanishScale);

      const isEmbedded = p.alive && !isCelebratingWinner && p.embed !== 'air';
      const isExtracting = isEmbedded && p.extract > 0;
      const isGrappling = isEmbedded && p.reel > 0.05 && p.extract <= 1e-4;

      let px = p.x;
      let py = 0;
      let pz = p.y;
      let bx = p.bx;
      let by = ballRenderY(p.embed, p.bz);
      let bz = p.by;

      if (isCliffKO) {
        const outDir = Math.hypot(px, pz) > 0.01
          ? { x: px / Math.hypot(px, pz), z: pz / Math.hypot(px, pz) }
          : { x: 1, z: 0 };
        const driftX = (p.vx || outDir.x * 4.5) * koAgeSec;
        const driftZ = (p.vy || outDir.z * 4.5) * koAgeSec;
        px += driftX;
        pz += driftZ;
        py = -0.5 * 14.5 * koAgeSec * koAgeSec + 1.4 * koAgeSec;
        bx += (p.bvx || driftX) * koAgeSec * 0.85;
        bz += (p.bvy || driftZ) * koAgeSec * 0.85;
        by = ballRenderY(p.embed, p.bz) + py * 0.92;
      }

      a.root.position.set(px, py, pz);
      a.rig.g.position.y = 0;

      // Character facing: move direction if moving, else toward ball
      const speed = Math.hypot(p.vx, p.vy);
      let fx = p.vx;
      let fz = p.vy;
      if (speed < 0.35 || p.stance > 0.5 || isExtracting || isGrappling || p.whip > 0.15) {
        fx = p.bx - p.x;
        fz = p.by - p.y;
      }
      const hasCombatFacing = Math.hypot(fx, fz) > 1e-4;
      const combatYaw = hasCombatFacing ? Math.atan2(fx, fz) : a.facing.rotation.y;
      if (isCelebratingWinner) {
        const heroYaw = victoryInfo.heroFaceYaw;
        a.facing.rotation.y = combatYaw + shortestAngleDiff(combatYaw, heroYaw) * victoryInfo.blend;
      } else if (hasCombatFacing) {
        a.facing.rotation.y = combatYaw;
      }

      // Cliff tumble vs upright/pose
      if (isCliffKO) {
        a.facing.rotation.x = koAgeSec * 5.2;
        a.facing.rotation.z = koAgeSec * 3.7;
      } else {
        a.facing.rotation.x = 0;
        a.facing.rotation.z = 0;
      }

      // Deterministic skeletal animation state machine
      if (isCelebratingWinner) {
        const celebTime = sec + victoryInfo.elapsed + i * 0.17;
        a.rig.pose('victory_cheer', celebTime, {
          loop: true,
          hitFlash: 0,
          victoryBlend: victoryInfo.blend,
          victoryElapsed: victoryInfo.elapsed
        });
      } else {
        const hitAgeSec = (t - p.lastHitTick) / replay.tickHz;
        const hitFlash = p.alive && hitAgeSec >= 0 && hitAgeSec < 0.24
          ? Math.pow(1 - hitAgeSec / 0.24, 1.4)
          : 0;
        const ballDist2D = Math.hypot(p.bx - p.x, p.by - p.y);
        const ballYaw = ballDist2D > 0.05 ? Math.atan2(p.bx - p.x, p.by - p.y) : a.facing.rotation.y;
        const relBallYaw = shortestAngleDiff(a.facing.rotation.y, ballYaw);
        const ballDangling = p.bz !== null && p.bz < -0.25;

        let clip = 'idle';
        let animTime = sec + i * 0.17;
        let loop = true;
        if (!p.alive) {
          clip = isCliffKO ? 'stun' : 'down';
          animTime = isCliffKO ? sec * 1.35 : koAgeSec;
          loop = isCliffKO;
        } else if (p.slipping) {
          clip = 'stun';
          animTime = sec * 1.35 + i * 0.17;
        } else if (hitAgeSec >= 0 && hitAgeSec < 0.34) {
          clip = 'hit';
          animTime = hitAgeSec;
          loop = false;
        } else if (isExtracting) {
          clip = p.extract > 0.45 ? 'overdraw' : 'pickup';
          animTime = sec * 1.15 + i * 0.17;
        } else if (isGrappling) {
          clip = 'dragon';
          animTime = sec * 1.25 + i * 0.17;
        } else if (p.whip > 0.15 && p.embed === 'air') {
          clip = 'throw';
          animTime = sec * 1.35 + i * 0.17;
        } else if ((p.reel > 0.12 || ballDangling) && p.embed === 'air') {
          clip = p.stance > 0.5 ? 'overdraw' : 'bow_draw';
          animTime = sec * 1.10 + i * 0.17;
        } else if (p.stance > 0.55) {
          clip = 'charge_slide';
          animTime = sec + i * 0.17;
        } else if (speed > 0.6) {
          clip = 'run';
          animTime = (p.runPhase ?? sec) + i * 0.17;
        }
        a.rig.pose(clip, animTime, {
          loop,
          stance: p.stance,
          whip: p.whip,
          reel: p.reel,
          extract: p.extract,
          speed,
          hitFlash,
          torsoYaw: relBallYaw,
          headLookYaw: relBallYaw
        });
      }

      a.root.updateMatrixWorld(true);

      // Ground indicators (winner stands spotless on the golden spotlight without combat rings/chevron)
      a.spot.visible = p.alive;
      if (isCelebratingWinner) {
        const shadowScale = 1 - clamp((a.rig.jumpHeight || 0) * 0.55, 0, 0.34);
        a.spot.scale.setScalar(shadowScale);
      } else {
        a.spot.scale.setScalar(1);
      }
      a.teamHalo.visible = p.alive && !isCelebratingWinner;
      a.teamRing.visible = p.alive && !isCelebratingWinner;
      a.dirChevron.visible = p.alive && !isCelebratingWinner;

      // Stance / grapple / extract anchor feedback at player's feet
      const showStance = !isCelebratingWinner && p.alive && !p.slipping && (p.stance > 0.5 || isGrappling || isExtracting);
      a.stanceRing.visible = showStance;
      if (showStance) {
        if (isExtracting) {
          const pulse = 0.5 + 0.5 * Math.sin(sec * 16 + i);
          a.stanceMat.color.setHex(0xf97316).lerp(EXTRACT_HOT_COLOR, pulse * 0.45 + p.extract * 0.35);
          a.stanceMat.opacity = 0.72 + pulse * 0.28;
          a.stanceRing.scale.setScalar(0.98 + pulse * 0.14);
        } else if (isGrappling) {
          const pulse = 0.5 + 0.5 * Math.sin(sec * 11 + i);
          a.stanceMat.color.copy(GRAPPLE_BASE_COLOR).lerp(GRAPPLE_PULSE_COLOR, pulse * 0.7);
          a.stanceMat.opacity = 0.7 + pulse * 0.28;
          a.stanceRing.scale.setScalar(0.92 + pulse * 0.14);
        } else {
          const pulse = 0.5 + 0.5 * Math.sin(sec * 8 + i);
          a.stanceMat.color.setHex(0x38bdf8).lerp(CHAIN_WHIP_COLOR, clamp((p.stance - 0.5) * 2, 0, 1));
          a.stanceMat.opacity = 0.65 + pulse * 0.3;
          a.stanceRing.scale.setScalar(0.95 + pulse * 0.12);
        }
      }

      // Slipping warning ring & deterministic skid dust puffs
      const showSlip = !isCelebratingWinner && p.alive && p.slipping;
      a.slipRing.visible = showSlip;
      if (showSlip) {
        const flash = 0.5 + 0.5 * Math.sin(sec * 18 + i);
        a.slipMat.opacity = 0.55 + flash * 0.42;
        a.slipRing.scale.setScalar(1.0 + flash * 0.16);
      }

      for (let k = 0; k < a.puffs.length; k++) {
        const pf = a.puffs[k];
        if (!showSlip) {
          pf.m.visible = false;
          continue;
        }
        const phase = ((sec * 2.6 + k / a.puffs.length + i * 0.23) % 1 + 1) % 1;
        const angle = hash01(i * 101 + k * 37) * Math.PI * 2;
        const backX = speed > 0.2 ? (-p.vx / speed) * phase * 1.15 : Math.cos(angle) * phase * 0.7;
        const backZ = speed > 0.2 ? (-p.vy / speed) * phase * 1.15 : Math.sin(angle) * phase * 0.7;
        pf.m.visible = true;
        pf.m.position.set(
          px + backX + Math.cos(angle) * 0.35 * phase,
          0.14 + phase * 0.55,
          pz + backZ + Math.sin(angle) * 0.35 * phase
        );
        pf.m.scale.setScalar((1 - phase) * 1.35 + 0.25);
        pf.mat.opacity = (1 - phase) * 0.68;
      }

      // Embed decals & extraction progress ring around embedded ball
      a.groundEmbedGroup.visible = isEmbedded && p.embed === 'ground';
      if (a.groundEmbedGroup.visible) {
        const craterPulse = 0.5 + 0.5 * Math.sin(sec * (isExtracting ? 14 : 4) + i);
        a.groundEmbedGroup.position.set(bx, 0, bz);
        a.craterGlowMat.color.setHex(isGrappling ? 0x22d3ee : 0xf59e0b);
        a.craterGlowMat.opacity = isExtracting ? 0.68 + craterPulse * 0.3 : 0.5 + craterPulse * 0.28;
        a.crackFinMat.color.setHex(isGrappling ? 0x38bdf8 : 0xfb923c);
        a.crackFinMat.opacity = isExtracting ? 0.65 + craterPulse * 0.3 : 0.55 + craterPulse * 0.22;
        a.craterGlow.scale.setScalar(1 + craterPulse * 0.07);
      }

      const isWallOrPillarEmbed = p.embed === 'pillar' || p.embed === 'wall';
      a.pillarEmbedGroup.visible = isEmbedded && isWallOrPillarEmbed;
      if (a.pillarEmbedGroup.visible) {
        const pilPulse = 0.5 + 0.5 * Math.sin(sec * (isExtracting ? 15 : 5) + i);
        a.pillarHaloRing.position.set(bx, by, bz);
        a.pillarHaloRing.scale.setScalar(1 + pilPulse * 0.08);
        a.pillarHaloMat.color.setHex(isGrappling ? 0x22d3ee : 0xf59e0b);
        a.pillarHaloMat.opacity = 0.55 + pilPulse * 0.35;

        let anchorX = null;
        let anchorZ = null;
        let anchorR = 1.0;
        let bestD2 = Infinity;

        if (p.embed === 'wall') {
          for (const w of sample.walls) {
            const q = closestPointOnSegment2D(bx, bz, Number(w.x1 ?? 0), Number(w.y1 ?? 0), Number(w.x2 ?? 0), Number(w.y2 ?? 0));
            const dx = bx - q.x;
            const dz = bz - q.z;
            const d2 = dx * dx + dz * dz;
            if (d2 < bestD2) {
              bestD2 = d2;
              anchorX = q.x;
              anchorZ = q.z;
              anchorR = Math.max(0.2, Number(w.r ?? 0.8));
            }
          }
        } else {
          for (const pil of sample.pillars) {
            const dx = bx - pil.x;
            const dz = bz - pil.y;
            const d2 = dx * dx + dz * dz;
            if (d2 < bestD2) {
              bestD2 = d2;
              anchorX = pil.x;
              anchorZ = pil.y;
              anchorR = Math.max(0.25, Number(pil.r ?? 1.15));
            }
          }
        }

        if (anchorX !== null) {
          const dx = bx - anchorX;
          const dz = bz - anchorZ;
          const dist = Math.hypot(dx, dz) || 1;
          const nx = dx / dist;
          const nz = dz / dist;
          const surfR = p.embed === 'wall' ? anchorR + 0.05 : anchorR * 0.96;
          a.pillarSurfaceRing.visible = true;
          a.pillarSurfaceRing.position.set(anchorX + nx * surfR, by, anchorZ + nz * surfR);
          a.pillarSurfaceRing.lookAt(anchorX + nx * (surfR + 2), by, anchorZ + nz * (surfR + 2));
          a.pillarSurfaceRing.scale.setScalar(0.95 + pilPulse * 0.14);
          a.pillarSurfaceMat.color.setHex(isGrappling ? 0x38bdf8 : 0xfbbf24);
          a.pillarSurfaceMat.opacity = 0.72 + pilPulse * 0.28;
        } else {
          a.pillarSurfaceRing.visible = false;
        }
      }

      a.extractGroup.visible = isExtracting;
      if (isExtracting) {
        const exPulse = 0.5 + 0.5 * Math.sin(sec * 18 + i);
        a.extractGroup.position.set(bx, isWallOrPillarEmbed ? by + 0.04 : 0.068, bz);
        a.extractArcMat.uniforms.uProgress.value = clamp(p.extract, 0, 1);
        a.extractArcMat.uniforms.uPulse.value = exPulse;
        a.extractGroup.scale.setScalar(1 + exPulse * 0.045);
      }

      a.grappleAnchorRing.visible = isGrappling;
      if (isGrappling) {
        const grPulse = 0.5 + 0.5 * Math.sin(sec * 12 + i);
        a.grappleAnchorRing.position.set(bx, isWallOrPillarEmbed ? by + 0.04 : 0.068, bz);
        a.grappleAnchorMat.color.copy(GRAPPLE_BASE_COLOR).lerp(GRAPPLE_PULSE_COLOR, grPulse * 0.75);
        a.grappleAnchorMat.opacity = 0.65 + grPulse * 0.32;
        a.grappleAnchorRing.scale.setScalar(0.95 + grPulse * 0.16);
      }

      // Spiked Iron Ball position, strain vibration jitter, spin & speed/embed glow
      const ballSpeed = Math.hypot(p.bvx, p.bvy);
      let renderBx = bx;
      let renderBy = by;
      let renderBz = bz;
      if (isExtracting) {
        const strainAmp = 0.032 + p.extract * 0.075;
        renderBx += Math.sin(sec * 67 + i * 3.1) * strainAmp;
        renderBz += Math.cos(sec * 73 + i * 5.7) * strainAmp;
        renderBy += Math.sin(sec * 83 + i * 2.3) * strainAmp * 0.45;
      }

      a.ball.group.position.set(renderBx, renderBy, renderBz);
      if (isEmbedded) {
        const baseYaw = hash01(i * 43 + 7) * Math.PI * 2;
        const basePitch = (hash01(i * 61 + 3) - 0.5) * 0.9;
        const vib = isExtracting ? (0.04 + p.extract * 0.1) : 0;
        a.ball.group.rotation.y = baseYaw + (vib ? Math.sin(sec * 79 + i) * vib : 0);
        a.ball.group.rotation.x = basePitch + (vib ? Math.cos(sec * 89 + i) * vib : 0);
      } else {
        a.ball.group.rotation.y = sec * (1.2 + ballSpeed * 0.42) + i;
        a.ball.group.rotation.x = sec * (0.8 + ballSpeed * 0.28);
      }

      if (isExtracting) {
        const pulse = 0.5 + 0.5 * Math.sin(sec * 20 + i);
        const heat = clamp(0.35 + p.extract * 0.65, 0, 1);
        a.ball.coreMat.color.copy(EXTRACT_BASE_COLOR).lerp(EXTRACT_HOT_COLOR, heat * 0.55);
        a.ball.coreMat.emissive.copy(EXTRACT_EMISSIVE_BASE).lerp(EXTRACT_EMISSIVE_HOT, heat * 0.7 + pulse * 0.25);
        a.ball.coreMat.emissiveIntensity = 0.75 + p.extract * 0.9 + pulse * 0.35;
        a.ball.spikeMat.emissive.copy(a.ball.coreMat.emissive);
        a.ball.spikeMat.emissiveIntensity = a.ball.coreMat.emissiveIntensity * 0.65;
      } else if (isGrappling) {
        const pulse = 0.5 + 0.5 * Math.sin(sec * 12 + i);
        a.ball.coreMat.color.copy(BALL_STEEL_HI).lerp(GRAPPLE_BASE_COLOR, 0.35 + pulse * 0.25);
        a.ball.coreMat.emissive.copy(GRAPPLE_EMISSIVE_BASE).lerp(GRAPPLE_EMISSIVE_PULSE, pulse * 0.5);
        a.ball.coreMat.emissiveIntensity = 0.55 + pulse * 0.45;
        a.ball.spikeMat.emissive.copy(a.ball.coreMat.emissive);
        a.ball.spikeMat.emissiveIntensity = a.ball.coreMat.emissiveIntensity * 0.6;
      } else {
        const emissiveInt = ballColorForSpeed(ballSpeed, tmpColor, tmpEmissive);
        a.ball.coreMat.color.copy(tmpColor);
        a.ball.coreMat.emissive.copy(tmpEmissive);
        a.ball.coreMat.emissiveIntensity = emissiveInt;
        a.ball.spikeMat.emissive.copy(tmpEmissive);
        a.ball.spikeMat.emissiveIntensity = emissiveInt * 0.6;
      }

      // Deterministic Ball Motion Trail sampled at prior ticks (hidden on victory celebration)
      const showTrail = p.alive && !isCelebratingWinner && !isEmbedded && ballSpeed >= 6.5;
      const speedNorm = clamp((ballSpeed - 6.5) / 23.5, 0, 1);
      const stepTicks = lerp(0.32, 0.44, speedNorm);
      for (let k = 0; k < a.trails.length; k++) {
        const tr = a.trails[k];
        const sampleT = t - (k + 1) * stepTicks;
        if (!showTrail || sampleT < replay.minTick) {
          tr.m.visible = false;
          continue;
        }
        const past = replay.sampleBallPosAt(i, sampleT);
        if (!past || !past.alive) {
          tr.m.visible = false;
          continue;
        }
        const fade = Math.pow(1 - k / a.trails.length, 1.35) * lerp(0.22, 1.0, speedNorm);
        tr.m.visible = true;
        tr.m.position.set(past.x, ballRenderY(past.embed, past.bz), past.y);
        tr.m.scale.setScalar((0.88 - k * 0.062) * lerp(0.84, 1.08, speedNorm));
        tr.mat.color.copy(tmpEmissive);
        if (speedNorm > 0.7 && k < 3) {
          tr.mat.color.lerp(TRAIL_HOT_WHITE, (speedNorm - 0.7) / 0.3 * (1 - k / 3) * 0.65);
        }
        tr.mat.opacity = fade * (0.36 + speedNorm * 0.26);
      }

      // Segmented 3D Metallic Chain Links anchored to the fighter's swinging right hand (hidden on death or victory)
      if (!p.alive || isCelebratingWinner) {
        a.chainGroup.visible = false;
        a.ballGroup.visible = false;
        for (let k = 0; k < a.links.length; k++) {
          a.links[k].mesh.visible = false;
        }
      } else {
        a.chainGroup.visible = true;
        a.ballGroup.visible = true;
        const hasHand = a.rig.getHandWorldPos?.(tmpHandPos) &&
          Number.isFinite(tmpHandPos.x) && Number.isFinite(tmpHandPos.y) && Number.isFinite(tmpHandPos.z);
        const startX = hasHand ? tmpHandPos.x : px;
        const startY = hasHand ? tmpHandPos.y : py + 0.82;
        const startZ = hasHand ? tmpHandPos.z : pz;
        const wrapPts = (Array.isArray(p.wrap) && p.wrap.length > 0) ? p.wrap : null;
        const maxWrapCount = Math.min(wrapPts ? wrapPts.length : 0, tmpChainPts.length - 2);
        const ptCount = 2 + maxWrapCount;

        tmpChainPts[0].set(startX, startY, startZ);
        for (let wi = 0; wi < maxWrapCount; wi++) {
          tmpChainPts[1 + wi].set(wrapPts[wi][0], startY, wrapPts[wi][1]);
        }
        tmpChainPts[ptCount - 1].set(renderBx, renderBy, renderBz);

        // Compute 2D cumulative lengths to smoothly interpolate height across wrap waypoints
        tmpCumLen[0] = 0;
        for (let pi = 0; pi + 1 < ptCount; pi++) {
          const dx = tmpChainPts[pi + 1].x - tmpChainPts[pi].x;
          const dz = tmpChainPts[pi + 1].z - tmpChainPts[pi].z;
          tmpCumLen[pi + 1] = tmpCumLen[pi] + Math.hypot(dx, dz);
        }
        const total2D = tmpCumLen[ptCount - 1];
        if (maxWrapCount > 0 && total2D > 1e-6) {
          for (let wi = 0; wi < maxWrapCount; wi++) {
            const frac = clamp(tmpCumLen[1 + wi] / total2D, 0, 1);
            tmpChainPts[1 + wi].y = lerp(startY, renderBy, frac);
          }
        }

        let centerDist = 0;
        for (let pi = 0; pi + 1 < ptCount; pi++) {
          centerDist += tmpChainPts[pi].distanceTo(tmpChainPts[pi + 1]);
        }

        const handLead = hasHand ? 0.08 : 0.24;
        if (ptCount === 2) {
          tmpDir.subVectors(tmpChainPts[1], tmpChainPts[0]);
          if (tmpDir.lengthSq() > 1e-6) tmpDir.normalize();
          else tmpDir.set(1, 0, 0);
          const playerOffset = Math.min(handLead, centerDist * 0.18);
          const ballOffset = Math.min(
            replay.ballRadius * 0.72,
            Math.max(0, centerDist - playerOffset - 0.25) * 0.45
          );
          tmpChainPts[0].addScaledVector(tmpDir, playerOffset);
          tmpChainPts[1].addScaledVector(tmpDir, -ballOffset);
        } else {
          const firstLen = tmpChainPts[0].distanceTo(tmpChainPts[1]);
          if (firstLen > 1e-4) {
            tmpDir.subVectors(tmpChainPts[1], tmpChainPts[0]).divideScalar(firstLen);
            tmpChainPts[0].addScaledVector(tmpDir, Math.min(handLead, firstLen * 0.35));
          }
          const lastLen = tmpChainPts[ptCount - 2].distanceTo(tmpChainPts[ptCount - 1]);
          if (lastLen > 1e-4) {
            tmpDir.subVectors(tmpChainPts[ptCount - 1], tmpChainPts[ptCount - 2]).divideScalar(lastLen);
            tmpChainPts[ptCount - 1].addScaledVector(tmpDir, -Math.min(replay.ballRadius * 0.72, lastLen * 0.42));
          }
        }

        tmpCumLen[0] = 0;
        for (let pi = 0; pi + 1 < ptCount; pi++) {
          tmpCumLen[pi + 1] = tmpCumLen[pi] + tmpChainPts[pi].distanceTo(tmpChainPts[pi + 1]);
        }
        const spanDist = tmpCumLen[ptCount - 1];
        const slack = Math.max(0, replay.chainLength - centerDist);
        const ballDrooping = renderBy < py + 0.18;
        const droopBoost = ballDrooping ? Math.min(0.82, (py + 0.18 - renderBy) * 0.22) : 0;
        const baseSag = isExtracting ? 0 : (isGrappling ? Math.min(0.08, slack * 0.03) : Math.min(0.68, slack * 0.18));
        const sag = Math.max(baseSag, droopBoost);
        const tautRatio = clamp(centerDist / Math.max(0.5, replay.chainLength), 0, 1);
        const activeLinks = clamp(Math.round(spanDist / 0.25), 2, a.links.length);
        const linkLenScale = clamp((spanDist / activeLinks) / 0.25, 0.45, 1.38);

        const isReeling = !isEmbedded && p.reel > 0.08;
        const reelStrength = isReeling ? clamp((p.reel - 0.08) / 0.92, 0.25, 1) : 0;
        const isRecall = p.stance > 0.5;
        const hotChain = tautRatio > 0.92 || p.whip > 0.1;

        const needLinkFade = vanishScale < 0.99;
        let segIdx = 0;
        for (let k = 0; k < a.links.length; k++) {
          const link = a.links[k];
          if (link.mat.transparent !== needLinkFade) {
            link.mat.transparent = needLinkFade;
            link.mat.needsUpdate = true;
          }
          link.mat.opacity = vanishScale;
          if (k >= activeLinks || (needLinkFade && vanishScale < 0.08)) {
            link.mesh.visible = false;
            continue;
          }
          const u = (k + 0.5) / activeLinks;
          const distTarget = u * spanDist;
          while (segIdx + 2 < ptCount && distTarget > tmpCumLen[segIdx + 1]) {
            segIdx++;
          }
          const segStart = tmpCumLen[segIdx];
          const segLen = Math.max(1e-6, tmpCumLen[segIdx + 1] - segStart);
          const segU = clamp((distTarget - segStart) / segLen, 0, 1);

          tmpVecA.copy(tmpChainPts[segIdx]);
          tmpVecB.copy(tmpChainPts[segIdx + 1]);
          tmpDir.subVectors(tmpVecB, tmpVecA);
          if (tmpDir.lengthSq() > 1e-8) tmpDir.normalize();
          else tmpDir.set(1, 0, 0);
          tmpPerp.set(-tmpDir.z, 0, tmpDir.x);

          link.mesh.visible = true;
          link.mesh.position.lerpVectors(tmpVecA, tmpVecB, segU);
          const drop = ptCount === 2
            ? 4 * u * (1 - u) * sag
            : 4 * segU * (1 - segU) * sag * (segLen / Math.max(0.5, spanDist));
          if (ballDrooping) {
            const uf = clamp((u - 0.16) / 0.42, 0, 1);
            const sf = uf * uf * (3 - 2 * uf);
            const minLinkY = lerp(py + 0.12, Math.min(py + 0.12, renderBy - 0.30), sf);
            link.mesh.position.y = Math.max(minLinkY, link.mesh.position.y - drop);
          } else {
            link.mesh.position.y = Math.max(py + 0.14, link.mesh.position.y - drop);
          }
          if (isExtracting) {
            const jitterAmp = (0.025 + p.extract * 0.065) * Math.sin(u * Math.PI);
            const jitter = Math.sin(sec * 76 + k * 1.9 + i * 2.3) * jitterAmp;
            link.mesh.position.addScaledVector(tmpPerp, jitter);
            link.mesh.position.y += Math.cos(sec * 88 + k * 2.7 + i) * jitterAmp * 0.45;
          }
          link.mesh.quaternion.setFromUnitVectors(tmpUp, tmpDir);
          if (k % 2 === 1) link.mesh.rotateY(Math.PI / 2);

          let widthScale = 1.0;
          if (isExtracting) {
            const strainWave = 0.5 + 0.5 * Math.sin(u * 10 - sec * 18 + i);
            const glow = clamp(0.35 + p.extract * 0.65, 0, 1) * (0.55 + strainWave * 0.45);
            tmpLinkColor.copy(EXTRACT_BASE_COLOR).lerp(EXTRACT_HOT_COLOR, glow);
            tmpLinkEmissive.copy(EXTRACT_EMISSIVE_BASE).lerp(EXTRACT_EMISSIVE_HOT, glow);
            link.mat.color.copy(tmpLinkColor);
            link.mat.emissive.copy(tmpLinkEmissive);
            link.mat.emissiveIntensity = 0.75 + p.extract * 0.9 + strainWave * 0.5;
            widthScale = 1.12 + glow * 0.28;
          } else if (isGrappling) {
            // Outward-traveling cyan-gold tension pulse pulling player toward the anchored ball
            const grappleStrength = clamp((p.reel - 0.05) / 0.95, 0.35, 1);
            const pWave = ((u * 2.4 - sec * 5.0) % 1 + 1) % 1;
            const dPeak = pWave < 0.55 ? pWave : (1 - pWave);
            const pulse = pWave < 0.55
              ? Math.pow(1 - dPeak / 0.55, 1.7)
              : Math.pow(Math.max(0, 1 - dPeak / 0.16), 2.0);
            const glow = pulse * grappleStrength;
            tmpLinkColor.copy(GRAPPLE_BASE_COLOR).lerp(GRAPPLE_PULSE_COLOR, glow);
            tmpLinkEmissive.copy(GRAPPLE_EMISSIVE_BASE).lerp(GRAPPLE_EMISSIVE_PULSE, glow);
            link.mat.color.copy(tmpLinkColor);
            link.mat.emissive.copy(tmpLinkEmissive);
            link.mat.emissiveIntensity = 0.6 + grappleStrength * 0.45 + glow * 1.35;
            widthScale = 1.08 + glow * 0.38;
          } else if (isReeling) {
            // Deterministic inward-traveling pulse from ball (u=1) toward player (u=0)
            const waveFreq = isRecall ? 2.1 : 2.5;
            const waveSpeed = isRecall ? 3.8 : 5.2;
            const pWave = ((u * waveFreq + sec * waveSpeed) % 1 + 1) % 1;
            const dPeak = pWave >= 0.2 ? (pWave - 0.2) : (pWave + 0.8);
            const pulse = dPeak < 0.55
              ? Math.pow(1 - dPeak / 0.55, 1.8)
              : Math.pow(Math.max(0, (dPeak - 0.85) / 0.15), 2.0);
            const glow = pulse * reelStrength;

            if (isRecall) {
              tmpLinkColor.copy(RECALL_BASE_COLOR).lerp(RECALL_PULSE_COLOR, glow);
              tmpLinkEmissive.copy(RECALL_EMISSIVE_BASE).lerp(RECALL_EMISSIVE_PULSE, glow);
            } else {
              tmpLinkColor.copy(SLING_BASE_COLOR).lerp(SLING_PULSE_COLOR, glow);
              tmpLinkEmissive.copy(SLING_EMISSIVE_BASE).lerp(SLING_EMISSIVE_PULSE, glow);
            }
            link.mat.color.copy(tmpLinkColor);
            link.mat.emissive.copy(tmpLinkEmissive);
            link.mat.emissiveIntensity = 0.55 + reelStrength * 0.35 + glow * 1.35;
            widthScale = 1.04 + glow * 0.34;
          } else {
            link.mat.color.copy(hotChain ? CHAIN_WHIP_COLOR : CHAIN_BASE_COLOR);
            link.mat.emissive.copy(hotChain ? CHAIN_WHIP_EMISSIVE : CHAIN_BASE_EMISSIVE);
            link.mat.emissiveIntensity = hotChain ? 0.45 + p.whip * 0.48 : 0.22;
          }
          link.mesh.scale.set(
            widthScale * vanishScale,
            linkLenScale * vanishScale,
            widthScale * vanishScale
          );
        }
      }

      // Project floating HTML nameplate (immediately hide dead actors once koAgeSec >= 0.20)
      if (!p.alive && koAgeSec >= 0.20) {
        a.tag.el.hidden = true;
      } else {
        let stateTag = null;
        if (!isCelebratingWinner) {
          if (p.slipping) {
            stateTag = { kind: 'slip', text: '打滑!' };
          } else if (isExtracting) {
            const pct = Math.max(1, Math.round(clamp(p.extract, 0, 1) * 100));
            stateTag = { kind: 'extract', text: `拔锤 ${pct}%` };
          } else if (isGrappling) {
            stateTag = { kind: 'grapple', text: '钩爪' };
          } else if (isEmbedded && p.embed === 'ground') {
            stateTag = { kind: 'embed-ground', text: '嵌地' };
          } else if (isEmbedded && p.embed === 'pillar') {
            stateTag = { kind: 'embed-pillar', text: '卡柱' };
          } else if (isEmbedded && p.embed === 'wall') {
            stateTag = { kind: 'embed-wall', text: '卡墙' };
          } else if (p.reel > 0.08) {
            stateTag = p.stance > 0.5 ? { kind: 'recall', text: '收链' } : { kind: 'slingshot', text: '弹弓' };
          } else if (p.stance > 0.5) {
            stateTag = { kind: 'stance', text: '稳姿' };
          } else if (p.whip > 0.1) {
            stateTag = { kind: 'whip', text: '甩锤' };
          }
        }
        a.tag.project(
          camera,
          viewport,
          a.root.position,
          p.alive ? (isCelebratingWinner ? 2.42 + (a.rig.jumpHeight || 0) * 0.85 : 2.15) : 1.05,
          p.hp / replay.maxHp,
          p.stamina / replay.maxStamina,
          !p.alive,
          stateTag
        );
      }
    }
  }

  return {
    update,
    getActors() {
      return actors;
    },
    dispose() {
      contactShadowTex.dispose();
      linkGeo.dispose();
      trailGeo.dispose();
      puffGeo.dispose();
      ringGeo.dispose();
      teamRingGeo.dispose();
      teamHaloGeo.dispose();
      chevronGeo.dispose();
      shadowGeo.dispose();
      craterPitGeo.dispose();
      craterGlowGeo.dispose();
      crackFinGeo.dispose();
      pillarSurfaceRingGeo.dispose();
      pillarHaloGeo.dispose();
      extractTrackGeo.dispose();
      extractArcGeo.dispose();
      grappleAnchorGeo.dispose();
      for (const a of actors) {
        a.rig.dispose?.();
        a.spot.material.dispose();
        a.teamHalo.material.dispose();
        a.teamRing.material.dispose();
        a.dirChevron.material.dispose();
        a.stanceMat.dispose();
        a.slipMat.dispose();
        a.links.forEach((l) => l.mat.dispose());
        a.ball.coreGeo.dispose();
        a.ball.spikeGeo.dispose();
        a.ball.coreMat.dispose();
        a.ball.spikeMat.dispose();
        a.craterPitMat.dispose();
        a.craterGlowMat.dispose();
        a.crackFinMat.dispose();
        a.pillarSurfaceMat.dispose();
        a.pillarHaloMat.dispose();
        a.extractTrackMat.dispose();
        a.extractArcMat.dispose();
        a.grappleAnchorMat.dispose();
        a.puffs.forEach((pf) => pf.mat.dispose());
        a.trails.forEach((tr) => tr.mat.dispose());
      }
    }
  };
}

// ---------------------------------------------------------------------------
// Tick-Driven Deterministic Impact FX (Shockwaves & Sparks)
// ---------------------------------------------------------------------------

function makeEffectsSystem(scene, replay, theme = THEMES.emerald_coast) {
  const group = new T.Group();
  scene.add(group);
  const debrisPalette = theme.fx?.debris || [0xd6d3d1, 0xcbd5e1, 0x94a3b8, 0x64748b];
  const dustPalette = theme.fx?.dust || [0xe2e8f0, 0xd6d3d1];

  const ringGeo = new T.RingGeometry(0.65, 1.0, 32);
  const flashGeo = new T.IcosahedronGeometry(0.6, 0);
  const sparkGeo = new T.BoxGeometry(0.08, 0.08, 0.36);
  const puffGeo = new T.IcosahedronGeometry(0.28, 1);

  const slots = Array.from({ length: FX_SLOTS }, () => {
    const ringMat = new T.MeshBasicMaterial({
      color: 0xff9e2c,
      transparent: true,
      opacity: 0.8,
      side: T.DoubleSide,
      depthWrite: false
    });
    const ring = new T.Mesh(ringGeo, ringMat);
    ring.rotation.x = -Math.PI / 2;
    ring.visible = false;

    const flashMat = new T.MeshBasicMaterial({
      color: 0xffffff,
      transparent: true,
      opacity: 0.9,
      depthWrite: false
    });
    const flash = new T.Mesh(flashGeo, flashMat);
    flash.visible = false;

    const sparks = Array.from({ length: FX_SPARKS }, () => {
      const mat = new T.MeshBasicMaterial({
        color: 0xffd166,
        transparent: true,
        opacity: 0.9,
        depthWrite: false
      });
      const mesh = new T.Mesh(sparkGeo, mat);
      mesh.visible = false;
      group.add(mesh);
      return { mesh, mat };
    });

    const puffs = Array.from({ length: FX_PUFFS }, () => {
      const mat = new T.MeshBasicMaterial({
        color: 0xffffff,
        transparent: true,
        opacity: 0.85,
        depthWrite: false
      });
      const mesh = new T.Mesh(puffGeo, mat);
      mesh.visible = false;
      group.add(mesh);
      return { mesh, mat };
    });

    group.add(ring, flash);
    return { ring, ringMat, flash, flashMat, sparks, puffs };
  });

  function update(sample, victoryInfo = null) {
    const relevant = sample.activeEffects.filter((ev) => EVENT_META[ev.type]);
    const count = Math.min(slots.length, relevant.length);
    const victoryPad = victoryInfo?.active ? Math.max(0, victoryInfo.elapsed || 0) : 0;

    for (let s = 0; s < slots.length; s++) {
      const slot = slots[s];
      if (s >= count) {
        slot.ring.visible = false;
        slot.flash.visible = false;
        slot.sparks.forEach((sp) => (sp.mesh.visible = false));
        slot.puffs.forEach((pf) => (pf.mesh.visible = false));
        continue;
      }

      const ev = relevant[relevant.length - 1 - s];
      const rawAge = (sample.t - ev.tick) / replay.tickHz + victoryPad;
      if (rawAge >= 0.75) {
        slot.ring.visible = false;
        slot.flash.visible = false;
        slot.sparks.forEach((sp) => (sp.mesh.visible = false));
        slot.puffs.forEach((pf) => (pf.mesh.visible = false));
        continue;
      }
      const age = clamp(rawAge, 0, 0.75);
      const u = age / 0.75;
      const meta = EVENT_META[ev.type];
      const isKO = ev.type === 'ko';
      const isCliffKOEv = isKO && (ev.cause === 'cliff_ko' || ev.cause === 'self_cliff');
      const isPillarCollapse = ev.type === 'pillar_collapse';
      const isWallCollapse = ev.type === 'wall_collapse';
      const isObstacleCollapse = isPillarCollapse || isWallCollapse;
      const isEmbed = ev.type === 'ball_embed';
      const isExtract = ev.type === 'ball_extract';
      const isInterrupt = ev.type === 'extract_interrupt';
      const isObstacleEmbed = isEmbed && (ev.cause === 'pillar' || ev.cause === 'wall');

      const baseY = isWallCollapse
        ? 0.9
        : (isPillarCollapse
            ? 0.85
            : (isObstacleEmbed ? BALL_PILLAR_Y : (isEmbed ? 0.28 : (isExtract ? 0.85 : (isInterrupt ? 0.9 : 0.75)))));
      const ringY = isObstacleCollapse
        ? 0.12
        : (isObstacleEmbed ? BALL_PILLAR_Y : (isExtract ? 0.65 : 0.08));
      const maxScale = isKO
        ? 4.8
        : (isWallCollapse
            ? 4.6
            : (isPillarCollapse
                ? 3.8
                : (isInterrupt ? 3.4 : (isExtract ? 3.0 : (isEmbed ? (isObstacleEmbed ? 2.1 : 2.5) : (ev.type === 'ball_clash' ? 2.4 : 3.2))))));
      const easeOut = 1 - Math.pow(1 - u, 3);

      // Shockwave ring
      slot.ring.visible = true;
      slot.ring.position.set(ev.x, ringY, ev.y);
      slot.ring.scale.setScalar(0.35 + easeOut * maxScale);
      slot.ringMat.color.setHex(
        isObstacleCollapse ? debrisPalette[0] : (isObstacleEmbed ? 0xfbbf24 : (isEmbed ? 0xd97706 : meta.hex))
      );
      slot.ringMat.opacity = (1 - u) * (isObstacleCollapse ? 0.76 : 0.85);

      // Impact flash core
      if (age < 0.22) {
        const fu = age / 0.22;
        slot.flash.visible = true;
        slot.flash.position.set(ev.x, baseY, ev.y);
        slot.flash.scale.setScalar((isKO ? 1.8 : (isWallCollapse ? 1.75 : (isPillarCollapse ? 1.45 : (isInterrupt ? 1.35 : 1.0)))) * (1 - fu * 0.5));
        slot.flashMat.color.setHex(
          isObstacleCollapse
            ? dustPalette[0]
            : (isInterrupt ? 0xff3b30 : (isExtract ? 0xe0f2fe : (isEmbed && !isObstacleEmbed ? 0xd6d3d1 : meta.hex)))
        );
        slot.flashMat.opacity = (1 - fu) * (isObstacleCollapse ? 0.78 : 0.92);
      } else {
        slot.flash.visible = false;
      }

      // Deterministic ballistic sparks / rocky debris chunks
      const actorP = ev.actor >= 0 ? sample.players[ev.actor] : null;
      let retDx = 0;
      let retDz = 0;
      if (isExtract && actorP) {
        const dx = actorP.x - ev.x;
        const dz = actorP.y - ev.y;
        const d = Math.hypot(dx, dz);
        if (d > 0.05) {
          retDx = dx / d;
          retDz = dz / d;
        }
      }

      const seedBase = Math.imul(ev.tick + 1, 73856093) ^ Math.imul((ev.target + 3) * 17, 19349663) ^ Math.round(ev.x * 37 + ev.y * 53);
      for (let k = 0; k < FX_SPARKS; k++) {
        const sp = slot.sparks[k];
        const maxSparkAge = isObstacleCollapse ? 0.74 : 0.65;
        if (age > maxSparkAge) {
          sp.mesh.visible = false;
          continue;
        }

        let ang = hash01(seedBase + k * 31) * Math.PI * 2;
        let sx = ev.x;
        let sz = ev.y;
        let sy = baseY;
        let colorHex = k % 3 === 0 ? 0xffffff : meta.hex;

        if (isObstacleCollapse) {
          // Rocky debris & stone dust chunks tumbling outward and dropping past the crumbled edge
          const spreadBase = isWallCollapse ? 0.85 : 0.45;
          const spd = (isWallCollapse ? 3.2 : 2.6) + hash01(seedBase + k * 67) * 4.8;
          const vy0 = (isWallCollapse ? 2.8 : 2.4) + hash01(seedBase + k * 97) * 4.4;
          sx = ev.x + Math.cos(ang) * (spreadBase + spd * age);
          sz = ev.y + Math.sin(ang) * (spreadBase + spd * age);
          sy = baseY + vy0 * age - 0.5 * 16.5 * age * age;
          colorHex = debrisPalette[k % debrisPalette.length];
        } else if (isInterrupt) {
          // Shattering progress-ring sparks bursting outward from ring perimeter
          ang = (k / FX_SPARKS) * Math.PI * 2 + (hash01(seedBase + k * 19) - 0.5) * 0.25;
          const rStart = 1.05;
          const spd = 4.8 + hash01(seedBase + k * 67) * 4.5;
          const vy0 = 2.6 + hash01(seedBase + k * 97) * 3.8;
          sx = ev.x + Math.cos(ang) * (rStart + spd * age);
          sz = ev.y + Math.sin(ang) * (rStart + spd * age);
          sy = baseY + vy0 * age - 0.5 * 14.5 * age * age;
          colorHex = k % 3 === 0 ? 0xfbbf24 : (k % 2 === 0 ? 0xf43f5e : 0xf97316);
        } else if (isExtract) {
          // Upward pop + return spark trail streaking toward the extracting actor
          const isReturnTrail = (retDx !== 0 || retDz !== 0) && k % 2 === 0;
          if (isReturnTrail) {
            const spread = (hash01(seedBase + k * 41) - 0.5) * 0.45;
            ang = Math.atan2(retDz, retDx) + spread;
            const spd = 8.5 + hash01(seedBase + k * 67) * 5.0;
            const vy0 = 3.2 + hash01(seedBase + k * 97) * 2.6;
            sx = ev.x + Math.cos(ang) * spd * age;
            sz = ev.y + Math.sin(ang) * spd * age;
            sy = baseY + vy0 * age - 0.5 * 11.0 * age * age;
            colorHex = k % 4 === 0 ? 0xfde047 : 0x22d3ee;
          } else {
            const spd = 3.2 + hash01(seedBase + k * 67) * 3.8;
            const vy0 = 5.5 + hash01(seedBase + k * 97) * 4.2;
            sx = ev.x + Math.cos(ang) * spd * age;
            sz = ev.y + Math.sin(ang) * spd * age;
            sy = baseY + vy0 * age - 0.5 * 14.0 * age * age;
            colorHex = k % 3 === 0 ? 0xffffff : 0xfde047;
          }
        } else if (isEmbed) {
          const spd = (isObstacleEmbed ? 5.2 : 4.2) + hash01(seedBase + k * 67) * 4.8;
          const vy0 = (isObstacleEmbed ? 2.6 : 4.0) + hash01(seedBase + k * 97) * 3.6;
          sx = ev.x + Math.cos(ang) * spd * age;
          sz = ev.y + Math.sin(ang) * spd * age;
          sy = baseY + vy0 * age - 0.5 * (isObstacleEmbed ? 15.0 : 19.5) * age * age;
          if (isObstacleEmbed) {
            colorHex = k % 3 === 0 ? 0xffffff : (k % 2 === 0 ? 0xfbbf24 : debrisPalette[0]);
          } else {
            colorHex = k % 3 === 0 ? 0xd6d3d1 : (k % 2 === 0 ? 0x94a3b8 : 0xf59e0b);
          }
        } else {
          const spd = (isKO ? 7.5 : 5.5) + hash01(seedBase + k * 67) * 5.5;
          const vy0 = 3.2 + hash01(seedBase + k * 97) * 4.5;
          sx = ev.x + Math.cos(ang) * spd * age;
          sz = ev.y + Math.sin(ang) * spd * age;
          sy = baseY + vy0 * age - 0.5 * 16.0 * age * age;
        }

        if (!isObstacleCollapse && sy < 0.02) {
          sp.mesh.visible = false;
          continue;
        }
        sp.mesh.visible = true;
        sp.mesh.position.set(sx, sy, sz);
        if (isObstacleCollapse) {
          const rockSc = ((isWallCollapse ? 1.95 : 1.6) + hash01(seedBase + k * 11) * 1.15) * (1 - age / maxSparkAge * 0.45);
          sp.mesh.rotation.set(age * 7.2 + k, -ang, age * 5.4 + k * 0.7);
          sp.mesh.scale.set(rockSc, rockSc, rockSc * 0.58);
        } else {
          sp.mesh.rotation.set(0, -ang, 0);
          sp.mesh.scale.set(isEmbed && !isObstacleEmbed ? 1.4 : 1, isEmbed && !isObstacleEmbed ? 1.4 : 1, 1.3 - u * 0.8);
        }
        sp.mat.color.setHex(colorHex);
        sp.mat.opacity = 1 - age / maxSparkAge;
      }

      // Crisp Q-version cartoon vanish puffs on non-cliff KO + dusty stone clouds on pillar/wall collapse
      const showKOPuff = isKO && !isCliffKOEv && age >= 0.20 && age <= 0.74;
      const showCollapseDust = isObstacleCollapse && age <= 0.74;
      for (let k = 0; k < FX_PUFFS; k++) {
        const pf = slot.puffs[k];
        if (!showKOPuff && !showCollapseDust) {
          pf.mesh.visible = false;
          continue;
        }
        const pu = showKOPuff
          ? clamp((age - 0.20) / 0.54, 0, 1)
          : clamp(age / 0.74, 0, 1);
        const ang = (k / FX_PUFFS) * Math.PI * 2 + hash01(seedBase + k * 47) * 0.55;
        const ease = 1 - Math.pow(1 - pu, 2.2);
        const rad = showKOPuff
          ? (0.28 + ease * (1.25 + hash01(seedBase + k * 23) * 0.55))
          : ((isWallCollapse ? 0.85 : 0.55) + ease * ((isWallCollapse ? 2.4 : 1.85) + hash01(seedBase + k * 23) * 0.75));
        const lift = showKOPuff
          ? (0.55 + ease * (0.95 + hash01(seedBase + k * 71) * 0.55))
          : (0.40 + ease * (1.35 + hash01(seedBase + k * 71) * 0.65));
        const puffScale = Math.sin(pu * Math.PI) * (showKOPuff ? 1.55 : (isWallCollapse ? 2.3 : 1.95)) * (0.78 + hash01(seedBase + k * 89) * 0.45);
        pf.mesh.visible = puffScale > 0.02;
        if (!pf.mesh.visible) continue;
        pf.mesh.position.set(ev.x + Math.cos(ang) * rad, lift, ev.y + Math.sin(ang) * rad);
        pf.mesh.scale.setScalar(puffScale);
        pf.mesh.rotation.set(pu * 1.8 + k, ang, pu * 1.2);
        pf.mat.color.setHex(
          showKOPuff
            ? (k % 2 === 0 ? 0xffffff : 0xfef3c7)
            : dustPalette[k % dustPalette.length]
        );
        pf.mat.opacity = (1 - pu) * (showKOPuff ? 0.88 : 0.76);
      }
    }
  }

  return {
    update,
    dispose() {
      ringGeo.dispose();
      flashGeo.dispose();
      sparkGeo.dispose();
      puffGeo.dispose();
      for (const slot of slots) {
        slot.ringMat.dispose();
        slot.flashMat.dispose();
        slot.sparks.forEach((sp) => sp.mat.dispose());
        slot.puffs.forEach((pf) => pf.mat.dispose());
      }
    }
  };
}

// ---------------------------------------------------------------------------
// Victory Winner Close-Up Celebration VFX (Spotlight Star-Halo + Sparkles)
// ---------------------------------------------------------------------------

function buildVictoryGlowTexture() {
  const size = 256;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const cx = size * 0.5;
  const g = ctx.createRadialGradient(cx, cx, 4, cx, cx, cx);
  g.addColorStop(0.0, 'rgba(255, 250, 224, 0.72)');
  g.addColorStop(0.28, 'rgba(253, 224, 71, 0.44)');
  g.addColorStop(0.58, 'rgba(245, 158, 11, 0.20)');
  g.addColorStop(0.84, 'rgba(245, 158, 11, 0.05)');
  g.addColorStop(1.0, 'rgba(245, 158, 11, 0.0)');
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, size, size);
  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  return tex;
}

function buildVictoryStarHaloTexture() {
  const size = 512;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const cx = size * 0.5;
  ctx.translate(cx, cx);

  // Outer double golden filigree rings
  ctx.strokeStyle = 'rgba(254, 240, 138, 0.88)';
  ctx.lineWidth = 4.5;
  ctx.beginPath();
  ctx.arc(0, 0, 214, 0, Math.PI * 2);
  ctx.stroke();

  ctx.strokeStyle = 'rgba(251, 191, 36, 0.65)';
  ctx.lineWidth = 2.5;
  ctx.beginPath();
  ctx.arc(0, 0, 198, 0, Math.PI * 2);
  ctx.stroke();

  // 16 subtle compass tick accents around the filigree border
  for (let i = 0; i < 16; i++) {
    const a = (i / 16) * Math.PI * 2;
    const inner = i % 2 === 0 ? 184 : 196;
    const outer = i % 2 === 0 ? 228 : 220;
    ctx.strokeStyle = i % 2 === 0 ? 'rgba(255, 251, 235, 0.92)' : 'rgba(253, 224, 71, 0.65)';
    ctx.lineWidth = i % 2 === 0 ? 3.5 : 2;
    ctx.beginPath();
    ctx.moveTo(Math.cos(a) * inner, Math.sin(a) * inner);
    ctx.lineTo(Math.cos(a) * outer, Math.sin(a) * outer);
    ctx.stroke();
  }

  // Radiant 8-point championship star-halo
  const starGrad = ctx.createRadialGradient(0, 0, 62, 0, 0, 194);
  starGrad.addColorStop(0.0, 'rgba(255, 251, 235, 0.05)');
  starGrad.addColorStop(0.45, 'rgba(253, 224, 71, 0.42)');
  starGrad.addColorStop(0.85, 'rgba(251, 191, 36, 0.72)');
  starGrad.addColorStop(1.0, 'rgba(255, 251, 235, 0.95)');

  ctx.beginPath();
  const points = 8;
  for (let i = 0; i < points * 2; i++) {
    const a = (i / (points * 2)) * Math.PI * 2 - Math.PI / 2;
    const r = i % 2 === 0 ? 186 : 114;
    if (i === 0) ctx.moveTo(Math.cos(a) * r, Math.sin(a) * r);
    else ctx.lineTo(Math.cos(a) * r, Math.sin(a) * r);
  }
  ctx.closePath();
  ctx.fillStyle = starGrad;
  ctx.fill();
  ctx.strokeStyle = 'rgba(255, 251, 235, 0.92)';
  ctx.lineWidth = 3;
  ctx.stroke();

  // Inner luminous ring framing the fighter's feet
  ctx.strokeStyle = 'rgba(254, 249, 195, 0.72)';
  ctx.lineWidth = 3;
  ctx.beginPath();
  ctx.arc(0, 0, 96, 0, Math.PI * 2);
  ctx.stroke();

  const tex = new T.CanvasTexture(canvas);
  tex.colorSpace = T.SRGBColorSpace;
  return tex;
}

function makeVictoryCelebrationSystem(scene) {
  const root = new T.Group();
  root.visible = false;
  scene.add(root);

  const glowTex = buildVictoryGlowTexture();
  const haloTex = buildVictoryStarHaloTexture();

  // 1. Soft luminous ground spotlight disc (y = 0.048)
  const glowGeo = new T.CircleGeometry(2.45, 48);
  const glowMat = new T.MeshBasicMaterial({
    map: glowTex,
    color: 0xffe58f,
    transparent: true,
    opacity: 0.82,
    blending: T.AdditiveBlending,
    side: T.DoubleSide,
    depthWrite: false
  });
  const glowDisc = new T.Mesh(glowGeo, glowMat);
  glowDisc.rotation.x = -Math.PI / 2;
  glowDisc.position.y = 0.048;
  root.add(glowDisc);

  // 2. Rotating golden star-halo crest (y = 0.052)
  const haloGeo = new T.PlaneGeometry(3.45, 3.45);
  const haloMat = new T.MeshBasicMaterial({
    map: haloTex,
    color: 0xfff3c4,
    transparent: true,
    opacity: 0.92,
    blending: T.AdditiveBlending,
    side: T.DoubleSide,
    depthWrite: false
  });
  const starHalo = new T.Mesh(haloGeo, haloMat);
  starHalo.rotation.x = -Math.PI / 2;
  starHalo.position.y = 0.052;
  root.add(starHalo);

  // 3. Counter-rotating team-accent outer rune ring (y = 0.056)
  const accentGeo = new T.RingGeometry(1.52, 1.66, 64);
  const accentMat = new T.ShaderMaterial({
    transparent: true,
    depthWrite: false,
    blending: T.AdditiveBlending,
    side: T.DoubleSide,
    uniforms: {
      uColor: { value: new T.Color(0xfbbf24) },
      uOpacity: { value: 0.85 },
      uTime: { value: 0 }
    },
    vertexShader: `
      varying vec2 vPos;
      void main() {
        vPos = position.xy;
        gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
      }
    `,
    fragmentShader: `
      uniform vec3 uColor;
      uniform float uOpacity;
      uniform float uTime;
      varying vec2 vPos;
      void main() {
        float ang = atan(vPos.y, vPos.x);
        float seg = smoothstep(-0.15, 0.35, sin(ang * 8.0 - uTime * 2.4));
        float pulse = 0.72 + 0.28 * sin(uTime * 4.0 + ang * 2.0);
        float alpha = (0.28 + 0.72 * seg) * pulse * uOpacity;
        gl_FragColor = vec4(uColor, alpha);
      }
    `
  });
  const accentRing = new T.Mesh(accentGeo, accentMat);
  accentRing.rotation.x = -Math.PI / 2;
  accentRing.position.y = 0.056;
  root.add(accentRing);

  // 4. Delicate vertical championship spotlight veil
  const beamGeo = new T.CylinderGeometry(1.18, 1.66, 3.5, 32, 1, true);
  const beamMat = new T.ShaderMaterial({
    transparent: true,
    depthWrite: false,
    blending: T.AdditiveBlending,
    side: T.DoubleSide,
    uniforms: {
      uColor: { value: new T.Color(0xfde68a) },
      uOpacity: { value: 0.16 },
      uTime: { value: 0 }
    },
    vertexShader: `
      varying vec2 vUv;
      varying vec3 vNormal;
      varying vec3 vViewDir;
      void main() {
        vUv = uv;
        vec4 mvPos = modelViewMatrix * vec4(position, 1.0);
        vNormal = normalize(normalMatrix * normal);
        vViewDir = normalize(-mvPos.xyz);
        gl_Position = projectionMatrix * mvPos;
      }
    `,
    fragmentShader: `
      uniform vec3 uColor;
      uniform float uOpacity;
      uniform float uTime;
      varying vec2 vUv;
      varying vec3 vNormal;
      varying vec3 vViewDir;
      void main() {
        float vFade = smoothstep(0.0, 0.18, vUv.y) * (1.0 - smoothstep(0.32, 1.0, vUv.y));
        float fresnel = pow(abs(dot(normalize(vNormal), normalize(vViewDir))), 0.9);
        float rays = 0.78 + 0.22 * sin(vUv.x * 6.2831853 * 8.0 + uTime * 1.4);
        gl_FragColor = vec4(uColor, vFade * fresnel * rays * uOpacity);
      }
    `
  });
  const beamMesh = new T.Mesh(beamGeo, beamMat);
  beamMesh.position.y = 1.78;
  root.add(beamMesh);

  // 5. Gentle rising golden celebration sparkles
  const sparkleGeo = new T.OctahedronGeometry(0.068, 0);
  const sparkles = Array.from({ length: VICTORY_SPARKLES }, (_, k) => {
    const mat = new T.MeshBasicMaterial({
      color: 0xfde047,
      transparent: true,
      opacity: 0.9,
      blending: T.AdditiveBlending,
      depthWrite: false
    });
    const mesh = new T.Mesh(sparkleGeo, mat);
    root.add(mesh);
    return {
      mesh,
      mat,
      a0: (k / VICTORY_SPARKLES) * Math.PI * 2 + hash01(k * 53 + 7) * 0.45,
      r0: 1.05 + hash01(k * 71 + 13) * 1.15,
      vy: 0.30 + hash01(k * 97 + 19) * 0.30,
      va: (hash01(k * 131 + 29) - 0.5) * 0.95,
      p0: hash01(k * 157 + 41),
      colorKind: k % 4
    };
  });

  const goldCore = new T.Color(0xfde047);
  const goldWarm = new T.Color(0xfbbf24);
  const creamWhite = new T.Color(0xfffbeb);
  const teamTint = new T.Color();
  const teamLight = new T.Color();

  function update(sample, victoryInfo, replay) {
    if (!victoryInfo?.active || victoryInfo.winnerSeat < 0) {
      root.visible = false;
      return;
    }
    const p = sample.players?.[victoryInfo.winnerSeat];
    if (!p || !p.alive) {
      root.visible = false;
      return;
    }

    const blend = clamp(victoryInfo.blend ?? 1, 0, 1);
    const elapsed = victoryInfo.elapsed ?? 0;
    const seat = replay.seats[victoryInfo.winnerSeat];
    const teamPal = TEAM_PALETTE[(seat?.team ?? victoryInfo.winnerSeat) % TEAM_PALETTE.length];
    teamTint.setHex(teamPal.hex).lerp(goldWarm, 0.48);
    teamLight.setHex(teamPal.light);

    root.visible = true;
    root.position.set(p.x, 0, p.y);

    const breathe = 0.5 + 0.5 * Math.sin(elapsed * 2.6);
    glowDisc.scale.setScalar((0.88 + 0.14 * blend) * (0.96 + breathe * 0.08));
    glowMat.opacity = (0.64 + breathe * 0.16) * blend;
    glowMat.color.copy(goldWarm).lerp(teamLight, 0.22);

    starHalo.rotation.z = elapsed * 0.48;
    starHalo.scale.setScalar(0.75 + 0.25 * blend + breathe * 0.04);
    haloMat.opacity = (0.78 + breathe * 0.16) * blend;

    accentRing.rotation.z = -elapsed * 0.32;
    accentRing.scale.setScalar(0.82 + 0.18 * blend);
    accentMat.uniforms.uColor.value.copy(teamTint);
    accentMat.uniforms.uOpacity.value = 0.82 * blend;
    accentMat.uniforms.uTime.value = elapsed;

    beamMat.uniforms.uColor.value.copy(goldCore).lerp(teamLight, 0.28);
    beamMat.uniforms.uOpacity.value = (0.14 + breathe * 0.04) * blend;
    beamMat.uniforms.uTime.value = elapsed;

    for (let k = 0; k < sparkles.length; k++) {
      const sp = sparkles[k];
      const phase = ((sp.p0 + elapsed * sp.vy) % 1 + 1) % 1;
      const ang = sp.a0 + elapsed * sp.va;
      const rad = sp.r0 * (0.86 + 0.22 * Math.sin(phase * Math.PI));
      const y = 0.14 + phase * 2.75;
      const twinkle = Math.sin(phase * Math.PI) * (0.66 + 0.34 * Math.sin(elapsed * 7.2 + k * 2.1));
      const sc = (0.42 + 0.88 * twinkle) * blend;

      sp.mesh.visible = sc > 0.03;
      if (!sp.mesh.visible) continue;
      sp.mesh.position.set(Math.cos(ang) * rad, y, Math.sin(ang) * rad);
      sp.mesh.scale.set(sc * 0.85, sc * 1.35, sc * 0.85);
      sp.mesh.rotation.set(elapsed * 2.1 + k, elapsed * 3.0 + k * 0.7, 0);

      if (sp.colorKind === 0) sp.mat.color.copy(creamWhite);
      else if (sp.colorKind === 1) sp.mat.color.copy(goldCore);
      else if (sp.colorKind === 2) sp.mat.color.copy(goldWarm);
      else sp.mat.color.copy(teamLight);
      sp.mat.opacity = 0.92 * twinkle * blend;
    }
  }

  return {
    update,
    dispose() {
      glowGeo.dispose();
      glowMat.dispose();
      glowTex.dispose();
      haloGeo.dispose();
      haloMat.dispose();
      haloTex.dispose();
      accentGeo.dispose();
      accentMat.dispose();
      beamGeo.dispose();
      beamMat.dispose();
      sparkleGeo.dispose();
      sparkles.forEach((sp) => sp.mat.dispose());
      scene.remove(root);
    }
  };
}

// ---------------------------------------------------------------------------
// 3D Stage & Camera Orchestrator
// ---------------------------------------------------------------------------

async function createStage(containerEl, labelsEl, replay, options = {}) {
  const theme = replay.theme || THEMES.emerald_coast;
  TOON_ACTIVE = Boolean(theme.toon) && !theme.diorama;
  if (theme.stageCssBg) containerEl.style.background = theme.stageCssBg;

  const renderer = new T.WebGLRenderer({ antialias: true, preserveDrawingBuffer: true });
  renderer.setPixelRatio(Math.min(2, window.devicePixelRatio || 1));
  renderer.outputColorSpace = T.SRGBColorSpace;
  renderer.toneMapping = (theme.toon && !theme.diorama) ? T.NoToneMapping : T.ACESFilmicToneMapping;
  renderer.toneMappingExposure = theme.exposure ?? 1.08;
  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = T.PCFSoftShadowMap;
  renderer.domElement.setAttribute('aria-hidden', 'true');
  containerEl.prepend(renderer.domElement);

  const scene = new T.Scene();
  window.__chainScene = scene;  // debugging and screenshot tooling only
  const skyTex = theme.toon ? buildToonSkyTexture(theme) : buildSkyTexture(theme);
  scene.background = skyTex;
  scene.fog = new T.Fog(
    theme.fog.color,
    Math.max(theme.fog.near, replay.initialRadius * 3.0),
    Math.max(theme.fog.far, replay.initialRadius * 8.5)
  );

  // Compute exact platform bounds for tight shadow frustum & closer tabletop diorama camera
  const overviewPts = [];
  if (Array.isArray(replay.initialPlatforms) && replay.initialPlatforms.length > 0) {
    for (const pf of replay.initialPlatforms) {
      if (pf.kind === 'circle') {
        for (let k = 0; k < 16; k++) {
          const a = (k / 16) * Math.PI * 2;
          overviewPts.push([pf.x + Math.cos(a) * pf.r, 0, pf.y + Math.sin(a) * pf.r]);
        }
        overviewPts.push([pf.x, -1.2, pf.y + pf.r * 0.6]);
      } else {
        for (const sx of [-1, 1]) {
          for (const sz of [-1, 1]) {
            const lx = sx * pf.hx;
            const lz = sz * pf.hy;
            overviewPts.push([pf.x + pf.ux * lx - pf.uy * lz, 0, pf.y + pf.uy * lx + pf.ux * lz]);
          }
        }
        overviewPts.push([pf.x, -1.2, pf.y]);
      }
    }
  } else {
    for (let k = 0; k < 16; k++) {
      const a = (k / 16) * Math.PI * 2;
      overviewPts.push([Math.cos(a) * replay.initialRadius, 0, Math.sin(a) * replay.initialRadius]);
    }
    overviewPts.push([0, -1.2, replay.initialRadius * 0.6]);
  }

  let bMinX = Infinity, bMaxX = -Infinity, bMinZ = Infinity, bMaxZ = -Infinity;
  for (let i = 0; i < overviewPts.length; i++) {
    const p = overviewPts[i];
    if (p[0] < bMinX) bMinX = p[0];
    if (p[0] > bMaxX) bMaxX = p[0];
    if (p[2] < bMinZ) bMinZ = p[2];
    if (p[2] > bMaxZ) bMaxZ = p[2];
  }
  const boundsHalfSpan = Math.max(6.5, 0.5 * Math.max(bMaxX - bMinX, bMaxZ - bMinZ));

  const camScale = clamp(boundsHalfSpan / 13.5, 0.78, 1.35);
  const camera = new T.PerspectiveCamera(40, 1, 0.2, 320);
  const controls = new OrbitControls(camera, renderer.domElement);
  controls.enableDamping = false;
  controls.maxPolarAngle = Math.PI * 0.48;
  controls.minDistance = 3.5;
  controls.maxDistance = Math.max(76, boundsHalfSpan * 5.0);
  controls.enabled = false;

  // Rich 3-point tabletop diorama lighting (warm directional key + cool hemisphere fill + rim)
  const lt = theme.lights;
  scene.add(new T.HemisphereLight(lt.hemiSky, lt.hemiGround, lt.hemiIntensity));
  const sun = new T.DirectionalLight(lt.sunColor, lt.sunIntensity);
  sun.position.set(lt.sunPos[0], lt.sunPos[1], lt.sunPos[2]);
  sun.castShadow = true;
  sun.shadow.mapSize.set(2048, 2048);
  sun.shadow.bias = -0.0004;
  sun.shadow.normalBias = 0.032;
  const sRad = boundsHalfSpan + 3.2;
  Object.assign(sun.shadow.camera, {
    left: -sRad,
    right: sRad,
    top: sRad,
    bottom: -sRad,
    near: 2,
    far: 110
  });
  sun.shadow.camera.updateProjectionMatrix();
  scene.add(sun);

  if (lt.rimIntensity > 0) {
    const rimLight = new T.DirectionalLight(lt.rimColor, lt.rimIntensity);
    rimLight.position.set(lt.rimPos[0], lt.rimPos[1], lt.rimPos[2]);
    scene.add(rimLight);
  }

  const island = (theme.diorama ? buildDioramaWorld : (theme.toon ? buildToonWorld : buildSkyIslandWorld))(
    scene,
    replay.initialPlatforms,
    replay.initialRadius,
    replay.minRadius,
    replay.shrinkRate,
    replay.shrinkEndSec,
    theme,
    replay.initialPits,
    replay
  );
  const outline = (theme.toon && !theme.diorama) ? makeOutlinePass(renderer, theme) : null;
  // Obstacle looks by map order; pillars are matched by their starting position because collapsed
  // ones drop out of later frames.
  const kindsMeta = replay.meta?.obstacleKinds || {};
  CURRENT_OBSTACLE_KINDS = {
    pillars: (replay.initialPillars || []).map((p, i) => ({ x: p.x, z: p.y, kind: String(kindsMeta.pillars?.[i] || '') })),
    walls: (replay.initialWalls || []).map((_, i) => String(kindsMeta.walls?.[i] || ''))
  };
  const pillars = makePillarsManager(scene, replay.initialPillars, theme);
  const walls = makeWallsManager(scene, replay.initialWalls, replay.wallCollapseTicks, theme, replay.tickHz);
  const actors = await makeActorsSystem(scene, labelsEl, replay);
  const effects = makeEffectsSystem(scene, replay, theme);
  const victoryVfx = makeVictoryCelebrationSystem(scene);

  const viewport = { w: 1, h: 1 };
  let resizeNeeded = true;
  let dirty = true;
  let hasRenderedOnce = false;
  let lastRenderedSample = null;
  const lastLookTarget = new T.Vector3(0, 0, 0);
  const tmpCamPos = new T.Vector3();
  const tmpLookTarget = new T.Vector3();

  const observer = new ResizeObserver(() => {
    resizeNeeded = true;
    dirty = true;
  });
  observer.observe(containerEl);

  const onControlChange = () => {
    if (controls.enabled) {
      lastLookTarget.copy(controls.target);
      dirty = true;
    }
  };
  const onControlStart = () => {
    options.onUserOrbitStart?.();
  };
  controls.addEventListener('change', onControlChange);
  controls.addEventListener('start', onControlStart);

  function syncViewport() {
    viewport.w = Math.max(1, containerEl.clientWidth);
    viewport.h = Math.max(1, containerEl.clientHeight);
    camera.aspect = viewport.w / viewport.h;
    camera.updateProjectionMatrix();
    renderer.setSize(viewport.w, viewport.h, false);
    outline?.setSize(viewport.w, viewport.h, renderer.getPixelRatio());
    resizeNeeded = false;
  }

  let cachedOvAspect = -1;
  let cachedOvPose = null;
  function getOverviewPose(aspect) {
    if (cachedOvPose && Math.abs(aspect - cachedOvAspect) < 1e-4) return cachedOvPose;
    const lookX = 0.5 * (bMinX + bMaxX);
    const lookY = -0.35;
    const lookZ = 0.5 * (bMinZ + bMaxZ) + (bMaxZ - bMinZ) * 0.05;

    // Tighter elevated tabletop diorama angle (~56 deg pitch) filling ~85-88% of viewport
    const pitchRad = (56 * Math.PI) / 180;
    const dy = Math.sin(pitchRad);
    const dz = Math.cos(pitchRad);
    const fy = -dy;
    const fz = -dz;
    const uy = dz;
    const uz = -dy;
    const tanV = Math.tan((camera.fov * 0.5) * Math.PI / 180);
    const tanH = tanV * Math.max(0.35, aspect);

    const maxNdcX = 0.90;
    const maxNdcTop = 0.86;
    const minNdcBot = -0.84;

    let lo = 10;
    let hi = 110;
    for (let it = 0; it < 26; it++) {
      const mid = 0.5 * (lo + hi);
      const camX = lookX;
      const camY = lookY + dy * mid;
      const camZ = lookZ + dz * mid;
      let fits = true;
      for (let i = 0; i < overviewPts.length; i++) {
        const p = overviewPts[i];
        const vx = p[0] - camX;
        const vy = p[1] - camY;
        const vz = p[2] - camZ;
        const zc = vy * fy + vz * fz;
        if (zc <= 1.0) {
          fits = false;
          break;
        }
        const yc = vy * uy + vz * uz;
        const nx = Math.abs(vx) / (zc * tanH);
        const ny = yc / (zc * tanV);
        if (nx > maxNdcX || ny > maxNdcTop || ny < minNdcBot) {
          fits = false;
          break;
        }
      }
      if (fits) hi = mid;
      else lo = mid;
    }

    cachedOvAspect = aspect;
    cachedOvPose = {
      camX: lookX,
      camY: lookY + dy * hi,
      camZ: lookZ + dz * hi,
      lookX,
      lookY,
      lookZ
    };
    return cachedOvPose;
  }

  function applyCameraMode(mode, sample, resetFree) {
    const aspect = viewport.w / Math.max(1, viewport.h);
    if (mode === 'free') {
      if (!controls.enabled || resetFree) {
        const ov = getOverviewPose(aspect);
        camera.position.set(ov.camX, ov.camY, ov.camZ);
        controls.target.set(ov.lookX, ov.lookY, ov.lookZ);
        controls.update();
      }
      lastLookTarget.copy(controls.target);
      controls.enabled = true;
      return;
    }

    controls.enabled = false;
    const aspectScale = aspect < 1.05 ? 1.42 : (aspect < 1.38 ? 1.15 : 1.0);

    if (mode === 'follow' || mode === 'action') {
      let cx = 0;
      let cz = 0;
      let cnt = 0;
      for (const p of sample.players) {
        if (p && p.alive) {
          cx += p.x;
          cz += p.y;
          cnt++;
        }
      }
      if (cnt > 0) {
        const lim = Math.max(4.5, boundsHalfSpan * 0.48);
        cx = clamp(cx / cnt, -lim, lim);
        cz = clamp(cz / cnt, -lim, lim);
      }
      const actScale = lerp(0.92, camScale, 0.72) * aspectScale;
      camera.position.set(cx * 0.62, 13.8 * actScale, cz * 0.52 + 16.5 * actScale);
      lastLookTarget.set(cx * 0.68, 0.15, cz * 0.68);
      camera.lookAt(lastLookTarget);
      camera.updateMatrixWorld();
      return;
    }

    if (mode === 'cinematic') {
      const lookX = 0.5 * (bMinX + bMaxX);
      const lookZ = 0.5 * (bMinZ + bMaxZ);
      const orbitA = sample.sec * 0.16 + 0.55;
      const dist = boundsHalfSpan * 2.15 * aspectScale;
      camera.position.set(
        lookX + Math.sin(orbitA) * dist * 0.78,
        dist * 0.68,
        lookZ + Math.cos(orbitA) * dist * 0.78
      );
      lastLookTarget.set(lookX, -0.2, lookZ);
      camera.lookAt(lastLookTarget);
      camera.updateMatrixWorld();
      return;
    }

    // Default: 'overview' — tight ~56 deg tabletop diorama framing filling ~85-88% of viewport
    const ov = getOverviewPose(aspect);
    camera.position.set(ov.camX, ov.camY, ov.camZ);
    lastLookTarget.set(ov.lookX, ov.lookY, ov.lookZ);
    camera.lookAt(lastLookTarget);
    camera.updateMatrixWorld();
  }

  function chooseVictoryBaseAngle(sample, winnerSeat, fromPos) {
    if (winnerSeat < 0) return 0.35;
    const p = sample.players?.[winnerSeat];
    if (!p || !p.alive) return 0.35;
    const wx = p.x;
    const wz = p.y;
    const pref = fromPos
      ? clamp(Math.atan2(fromPos.x - wx, fromPos.z - wz), -0.9, 0.9) * 0.35 + 0.35
      : 0.35;
    const candidates = [pref, 0.35, -0.35, 0.85, -0.85, 1.45, -1.45, 2.2, -2.2, Math.PI];
    const pList = sample.pillars || [];
    const wList = sample.walls || [];

    for (let ci = 0; ci < candidates.length; ci++) {
      const az = candidates[ci];
      const cx = wx + Math.sin(az) * VICTORY_DIST_H;
      const cz = wz + Math.cos(az) * VICTORY_DIST_H;
      let blocked = false;

      for (let i = 0; i < pList.length; i++) {
        const pil = pList[i];
        const q = closestPointOnSegment2D(pil.x, pil.y, wx, wz, cx, cz);
        if (Math.hypot(pil.x - q.x, pil.y - q.z) < Number(pil.r ?? 1.15) + 0.75) {
          blocked = true;
          break;
        }
      }
      if (blocked) continue;

      for (let i = 0; i < wList.length; i++) {
        const w = wList[i];
        const wx1 = Number(w.x1 ?? 0);
        const wy1 = Number(w.y1 ?? 0);
        const wx2 = Number(w.x2 ?? 0);
        const wy2 = Number(w.y2 ?? 0);
        const wr = Number(w.r ?? 0.8);
        for (let s = 1; s <= 5; s++) {
          const u = s / 5;
          const rx = lerp(wx, cx, u);
          const rz = lerp(wz, cz, u);
          const q = closestPointOnSegment2D(rx, rz, wx1, wy1, wx2, wy2);
          if (Math.hypot(rx - q.x, rz - q.z) < wr + 0.65) {
            blocked = true;
            break;
          }
        }
        if (blocked) break;
      }
      if (!blocked) return az;
    }
    return 0.35;
  }

  function applyVictoryCamera(sample, victoryState) {
    const aspect = viewport.w / Math.max(1, viewport.h);
    const rawT = clamp(victoryState.elapsed / VICTORY_ZOOM_DURATION, 0, 1);
    const ease = 1 - Math.pow(1 - rawT, 3);
    const orbitElapsed = Math.max(0, victoryState.elapsed - VICTORY_ZOOM_DURATION);
    const rampT = Math.min(orbitElapsed, 0.4);
    const smoothOrbitSec = Math.max(0, orbitElapsed - 0.4) + (0.5 * rampT * rampT) / 0.4;

    const winnerSeat = victoryState.winnerSeat;
    const rawWinner = winnerSeat >= 0 ? sample.players?.[winnerSeat] : null;
    const winnerPlayer = rawWinner && rawWinner.alive ? rawWinner : null;
    let orbitAngle = victoryState.baseAngle;

    if (winnerPlayer) {
      const distScale = aspect < 1.05 ? 1.18 : 1.0;
      const distH = VICTORY_DIST_H * distScale;
      orbitAngle = victoryState.baseAngle + VICTORY_ORBIT_SPEED * smoothOrbitSec;
      tmpLookTarget.set(winnerPlayer.x, VICTORY_TARGET_Y, winnerPlayer.y);
      tmpCamPos.set(
        winnerPlayer.x + Math.sin(orbitAngle) * distH,
        VICTORY_HEIGHT * (aspect < 1.05 ? 1.08 : 1.0),
        winnerPlayer.y + Math.cos(orbitAngle) * distH
      );
    } else {
      // Draw: gentle cinematic slow-orbit pull-in over arena center
      const arenaCx = 0.5 * (bMinX + bMaxX);
      const arenaCz = 0.5 * (bMinZ + bMaxZ);
      const aspectScale = aspect < 1.05 ? 1.32 : (aspect < 1.38 ? 1.12 : 1.0);
      const drawDistH = boundsHalfSpan * 1.48 * aspectScale;
      const drawHeight = boundsHalfSpan * 1.24 * aspectScale;
      orbitAngle = victoryState.baseAngle + 0.18 * smoothOrbitSec;
      tmpLookTarget.set(arenaCx, 0.35, arenaCz);
      tmpCamPos.set(
        arenaCx + Math.sin(orbitAngle) * drawDistH,
        drawHeight,
        arenaCz + Math.cos(orbitAngle) * drawDistH
      );
    }

    if (rawT < 1 && victoryState.fromPos && victoryState.fromTarget) {
      camera.position.lerpVectors(victoryState.fromPos, tmpCamPos, ease);
      lastLookTarget.lerpVectors(victoryState.fromTarget, tmpLookTarget, ease);
    } else {
      camera.position.copy(tmpCamPos);
      lastLookTarget.copy(tmpLookTarget);
    }

    controls.target.copy(lastLookTarget);
    camera.lookAt(lastLookTarget);
    camera.updateMatrixWorld();
    // Keep OrbitControls armed so a manual drag immediately breaks out of victory camera
    controls.enabled = true;

    return {
      active: true,
      winnerSeat: winnerPlayer ? winnerSeat : -1,
      blend: ease,
      tVictory: rawT,
      elapsed: victoryState.elapsed,
      orbitAngle,
      heroFaceYaw: victoryState.baseAngle - 0.18
    };
  }

  function render(sample, cameraMode, resetFree = false, victoryState = null) {
    if (resizeNeeded) syncViewport();
    lastRenderedSample = sample;
    const shrinking = sample.arenaRadius < replay.initialRadius - 0.01;
    island.update(sample.arenaRadius, sample.sec, shrinking);
    pillars.update(sample.arenaRadius, sample.sec, shrinking, replay.shrinkRate, replay.minRadius, replay.shrinkEndSec);
    walls.update(sample.arenaRadius, sample.sec, shrinking, sample.t, replay.shrinkRate, replay.minRadius, replay.shrinkEndSec);
    let victoryInfo = null;
    if (victoryState?.active) {
      victoryInfo = applyVictoryCamera(sample, victoryState);
    } else {
      applyCameraMode(cameraMode, sample, resetFree);
    }
    actors.update(sample, camera, viewport, victoryInfo);
    effects.update(sample, victoryInfo);
    victoryVfx.update(sample, victoryInfo, replay);
    if (outline) outline.render(scene, camera);
    else renderer.render(scene, camera);
    hasRenderedOnce = true;
    dirty = false;
  }

  function checkInvariants() {
    const issues = [];
    const canvas = renderer.domElement;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const minExpectedW = Math.max(300, Math.floor(viewport.w * dpr * 0.95));
    const minExpectedH = Math.max(200, Math.floor(viewport.h * dpr * 0.95));
    const canvasSharp = Boolean(
      canvas &&
      canvas.width >= minExpectedW &&
      canvas.height >= minExpectedH &&
      !(canvas.width === 300 && canvas.height === 150)
    );
    if (!canvasSharp) {
      issues.push(`Canvas resolution ${canvas?.width}x${canvas?.height} below sharp DPR target ${minExpectedW}x${minExpectedH}`);
    }

    const vecFinite = (v) => v && Number.isFinite(v.x) && Number.isFinite(v.y) && Number.isFinite(v.z);
    let noNaNs = true;
    const checkObjFinite = (obj, label) => {
      if (!vecFinite(obj.position) || !vecFinite(obj.rotation) || !vecFinite(obj.scale)) {
        noNaNs = false;
        issues.push(`Non-finite transform on ${label}`);
      }
    };
    checkObjFinite(camera, 'camera');
    if (!vecFinite(controls.target)) {
      noNaNs = false;
      issues.push('Non-finite OrbitControls target');
    }

    let fightersGrounded = true;
    let aliveCount = 0;
    const actorList = actors.getActors();
    const samplePlayers = lastRenderedSample?.players || [];
    for (let i = 0; i < actorList.length; i++) {
      const a = actorList[i];
      const p = samplePlayers[i];
      checkObjFinite(a.root, `actor[${i}].root`);
      checkObjFinite(a.ball.group, `actor[${i}].ball`);
      if (p && p.alive) {
        aliveCount++;
        if (Math.abs(a.root.position.y) >= 0.05) {
          fightersGrounded = false;
          issues.push(`Alive fighter ${i} off ground: y=${a.root.position.y.toFixed(4)}`);
        }
      }
    }

    const cameraValid = Boolean(
      vecFinite(camera.position) &&
      vecFinite(controls.target) &&
      Number.isFinite(camera.aspect) &&
      camera.aspect > 0 &&
      camera.projectionMatrix.elements.every((n) => Number.isFinite(n))
    );
    if (!cameraValid) issues.push('Camera state or projection matrix invalid');

    return {
      ok: canvasSharp && fightersGrounded && noNaNs && cameraValid,
      checks: { canvasSharp, fightersGrounded, noNaNs, cameraValid },
      issues,
      details: {
        dpr,
        viewport: { ...viewport },
        canvas: { width: canvas.width, height: canvas.height },
        aliveCount,
        cameraPos: { x: camera.position.x, y: camera.position.y, z: camera.position.z }
      }
    };
  }

  return {
    get dirty() {
      return dirty || resizeNeeded;
    },
    markDirty() {
      dirty = true;
    },
    captureCameraPose() {
      if (resizeNeeded) syncViewport();
      if (!hasRenderedOnce) {
        const ov = getOverviewPose(viewport.w / Math.max(1, viewport.h));
        return {
          pos: new T.Vector3(ov.camX, ov.camY, ov.camZ),
          target: new T.Vector3(ov.lookX, ov.lookY, ov.lookZ)
        };
      }
      return {
        pos: camera.position.clone(),
        target: lastLookTarget.clone()
      };
    },
    chooseVictoryBaseAngle,
    getDebugInfo() {
      const canvas = renderer.domElement;
      return {
        viewport: { ...viewport },
        dpr: Math.min(2, window.devicePixelRatio || 1),
        canvasWidth: canvas.width,
        canvasHeight: canvas.height,
        characters: actors.getActors().map((a, i) => ({
          character: replay.seats[i].character,
          animated: a.rig.hasClips
        })),
        aliveCount: (lastRenderedSample?.players || []).filter((p) => p && p.alive).length
      };
    },
    checkInvariants,
    render,
    dispose() {
      observer.disconnect();
      controls.removeEventListener('change', onControlChange);
      controls.removeEventListener('start', onControlStart);
      controls.dispose();
      island.dispose();
      outline?.dispose();
      pillars.dispose();
      walls.dispose();
      actors.dispose();
      effects.dispose();
      victoryVfx.dispose();
      skyTex.dispose();
      renderer.dispose();
      renderer.domElement.remove();
    }
  };
}

// ---------------------------------------------------------------------------
// HUD & Playback Controller
// ---------------------------------------------------------------------------

function normalizeCameraMode(raw) {
  const m = String(raw || '').trim().toLowerCase();
  if (m === 'action') return 'follow';
  if (['overview', 'follow', 'cinematic', 'free'].includes(m)) return m;
  return 'overview';
}

let replay = null;
let stage = null;
let currentTick = 0;
let playing = false;
let cameraMode = normalizeCameraMode(query.get('cam') || query.get('camera') || 'overview');
let lastFrameMs = performance.now();
let rafId = 0;
let resetFreeCamera = false;

let seatCardRefs = [];
let feedCacheKey = '';

const victory = {
  active: false,
  dismissed: false,
  frozen: false,
  winnerSeat: -1,
  elapsed: 0,
  baseAngle: 0.35,
  fromPos: null,
  fromTarget: null
};

function resolveWinnerSeat(rep) {
  const raw = rep?.result?.winner;
  if (raw === null || raw === undefined || raw === '') return -1;
  const idx = Number(raw);
  if (!Number.isInteger(idx) || idx < 0 || idx >= (rep?.seats?.length || 0)) return -1;
  return idx;
}

function exitVictory({ dismiss = false } = {}) {
  const wasActive = victory.active;
  victory.active = false;
  victory.elapsed = 0;
  victory.frozen = false;
  victory.fromPos = null;
  victory.fromTarget = null;
  if (dismiss) victory.dismissed = true;
  else victory.dismissed = false;
  const outcomeEl = $('outcome');
  if (outcomeEl) outcomeEl.hidden = true;
  if (wasActive && stage) stage.markDirty();
}

function activateVictory({ instant = false, freeze = false } = {}) {
  if (!replay || !stage) return;
  const winnerSeat = resolveWinnerSeat(replay);
  const endSample = replay.sampleAt(replay.maxTick);
  const captured = instant ? null : stage.captureCameraPose();
  victory.winnerSeat = winnerSeat;
  victory.fromPos = captured ? captured.pos : null;
  victory.fromTarget = captured ? captured.target : null;
  victory.baseAngle = stage.chooseVictoryBaseAngle(endSample, winnerSeat, victory.fromPos);
  victory.elapsed = instant ? VICTORY_ZOOM_DURATION : 0;
  victory.frozen = Boolean(freeze || preferStill);
  victory.dismissed = false;
  victory.active = true;
  const outcomeEl = $('outcome');
  if (outcomeEl) outcomeEl.hidden = false;
  stage.markDirty();
}

function triggerVictoryShowcase(opts = {}) {
  if (!replay || !stage) return { ok: false, active: false };
  const animate = Boolean(opts?.animate);
  const freeze = Boolean(opts?.freeze);
  currentTick = replay.maxTick;
  setPlaying(false);
  victory.dismissed = false;
  activateVictory({ instant: !animate, freeze });
  renderCurrent();
  return {
    ok: true,
    active: victory.active,
    winnerSeat: victory.winnerSeat,
    tVictory: clamp(victory.elapsed / VICTORY_ZOOM_DURATION, 0, 1),
    elapsed: victory.elapsed,
    baseAngle: victory.baseAngle
  };
}

function buildScoreboard(rep) {
  const board = $('scoreboard');
  board.replaceChildren();
  seatCardRefs = rep.seats.map((seat, i) => {
    const teamColor = TEAM_PALETTE[seat.team % TEAM_PALETTE.length];
    const card = document.createElement('div');
    card.className = 'seat-card';
    card.style.setProperty('--team', teamColor.fill);
    card.dataset.alive = 'true';

    const head = document.createElement('div');
    head.className = 'seat-head';
    const nameEl = document.createElement('span');
    nameEl.className = 'seat-name';
    nameEl.textContent = seat.label;
    const killsEl = document.createElement('span');
    killsEl.className = 'seat-kills';
    killsEl.textContent = '⚔ 0';
    head.append(nameEl, killsEl);

    const bars = document.createElement('div');
    bars.className = 'seat-bars';

    const hpRow = document.createElement('div');
    hpRow.className = 'bar-row';
    const hpTrack = document.createElement('div');
    hpTrack.className = 'bar-track';
    const hpFill = document.createElement('div');
    hpFill.className = 'bar-fill hp';
    hpTrack.append(hpFill);
    const hpVal = document.createElement('span');
    hpVal.className = 'bar-val';
    hpRow.append(hpTrack, hpVal);

    const stamRow = document.createElement('div');
    stamRow.className = 'bar-row';
    const stamTrack = document.createElement('div');
    stamTrack.className = 'bar-track';
    const stamFill = document.createElement('div');
    stamFill.className = 'bar-fill stam';
    stamTrack.append(stamFill);
    const stamVal = document.createElement('span');
    stamVal.className = 'bar-val';
    stamRow.append(stamTrack, stamVal);

    bars.append(hpRow, stamRow);

    const foot = document.createElement('div');
    foot.className = 'seat-foot';
    const badgesEl = document.createElement('div');
    badgesEl.className = 'seat-badges';
    const charEl = document.createElement('span');
    charEl.className = 'seat-char';
    charEl.textContent = seat.character;
    foot.append(badgesEl, charEl);

    card.append(head, bars, foot);
    board.append(card);

    return { card, killsEl, hpFill, hpVal, stamFill, stamVal, badgesEl, badgeKey: '' };
  });
}

function buildTimelineMarks(rep) {
  const span = Math.max(1, rep.maxTick - rep.minTick);
  const frag = document.createDocumentFragment();
  for (const ev of rep.events) {
    const meta = EVENT_META[ev.type];
    if (!meta || meta.timeline === false) continue;
    const m = document.createElement('span');
    m.className = 'mark';
    m.style.left = `${((ev.tick - rep.minTick) / span) * 100}%`;
    m.style.setProperty('--mark', meta.color);
    m.setAttribute('aria-hidden', 'true');
    frag.append(m);
  }
  $('marks').replaceChildren(frag);
}

function updateHUD(sample) {
  // Seat cards
  for (let i = 0; i < seatCardRefs.length; i++) {
    const ref = seatCardRefs[i];
    const p = sample.players[i];
    if (!p) continue;
    ref.card.dataset.alive = p.alive ? 'true' : 'false';
    ref.killsEl.textContent = `⚔ ${p.kills}`;

    const hpRatio = clamp(p.hp / replay.maxHp, 0, 1);
    ref.hpFill.style.width = `${hpRatio * 100}%`;
    ref.hpFill.dataset.low = hpRatio <= 0.5 && hpRatio > 0.25 ? 'true' : 'false';
    ref.hpFill.dataset.critical = hpRatio <= 0.25 ? 'true' : 'false';
    ref.hpVal.textContent = `${Math.ceil(p.hp)}`;

    const stamRatio = clamp(p.stamina / replay.maxStamina, 0, 1);
    ref.stamFill.style.width = `${stamRatio * 100}%`;
    ref.stamVal.textContent = `${Math.round(p.stamina)}`;

    const badges = [];
    if (!p.alive) {
      badges.push({ state: 'ko', text: CAUSE_LABELS[p.cause] || '已出局' });
    } else {
      if (p.embed !== 'air') {
        if (p.extract > 0) {
          const pct = Math.max(1, Math.round(clamp(p.extract, 0, 1) * 100));
          badges.push({ state: 'extract', text: `拔锤 ${pct}%` });
        } else if (p.reel > 0.05) {
          badges.push({ state: 'grapple', text: '钩爪' });
        } else if (p.embed === 'ground') {
          badges.push({ state: 'embed-ground', text: '嵌地' });
        } else if (p.embed === 'pillar') {
          badges.push({ state: 'embed-pillar', text: '卡柱' });
        } else if (p.embed === 'wall') {
          badges.push({ state: 'embed-wall', text: '卡墙' });
        }
      } else if (p.reel > 0.08) {
        badges.push(p.stance > 0.5
          ? { state: 'reel-recall', text: '收链' }
          : { state: 'reel-slingshot', text: '弹弓' });
      }
      if (p.whip > 0.1) badges.push({ state: 'whip', text: '甩锤' });
      if (p.stance > 0.5) badges.push({ state: 'stance', text: '扎马步' });
      if (p.slipping) badges.push({ state: 'slip', text: '打滑' });
      if (!badges.length) badges.push({ state: 'ok', text: '灵活移动' });
    }
    const bKey = badges.map((b) => `${b.state}:${b.text}`).join('|');
    if (bKey !== ref.badgeKey) {
      ref.badgeKey = bKey;
      ref.badgesEl.replaceChildren(...badges.map((b) => {
        const el = document.createElement('span');
        el.className = 'seat-badge';
        el.dataset.state = b.state;
        el.textContent = b.text;
        return el;
      }));
    }
  }

  // Arena collapse status pill
  const shrinking = sample.arenaRadius < replay.initialRadius - 0.01;
  const arenaPill = $('arena-status');
  arenaPill.dataset.shrinking = shrinking ? 'true' : 'false';
  $('arena-radius-text').textContent = shrinking
    ? `地图塌陷中 · 半径 ${sample.arenaRadius.toFixed(1)}m`
    : `擂台半径 ${sample.arenaRadius.toFixed(1)}m`;

  // Battle feed (aggregate simultaneous pillar_collapse / wall_collapse waves so they never crowd out combat/KO rows)
  const mergedFeed = [];
  for (const ev of sample.recentFeed) {
    if (!EVENT_META[ev.type]) continue;
    if (ev.type === 'pillar_collapse' || ev.type === 'wall_collapse') {
      const prev = mergedFeed[mergedFeed.length - 1];
      if (prev && prev.type === ev.type && Math.abs(ev.tick - prev.tick) <= 2) {
        prev.count = (prev.count || 1) + 1;
        prev.tick = ev.tick;
      } else {
        mergedFeed.push({ ...ev, count: 1 });
      }
    } else {
      mergedFeed.push(ev);
    }
  }
  const feedEvents = mergedFeed.slice(-3).reverse();
  const fKey = feedEvents.map((e) => `${e.tick}:${e.type}:${e.actor}:${e.target}:${e.count || 1}`).join('|');
  if (fKey !== feedCacheKey) {
    feedCacheKey = fKey;
    const frag = document.createDocumentFragment();
    for (const ev of feedEvents) {
      const meta = EVENT_META[ev.type];
      const row = document.createElement('div');
      row.className = 'feed-entry';
      row.style.setProperty('--ev-color', meta.color);

      const text = document.createElement('span');
      const actorName = ev.actor >= 0 ? (replay.seats[ev.actor]?.label || `席位${ev.actor + 1}`) : '';
      const targetName = ev.target >= 0 ? (replay.seats[ev.target]?.label || `席位${ev.target + 1}`) : '';
      if (ev.type === 'ko') {
        const causeText = CAUSE_LABELS[ev.cause] || '淘汰';
        text.textContent = actorName && ev.actor !== ev.target
          ? `${actorName} 淘汰 ${targetName}（${causeText}）`
          : `${targetName} ${causeText}`;
      } else if (ev.type === 'wall_hit') {
        text.textContent = `${targetName} 撞墙 −${Math.round(ev.value)}`;
      } else if (ev.type === 'ball_clash') {
        text.textContent = `${actorName} ⚔ ${targetName} 铁球对撞`;
      } else if (ev.type === 'ball_embed') {
        text.textContent = ev.cause === 'wall'
          ? `${actorName} 铁球卡墙`
          : (ev.cause === 'pillar' ? `${actorName} 铁球卡柱` : `${actorName} 铁球嵌地`);
      } else if (ev.type === 'ball_extract') {
        text.textContent = `${actorName} 拔出铁球`;
      } else if (ev.type === 'extract_interrupt') {
        text.textContent = `${actorName} 打断 ${targetName} 拔锤`;
      } else if (ev.type === 'pillar_collapse') {
        text.textContent = (ev.count || 1) > 1 ? `外圈石柱崩塌 ×${ev.count}` : '外圈石柱崩塌坠落';
      } else if (ev.type === 'wall_collapse') {
        text.textContent = (ev.count || 1) > 1 ? `外圈石墙崩塌 ×${ev.count}` : '外圈石墙崩塌坠落';
      } else {
        text.textContent = `${actorName} 命中 ${targetName} −${Math.round(ev.value)}`;
      }

      const time = document.createElement('small');
      time.textContent = formatClock(ev.tick / replay.tickHz);
      row.append(text, time);
      frag.append(row);
    }
    $('feed').replaceChildren(frag);
  }

  // Seek bar & clock
  const elapsedSec = (sample.t - replay.minTick) / replay.tickHz;
  const totalTicks = Math.max(1, replay.maxTick - replay.minTick);
  const slider = $('seek');
  slider.value = String(elapsedSec);
  slider.style.setProperty('--elapsed', `${((sample.t - replay.minTick) / totalTicks) * 100}%`);
  $('clock').textContent = formatClock(elapsedSec);
  $('tick-readout').textContent = `Tick ${Math.round(sample.t)} / ${replay.maxTick}`;

  // Compact bottom-left Victory Ribbon (only visible while victory showcase is active)
  $('outcome').hidden = !victory.active;
}

function setPlaying(value) {
  playing = Boolean(value && replay && replay.maxTick > replay.minTick);
  const playBtn = $('play');
  playBtn.setAttribute('aria-label', playing ? '暂停' : (currentTick >= replay?.maxTick ? '重播' : '播放'));
  playBtn.firstElementChild.textContent = playing ? 'Ⅱ' : '▶';
}

function seekTick(t, pause = false, opts = {}) {
  if (!replay) return;
  currentTick = clamp(t, replay.minTick, replay.maxTick);
  if (pause) setPlaying(false);
  const maxSec = (replay.maxTick - replay.minTick) / replay.tickHz;
  const curSec = (currentTick - replay.minTick) / replay.tickHz;
  if (curSec < maxSec - 0.001) {
    exitVictory({ dismiss: false });
  } else if (curSec >= maxSec - 0.001 && !victory.active && !victory.dismissed) {
    activateVictory({
      instant: Boolean(opts?.instantVictory),
      freeze: Boolean(opts?.freezeVictory)
    });
  }
  renderCurrent();
}

function renderCurrent() {
  if (!replay || !stage) return;
  const sample = replay.sampleAt(currentTick);
  updateHUD(sample);
  stage.render(sample, cameraMode, resetFreeCamera, victory);
  resetFreeCamera = false;
}

function loop(now) {
  rafId = requestAnimationFrame(loop);
  const dt = clamp((now - lastFrameMs) / 1000, 0, 0.1);
  lastFrameMs = now;
  if (!replay || !stage) return;

  if (playing) {
    const speed = Number($('speed').value) || 1;
    currentTick = Math.min(replay.maxTick, currentTick + dt * speed * replay.tickHz);
    const maxSec = (replay.maxTick - replay.minTick) / replay.tickHz;
    const curSec = (currentTick - replay.minTick) / replay.tickHz;
    if (curSec >= maxSec - 0.001) {
      currentTick = replay.maxTick;
      setPlaying(false);
      if (!victory.active && !victory.dismissed) {
        activateVictory({ instant: false, freeze: false });
      }
    }
    renderCurrent();
  } else if (victory.active && !victory.frozen) {
    victory.elapsed += dt;
    renderCurrent();
  } else if (stage.dirty) {
    renderCurrent();
  }
}

async function startReplay(doc) {
  const next = normalizeReplay(doc);
  cancelAnimationFrame(rafId);
  setPlaying(false);
  exitVictory({ dismiss: false });
  stage?.dispose();
  stage = null;
  replay = null;
  $('labels').replaceChildren();

  tell('正在加载 3D 擂台与角色模型…');
  const nextStage = await createStage($('stage'), $('labels'), next, {
    onUserOrbitStart() {
      if (!victory.active) return;
      exitVictory({ dismiss: true });
      cameraMode = 'free';
      if ($('camera')) $('camera').value = 'free';
      resetFreeCamera = false;
      stage?.markDirty();
    }
  });
  replay = next;
  stage = nextStage;
  feedCacheKey = '';

  const seed = next.meta?.seed ?? doc.seed ?? '-';
  const venueLabel = next.mapName || '3D 确定性回放';
  $('venue').textContent = `${venueLabel} · Seed ${seed} · ${next.tickHz} Hz`;

  buildScoreboard(next);
  buildTimelineMarks(next);

  const durationSec = (next.maxTick - next.minTick) / next.tickHz;
  $('seek').max = String(durationSec);
  $('duration').textContent = formatClock(durationSec);

  // Compact bottom-left Victory Ribbon content
  const winnerSeat = resolveWinnerSeat(next);
  const endScores = next.result?.scores || {};
  const lastFrame = next.frames.at(-1);
  const outcomeEl = $('outcome');
  if (winnerSeat < 0) {
    $('victory-icon').textContent = '🤝';
    $('winner').textContent = '平局';
    outcomeEl.style.setProperty('--victory-accent', '#94a3b8');
    outcomeEl.dataset.draw = 'true';
    const totalKills = (lastFrame?.players || []).reduce((acc, p) => acc + Number(p?.kills ?? 0), 0);
    const allScores = next.seats.map((s) => Number(endScores[String(s.seat)] ?? endScores[s.seat] ?? lastFrame?.scores?.[s.seat] ?? 0));
    const topScore = allScores.length ? Math.max(...allScores) : 0;
    $('final-scores').textContent = `${totalKills} 击杀 · 最高分 ${(100 * topScore).toFixed(2)} · 用时 ${durationSec.toFixed(1)}s`;
  } else {
    const winSeatObj = next.seats[winnerSeat];
    const teamColor = TEAM_PALETTE[(winSeatObj.team ?? winnerSeat) % TEAM_PALETTE.length];
    const winnerKills = Number(lastFrame?.players?.[winnerSeat]?.kills ?? 0);
    const winnerScore = Number(
      endScores[String(winnerSeat)] ?? endScores[winnerSeat] ?? lastFrame?.scores?.[winnerSeat] ?? 0
    );
    $('victory-icon').textContent = '🏆';
    $('winner').textContent = winSeatObj.label;
    outcomeEl.style.setProperty('--victory-accent', teamColor.fill);
    outcomeEl.dataset.draw = 'false';
    $('final-scores').textContent = `${winnerKills} 击杀 · 得分 ${(100 * winnerScore).toFixed(2)} · 用时 ${durationSec.toFixed(1)}s`;
  }

  cameraMode = normalizeCameraMode(cameraMode);
  $('camera').value = cameraMode;

  for (const id of ['scoreboard', 'stage-tools', 'transport', 'legend']) {
    $(id).hidden = false;
  }
  tell('');

  // ?victory=1 jumps straight to final frame & deterministic zoomed-in Victory Close-Up (t_victory = 1.0)
  const wantVictory = query.get('victory') === '1' || query.get('victory') === 'true';
  if (wantVictory) {
    triggerVictoryShowcase({
      animate: false,
      freeze: query.get('paused') === '1'
    });
  } else {
    // Initial tick from URL (?tick= or #tick= or ?time=)
    const hashTick = /^#tick=([0-9.]+)/.exec(location.hash)?.[1];
    const initialTick = query.has('tick')
      ? Number(query.get('tick'))
      : (hashTick !== undefined ? Number(hashTick) : (Number(query.get('time')) || 0) * next.tickHz);

    const isPausedParam = query.get('paused') === '1';
    seekTick(initialTick || next.minTick, isPausedParam, {
      freezeVictory: isPausedParam,
      instantVictory: isPausedParam
    });
    const autoPlay = !isPausedParam && !preferStill && !query.has('tick') && hashTick === undefined;
    setPlaying(autoPlay && currentTick < next.maxTick);
  }

  lastFrameMs = performance.now();
  rafId = requestAnimationFrame(loop);
}

// ---------------------------------------------------------------------------
// UI event wiring
$('file').addEventListener('change', async (ev) => {
  const file = ev.target.files?.[0];
  ev.target.value = '';
  if (!file) return;
  $('file').disabled = true;
  try {
    await startReplay(JSON.parse(await file.text()));
  } catch (err) {
    tell(err instanceof SyntaxError ? '无法解析回放 JSON 文件。' : (err.message || String(err)));
  } finally {
    $('file').disabled = false;
  }
});

const stageEl = $('stage');
stageEl.addEventListener('dragover', (ev) => {
  ev.preventDefault();
  stageEl.dataset.dragover = 'true';
});
stageEl.addEventListener('dragleave', () => {
  stageEl.dataset.dragover = 'false';
});
stageEl.addEventListener('drop', async (ev) => {
  ev.preventDefault();
  stageEl.dataset.dragover = 'false';
  const file = ev.dataTransfer?.files?.[0];
  if (!file) return;
  try {
    await startReplay(JSON.parse(await file.text()));
  } catch (err) {
    tell(err instanceof SyntaxError ? '无法解析拖入的 JSON 文件。' : (err.message || String(err)));
  }
});

$('play').addEventListener('click', () => {
  if (!replay) return;
  if (!playing && currentTick >= replay.maxTick) {
    exitVictory({ dismiss: false });
    seekTick(replay.minTick);
  }
  setPlaying(!playing);
});

$('victory-replay')?.addEventListener('click', () => {
  if (!replay) return;
  exitVictory({ dismiss: false });
  seekTick(replay.minTick);
  setPlaying(true);
});

$('back').addEventListener('click', () => {
  if (replay) seekTick(currentTick - 5 * replay.tickHz);
});

$('forward').addEventListener('click', () => {
  if (replay) seekTick(currentTick + 5 * replay.tickHz);
});

$('seek').addEventListener('input', () => {
  if (!replay) return;
  const sec = Number($('seek').value) || 0;
  seekTick(replay.minTick + sec * replay.tickHz, true);
});

$('camera').addEventListener('change', () => {
  exitVictory({ dismiss: true });
  cameraMode = $('camera').value;
  resetFreeCamera = cameraMode === 'free';
  if (replay) renderCurrent();
});

window.addEventListener('keydown', (ev) => {
  if (!replay || ev.altKey || ev.ctrlKey || ev.metaKey || /^(BUTTON|INPUT|SELECT)$/.test(ev.target.tagName)) {
    return;
  }
  if (ev.code === 'Space') {
    ev.preventDefault();
    $('play').click();
  } else if (ev.key === 'ArrowLeft') {
    ev.preventDefault();
    seekTick(currentTick - 5 * replay.tickHz);
  } else if (ev.key === 'ArrowRight') {
    ev.preventDefault();
    seekTick(currentTick + 5 * replay.tickHz);
  }
});

window.addEventListener('hashchange', () => {
  const m = /^#tick=([0-9.]+)/.exec(location.hash);
  if (m && replay) {
    seekTick(Number(m[1]), true);
  }
});

// Deterministic controls for local replay checks.
window.__chainReplay = {
  seekTick: (t) => seekTick(t, true, { freezeVictory: true, instantVictory: true }),
  getState: () => (replay ? { tick: currentTick, minTick: replay.minTick, maxTick: replay.maxTick, tickHz: replay.tickHz } : null)
};

window.__debug = {
  setTick(t) {
    seekTick(Number(t) || 0, true, { freezeVictory: true, instantVictory: true });
    return { tick: currentTick };
  },
  pause() {
    setPlaying(false);
    if (victory.active) victory.frozen = true;
    renderCurrent();
    return { playing, victoryFrozen: victory.frozen };
  },
  play() {
    if (victory.active) victory.frozen = false;
    setPlaying(true);
    return { playing };
  },
  setCam(mode) {
    exitVictory({ dismiss: true });
    cameraMode = normalizeCameraMode(mode);
    if ($('camera')) $('camera').value = cameraMode;
    resetFreeCamera = cameraMode === 'free';
    renderCurrent();
    return { cameraMode };
  },
  triggerVictory(opts = {}) {
    return triggerVictoryShowcase(opts);
  },
  getInfo() {
    const stageInfo = stage?.getDebugInfo?.() || {};
    return {
      loaded: Boolean(replay && stage),
      tick: currentTick,
      minTick: replay?.minTick ?? 0,
      maxTick: replay?.maxTick ?? 0,
      tickHz: replay?.tickHz ?? 20,
      playing,
      cameraMode,
      victory: {
        active: victory.active,
        dismissed: victory.dismissed,
        frozen: victory.frozen,
        winnerSeat: victory.winnerSeat,
        tVictory: clamp(victory.elapsed / VICTORY_ZOOM_DURATION, 0, 1),
        elapsed: victory.elapsed
      },
      mapName: replay?.mapName ?? '',
      theme: replay?.theme?.key ?? '',
      pitCount: replay?.initialPits?.length ?? 0,
      platformCount: replay?.initialPlatforms?.length ?? 0,
      pillarCount: replay?.initialPillars?.length ?? 0,
      wallCount: replay?.initialWalls?.length ?? 0,
      ...stageInfo
    };
  },
  checkInvariants() {
    if (!replay || !stage) {
      return {
        ok: false,
        checks: { canvasSharp: false, fightersGrounded: false, noNaNs: false, cameraValid: false },
        issues: ['Replay stage not yet loaded']
      };
    }
    return stage.checkInvariants();
  }
};

// Auto-load a local match when launched from the arena.
const replayURL = query.get('replay') || query.get('file');
if (replayURL) {
  $('file').disabled = true;
  tell('正在读取对局回放…');
  (async () => {
    const url = new URL(replayURL, location.href);
    if (url.origin !== location.origin || !url.pathname.startsWith('/output/') || !url.pathname.endsWith('.json')) {
      throw new Error('请选择本机对战记录，或使用「打开回放」载入 JSON。');
    }
    const res = await fetch(url);
    if (!res.ok) throw new Error(`无法读取回放文件 (${res.status})。`);
    await startReplay(await res.json());
  })()
    .catch((err) => {
      tell(err.message || String(err));
      console.error(err);
    })
    .finally(() => {
      $('file').disabled = false;
    });
}
