import {MathUtils} from "three";
import {OrbitControls} from "./three/OrbitControls.js";
import {createScene, loadParts} from "./native3d.js";

const $ = id => document.getElementById(id);
const canvas = $("canvas"), overlay = $("overlay");
const controls = ["first","prev","play","next","last","speed","seek","full"]
  .map($).concat([...document.querySelectorAll("[data-view]")]);
const params = new URLSearchParams(location.search);
const teamNames = ["青方","橙方"];
const maps = {
  cross:"十字路口", pillars:"石柱阵", corridor:"双廊", diamond:"菱形广场",
  gates:"闸门", islands:"孤岛", corners:"四角工厂", ring:"圆环",
  lanes:"平行车道", bunker:"堡垒", open:"旷野", grid:"网格"
};
const MAX_BYTES = 64 * 1024 * 1024;
const formatError = () => Error("回放格式不兼容或对局数据不完整。");
const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
const seat = i => Number.isInteger(i) && i >= 0 && i < 4;
const coord = n => Number.isFinite(n) && Math.abs(n) <= 1000;
const position = p => Array.isArray(p) && p.length >= 2 && p.length <= 5 && p.every(coord);
let globe, orbit, library, replay, queued, reading = 0;
let tick = 0, last = 0, playing = false, panelAt = -1, view = "oblique";
let retainedGeometry = new Set(), retainedMaterials = new Set();

function checked(doc) {
  const {header,frames,result} = doc || {};
  const stage = header?.stage;
  const dimension = n => Number.isFinite(n) && n > 0 && n <= 120;
  const catalog = header?.rules?.parts;
  const loadouts = frames?.[0]?.players?.map((p,i) => p?.loadout || header.loadouts?.[i]);
  const hasParts = loadout => loadout && ["light","heavy"].includes(loadout.chassis) &&
    ["weapon","melee","module","booster","generator"].every(group =>
      typeof loadout[group] === "string" && Object.hasOwn(catalog[group] || {},loadout[group]));
  if (!stage || !dimension(stage.width) || !dimension(stage.height) || !catalog ||
      !Array.isArray(stage.cover ?? []) || (stage.cover ?? []).length > 128 ||
      (stage.cover ?? []).some(c => !c || !coord(c.x) || !coord(c.y) || !dimension(c.width) || !dimension(c.height)) ||
      !Array.isArray(stage.pickups ?? []) || (stage.pickups ?? []).length > 128 ||
      (stage.pickups ?? []).some(p => !p || !coord(p.x) || !coord(p.y)) ||
      !Array.isArray(header.names) || header.names.length !== 4 || !header.names.every(n => typeof n === "string") ||
      !Number.isInteger(header.tick_rate) || header.tick_rate < 1 || header.tick_rate > 120 ||
      !Array.isArray(frames) || !frames.length || frames.length > 2001 ||
      !loadouts || loadouts.length !== 4 || !loadouts.every(hasParts) ||
      !result || ![null,0,1].includes(result.winner_team) ||
      ![result.kills,result.score].every(row => Array.isArray(row) && row.length === 4 && row.every(Number.isFinite)))
    throw formatError();
  const player = p => p && coord(p.x) && coord(p.y) && Number.isFinite(p.hp) && Number.isFinite(p.max_hp);
  const event = (e, before, now) => typeof e?.type === "string" && Number.isInteger(e.tick) &&
    e.tick >= before && e.tick <= now &&
    (e.type !== "out" || (seat(e.seat) && (e.attacker == null || seat(e.attacker))));
  let before = 0;
  for (const [i,f] of frames.entries()) {
    if (!f || !Number.isInteger(f.tick) || f.tick > 24000 || (i === 0 ? f.tick !== 0 : f.tick <= before) ||
        !Array.isArray(f.players) || f.players.length !== 4 || !f.players.every(player) ||
        !Array.isArray(f.ticks ?? []) || (f.ticks ?? []).length !== f.tick-before ||
        (f.ticks ?? []).some(s => !Array.isArray(s?.p) || s.p.length !== 4 ||
          !s.p.every(p => p === null || position(p)) || !Array.isArray(s.s) || s.s.length > 256) ||
        !Array.isArray(f.shots ?? []) || (f.shots ?? []).length > 256 ||
        !Array.isArray(f.events ?? []) || (f.events ?? []).length > 1024 ||
        !(f.events ?? []).every(e => event(e,before,f.tick)))
      throw formatError();
    before = f.tick;
  }
  return {
    header:{...header, names:header.names.map(n => n.slice(0,90)),
      mech_names:Array.isArray(header.mech_names) ? header.mech_names.slice(0,4)
        .map(n => typeof n === "string" ? n.slice(0,90) : "") : [],
      skinKeys:Array.isArray(header.skinKeys) && header.skinKeys.length === 4 ?
        header.skinKeys.map(key => typeof key === "string" && Object.hasOwn(library.skins,key) ? key : "") : null},
    frames,result
  };
}

