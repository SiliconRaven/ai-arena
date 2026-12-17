// node --test tests/smash_sound.test.cjs
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const root = path.join(__dirname, "../games/ai-smash");
const rules = JSON.parse(fs.readFileSync(path.join(root, "rules.json")));
const hit = {type: "hit", attacker: 0, target: 1, skill: "attack", damage: 7, speed: .3016, total: 7};

function load(env, name) {
  vm.runInContext(fs.readFileSync(path.join(root, "replay", name), "utf8"), env, {filename: name});
}

test("smash distinguishes a missed counter, a reflection, a hit and a lost stock", () => {
  const env = vm.createContext({window: {}});
  load(env, "sound.js");
  const {smashCue} = env.window.SmashSound;
  const counter = {type: "counter", seat: 1, attacker: 0, skill: "attack"};
  const block = {...counter, type: "block"};
  const fall = {type: "fall", seat: 1, by: 0, kind: "kill", stocks: 1};
  assert.equal(smashCue([{type: "skill", seat: 1, skill: "counter"}]), null);
  assert.equal(smashCue([{...counter, skill: "wave"}]), "block");
  assert.equal(smashCue([block]), "block");
  assert.equal(smashCue([block, hit]), "hit");
  assert.equal(smashCue([{...hit, speed: .8296, total: 67}]), "heavy");
  assert.equal(smashCue([counter, {...hit, attacker: 1, target: 0, skill: "counter", damage: 14}]), "heavy");
  assert.equal(smashCue([fall, hit]), "launch");
  assert.equal(smashCue([{...fall, stocks: 0}, {type: "out", seat: 1, reason: "kill"}]), "out");
});

test("offline playback loads all seven samples and never replays muted or skipped hits", async () => {
  let now = 0, loop, starts = 0, stops = 0;
  const samples = [], listeners = {}, nodes = {};
  const param = {setValueAtTime() {}, linearRampToValueAtTime() {}, exponentialRampToValueAtTime() {}, setTargetAtTime() {}};
  const connect = node => node;
  class AudioContext {
    state = "running";
    sampleRate = 8000;
    get currentTime() { return now / 1000; }
    async decodeAudioData(bytes) { samples.push(Buffer.from(bytes)); return samples.at(-1); }
    createBuffer() { return {getChannelData: () => new Float32Array(this.sampleRate)}; }
    createGain() { return {connect, gain: param}; }
    createBiquadFilter() { return {connect, frequency: param}; }
    createBufferSource() {
      return {connect, playbackRate: {}, start() { if (samples.includes(this.buffer)) starts++; }, stop() { stops++; }};
    }
  }
  const ctx = new Proxy({createLinearGradient: () => ({addColorStop() {}})}, {get: (o,k) => o[k] ?? (() => {})});
  nodes.stage = {clientWidth: 800, clientHeight: 600, getContext: () => ctx};
  const {stage, tick_rate, decision_ticks, max_turns} = rules;
  const header = {stage, tick_rate, decision_ticks, max_turns, rules, names: ["A", "你"]};
  const players = [0, 1].map(x => ({x, y: 0, vx: 0, vy: 0, facing: 1, stocks: 2, damage: 0, meter: 1}));
  const tick = {p: players.map(p => [p.x, 0, 0, 0, 1]), s: []};
  const frames = [[], [2], [5], [7, 9], [12], [15]].map((times, turn) => ({
    turn, players, ticks: turn ? [tick, tick, tick] : [], events: times.map(t => ({...hit, tick: t}))
  }));
  const env = vm.createContext({
    AudioContext, atob, URLSearchParams, location: {hash: "#speed=0.25"}, performance: {now: () => now},
    document: {getElementById: id => nodes[id] ??= {setAttribute() {}}, addEventListener() {}},
    addEventListener: (type, fn) => { listeners[type] = fn; }, getComputedStyle: () => ({}),
    requestAnimationFrame: fn => { loop = fn; }, MATCH_ART: null, REPLAY: {header, frames}
  });
  env.window = env;
  const viewer = fs.readFileSync(path.join(root, "replay/viewer.html"), "utf8");
  for (const [, name] of viewer.matchAll(/<script src="([\w.-]+\.js)">/g)) load(env, name);
  const advance = ms => loop(now += ms);
  listeners.pointerdown({target: nodes.play});
  nodes.play.onclick();
  await new Promise(setImmediate);
  assert.equal(new Set(samples.map(data => data.toString("base64"))).size, 7);
  for (const data of samples) assert.ok(data.toString("ascii", 0, 4) === "OggS" && data.includes("vorbis"));
  advance(300); // tick 2.25
  assert.ok(starts > 0);
  const first = starts, scheduled = stops;
  advance(90); // redraw tick 2 beyond the sound cooldown
  nodes.sound.onclick();
  assert.ok(stops > scheduled, "mute cancels pending voices");
  advance(300); // cross tick 5 muted
  nodes.sound.onclick();
  advance(150); // cross tick 6 after unmuting
  assert.equal(starts, first, "do not replay the muted hit");
  nodes.scrub.oninput({target: {value: "3"}}); // skip tick 7, land on tick 9
  advance(150);
  assert.equal(starts, first, "neither skipped hits nor the seek target should sound");
  advance(270); // pass the next hit at tick 12
  assert.ok(starts > first);
  const second = starts, beforeSeek = stops;
  nodes.first.onclick();
  assert.ok(stops > beforeSeek, "rewinding cancels pending voices");
  advance(100);
  assert.equal(starts, second);
});