function status(message) {
  $("notice").textContent = message;
  $("notice").hidden = !message;
}
function ready(value) {
  controls.forEach(button => { button.disabled = !value; });
  $("sidebar").hidden = !value;
}
function stamp(t) {
  const tenths = Math.round(Math.max(0,t / globe.replay.rate) * 10);
  return String(Math.floor(tenths/600)).padStart(2,"0") + ":" + ((tenths%600)/10).toFixed(1).padStart(4,"0");
}

function redraw() {
  queued ??= requestAnimationFrame(paint);
}
function setPlaying(value) {
  playing = value;
  last = performance.now();
  $("play").textContent = playing ? "暂停" : replay && tick === globe.replay.end ? "重播" : "播放";
  redraw();
}
function seek(to) {
  tick = clamp(to,0,globe.replay.end);
  setPlaying(false);
}
function toggle() {
  if (tick >= globe.replay.end && !playing) tick = 0;
  setPlaying(!playing);
}

function fit(mode = view) {
  if (!replay) return;
  view = mode;
  for (const button of document.querySelectorAll("[data-view]"))
    button.setAttribute("aria-pressed",String(button.dataset.view === mode));
  const {stage} = globe.replay, {camera} = globe;
  const elevation = MathUtils.degToRad(mode === "top" ? 89.9 : 55);
  const tangent = Math.tan(MathUtils.degToRad(camera.fov/2));
  const w = stage.width/2+.75, h = stage.height/2+.65;
  const distance = Math.max(w/(tangent*camera.aspect),h*Math.sin(elevation)/tangent)
    + h*Math.cos(elevation)+.8;
  orbit.target.set(0,0,0);
  camera.position.set(0,distance*Math.sin(elevation),distance*Math.cos(elevation));
  orbit.maxDistance = Math.max(115,distance*1.7);
  orbit.update();
  redraw();
}
function resize() {
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h || !globe) return;
  globe.renderer.setSize(w,h,false);
  overlay.width = Math.round(w*(devicePixelRatio || 1));
  overlay.height = Math.round(h*(devicePixelRatio || 1));
  globe.camera.aspect = w/h;
  globe.camera.updateProjectionMatrix();
  if (view) fit(view);
  else redraw();
}

function disposeArena() {
  const geometries = new Set(), materials = new Set();
  globe.world.traverse(node => {
    if (node.geometry && !retainedGeometry.has(node.geometry)) geometries.add(node.geometry);
    for (const material of Array.isArray(node.material) ? node.material : [node.material])
      if (material && !retainedMaterials.has(material)) materials.add(material);
  });
  for (const geometry of geometries) geometry.dispose();
  for (const material of materials) {
    material.alphaMap?.dispose();
    material.dispose();
  }
}

function open(data) {
  const next = checked(data);
  setPlaying(false);
  if (replay) disposeArena();
  globe.load(next,true,false);
  replay = next;
  tick = 0;
  panelAt = -1;
  $("seek").max = globe.replay.end;
  const h = replay.header;
  $("meta").textContent = [
    "第一期 · 2 对 2", Object.hasOwn(maps,h.stage.map) ? maps[h.stage.map] : "",
    Number.isInteger(h.seed) ? "种子 " + h.seed : "",
    typeof h.rules.version === "string" ? h.rules.version.slice(0,28) : ""
  ].filter(Boolean).join(" · ");
  markers();
  setResult();
  ready(true);
  status("");
  resize();
  fit(params.get("view") === "top" ? "top" : "oblique");
  seek(params.has("tick") ? Math.floor(Number(params.get("tick")) || 0) : 0);
}

function markers() {
  const buttons = [];
  for (const [i,e] of globe.replay.events.filter(e => e.type === "out").entries()) {
    const button = document.createElement("button"), time = document.createElement("time");
    time.textContent = stamp(e.tick);
    button.append("第 " + (i+1) + " 次击毁 · " + globe.replay.names[e.seat],time);
    button.onclick = () => seek(e.tick);
    buttons.push(button);
  }
  const end = document.createElement("button");
  end.textContent = "终局 · " + stamp(globe.replay.end);
  end.onclick = () => seek(globe.replay.end);
  $("markers").replaceChildren(...buttons,end);
}
function setResult() {
  const {kills,score,winner_team:winner} = replay.result;
  const counts = [0,0];
  globe.replay.teamOf.forEach((team,i) => { counts[team] += kills[i]; });
  const result = $("result"), detail = document.createElement("small");
  detail.textContent = "击毁数 " + counts.join(" ∶ ") + " · 席位得分 " + score.join(" ∶ ");
  result.replaceChildren(winner == null ? "平局" : teamNames[winner] + "获胜",detail);
}

function panels(now) {
  $("roster").innerHTML = globe.roster(now);
  const items = [];
  const {feed} = globe.replay;
  for (let i = feed.length-1; i >= 0 && items.length < 5; i--) {
    const e = feed[i];
    if (e.tick > now) continue;
    if (now-e.tick > globe.replay.rate*8) break;
    const li = document.createElement("li"), time = document.createElement("time");
    const button = document.createElement("button");
    time.textContent = stamp(e.tick);
    button.innerHTML = globe.describe(e);
    button.onclick = () => seek(e.tick);
    li.classList.toggle("out",e.type === "out");
    li.append(time,button);
    items.push(li);
  }
  if (!items.length) {
    const li = document.createElement("li");
    li.className = "empty";
    li.textContent = "近 8 秒暂无战报";
    items.push(li);
  }
  $("events").replaceChildren(...items);
}

function paint(now) {
  queued = null;
  if (!replay) return;
  const end = globe.replay.end;
  if (playing) {
    tick = Math.min(end,tick+clamp((now-last)/1000,0,.2)*globe.replay.rate*Number($("speed").value));
    last = now;
    if (tick >= end) setPlaying(false);
  }
  try {
    globe.pose(tick);
    $("seek").value = Math.floor(tick);
    $("time").value = stamp(tick) + " / " + stamp(end);
    $("result").hidden = tick < end;
    const sample = Math.floor(tick/3);
    if (!playing || sample !== panelAt) {
      panels(tick);
      panelAt = sample;
    }
  } catch {
    const message = "无法绘制此局。请重新打开完整的机甲回放。";
    replay = null;
    setPlaying(false);
    ready(false);
    status(message);
  }
  if (playing) redraw();
}

const boot = loadParts().then(asset => {
  library = asset;
  retainedMaterials = new Set([library.wreck,...library.team]);
  for (const node of library.parts.values()) node.traverse(obj => {
    if (obj.geometry) retainedGeometry.add(obj.geometry);
    if (obj.material) retainedMaterials.add(obj.material);
  });
  globe = createScene(canvas,overlay,library);
  orbit = new OrbitControls(globe.camera,canvas);
  orbit.minDistance = 5;
  orbit.maxPolarAngle = Math.PI/2-.02;
  orbit.addEventListener("change",redraw);
  orbit.addEventListener("start",() => {
    view = null;
    document.querySelectorAll("[data-view]").forEach(b => b.setAttribute("aria-pressed","false"));
  });
  new ResizeObserver(resize).observe(canvas);
});

async function load(data) {
  const pending = ++reading;
  setPlaying(false);
  try {
    status("正在读取回放…");
    const [,doc] = await Promise.all([boot,data]);
    if (pending === reading) open(doc);
  } catch (error) {
    if (pending !== reading) return;
    status(error instanceof SyntaxError ? "无法读取 JSON 回放。" : error.message);
  }
}
async function fromFile(file) {
  if (file.size > MAX_BYTES) throw Error("回放文件超过 64 MiB。");
  return JSON.parse(await file.text());
}
async function fromServer(source) {
  const url = new URL(source,location.origin);
  if (url.origin !== location.origin || !/^\/output\/[\w./-]+\.json$/.test(url.pathname))
    throw Error("请选择由本站保存的回放文件。");
  const response = await fetch(url,{redirect:"error"});
  if (!response.ok) throw Error("无法加载该回放文件。");
  if (Number(response.headers.get("content-length")) > MAX_BYTES) throw Error("回放文件超过 64 MiB。");
  return fromFile(await response.blob());
}

$("file").onchange = e => {
  const file = e.target.files[0];
  if (file) load(fromFile(file));
  e.target.value = "";
};
$("seek").oninput = e => seek(Number(e.target.value));
$("first").onclick = () => seek(0);
$("prev").onclick = () => seek(Math.floor(tick)-1);
$("next").onclick = () => seek(Math.floor(tick)+1);
$("last").onclick = () => seek(globe.replay.end);
$("play").onclick = toggle;
$("full").onclick = () => {
  if (document.fullscreenElement) document.exitFullscreen?.();
  else $("stage").requestFullscreen?.().catch(() => {});
};
for (const button of document.querySelectorAll("[data-view]"))
  button.onclick = () => fit(button.dataset.view);
const keys = {Space:"play",ArrowLeft:"prev",ArrowRight:"next",Home:"first",End:"last"};
document.addEventListener("keydown", e => {
  if (!replay || e.ctrlKey || e.altKey || e.metaKey || e.target.closest("button,input,select,a")) return;
  const action = keys[e.code];
  if (!action) return;
  e.preventDefault();
  if (e.code !== "Space" || !e.repeat) $(action).click();
});
document.addEventListener("visibilitychange",() => { if (document.hidden && replay) setPlaying(false); });
const source = params.get("src") || params.get("replay");
if (source) load(fromServer(source));
else boot.then(() => {
  if (!reading) status("打开机甲大战回放 JSON");
},() => status("无法加载机甲模型。请使用支持 WebGL 2 的浏览器并启动本地控制台。"));
