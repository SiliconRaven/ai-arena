// node --test tests/replay_stride.test.cjs
// Run both real renderers against a recording canvas. No browser, artwork or tournament data required.
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function player(game, data, {family = "astra", width = 1536, height = 192} = {}) {
  const dir = path.join(__dirname, "..", "games", "ai-" + game);
  const read = name => fs.readFileSync(path.join(dir, "replay", name), "utf8");
  const rules = JSON.parse(fs.readFileSync(path.join(dir, "rules.json")));
  const header = {rules, names: ["A"], tick_rate: 30, decision_ticks: 1, player_radius: 1,
                  max_turns: data.length, stage: rules.stage};
  const frames = data.map(({events, ...point}, t) => {
    const p = {x: 0, y: 0, vx: 0, vy: 0, facing: 1, grounded: true, respawn: 0, stocks: 1, meter: 1, damage: 0, ...point};
    return {turn: t, players: [p], ticks: t ? [{p: [[p.x, p.y, p.vx, p.vy, p.facing]], s: []}] : [], events};
  });
  const replay = {header, frames};
  const art = {roster: {A: family}, images: width ? {[`figures/${family}/stride.png`]: "png"} : {}};
  const calls = [], stack = [];
  let facing = 1;
  const gradient = () => ({addColorStop() {}});
  const ctx = new Proxy({
    save() { stack.push(facing); }, restore() { facing = stack.pop(); },
    scale(x) { facing *= Math.sign(x); },
    drawImage(image, ...args) { calls.push({path: image.dataset.path, args, facing}); },
    createLinearGradient: gradient, createRadialGradient: gradient, measureText: () => ({width: 20}),
  }, {get: (obj, key) => obj[key] ?? (() => {})});
  const sprites = {
    preload() {},
    get(key) {
      if (!key?.includes("figures/")) return null;
      assert.doesNotMatch(key, /\/walk_[ab]_map_192\.png$/);
      const strip = key.endsWith("/stride.png"), size = /_map_192/.test(key) || strip ? 192 : 128;
      if (strip && !width) return null;
      return {dataset: {path: key}, naturalWidth: strip ? width : size, naturalHeight: strip ? height : size};
    },
  };
  const env = vm.createContext({MATCH_ART: art, REPLAY: replay});
  let draw;
  if (game === "knockback") {
    for (const [, code] of read("viewer.html").matchAll(/<script>(\/\* (?:art|scene|render)\.js \*\/[\s\S]*?)<\/script>/g))
      vm.runInContext(code, env);
    const {DungeonArt: Art, KbScene: Scene, KbRender: Render} = env;
    const R = Scene.build(replay, Art), renderer = Render.create({R, Scene, Art, sprites});
    draw = T => renderer.paint(ctx, {T, time: 0, w: 800, h: 600, clean: true, cam: {x: 0, y: 0, s: 20}});
  } else {
    const canvas = {clientWidth: 800, clientHeight: 600, getContext: () => ctx};
    let loop;
    Object.assign(env, {window: env, document: {getElementById: id => id === "stage" ? canvas : {}},
      URLSearchParams, location: {hash: ""}, performance, addEventListener() {},
      getComputedStyle: () => ({}), requestAnimationFrame: fn => { loop = fn; }});
    vm.runInContext(read("art.js"), env);
    env.DungeonArt.Sprites = () => sprites;
    vm.runInContext(read("game.js"), env);
    draw = T => { env.__debug.seek(T); loop(0); };
  }
  const paths = env.DungeonArt.allFigurePaths(family === "doubao" ? "mfuns-doubao" : family);
  assert.ok(!paths.some(p => /\/walk_[ab]_map_192\.png$/.test(p)));
  assert.ok(!env.DungeonArt.figurePoses().some(p => /^walk_[ab]$/.test(p)));
  if (width) assert.ok(paths.some(p => p.endsWith(`figures/${family}/stride.png`)));
  return T => {
    calls.length = 0;
    draw(T);
    assert.equal(calls.length, 1, "draw a single complete figure");
    return calls[0];
  };
}

for (const [game, size] of [["knockback", 3.6], ["smash", 3.1]]) {
  const stride = size * 118 / 128;
  const track = ticks => Array.from({length: ticks + 1}, (_, t) => ({x: stride * t / ticks}));
  test(game + " follows distance across all eight frames and random seeks", () => {
    const fast = player(game, track(16)), slow = player(game, track(32));
    const saved = fast(3.75);
    for (let frame = 1; frame <= 8; frame++) {
      const {path, args} = fast(2 * frame);
      assert.match(path, /astra\/stride\.png$/);
      assert.deepEqual(args.slice(0, 4), [frame % 8 * 192, 0, 192, 192]);
      assert.deepEqual(slow(4 * frame).args, args);
      assert.ok(Math.abs(args[5] / args[7] + 190 / 192) < 1e-8);
    }
    assert.deepEqual(fast(3.75), saved);
  });
  test(game + " stops and reverses", () => {
    const seek = player(game, [{}, {x: 0.1}, {x: 0.1, vx: 0.3}, {x: 0, facing: -1}]);
    assert.match(seek(2).path, /figures\/astra\.png$/);
    assert.equal(seek(3).facing, -1);
  });
  test(game + " uses the standing figure when the sheet is missing or malformed", () => {
    for (const [width, height] of [[0, 0], [192, 192], [1536, 128]]) {
      const fallback = player(game, track(16), {width, height, family: "doubao"});
      for (const t of [1, 9]) {
        const {path, args} = fallback(t);
        assert.match(path, /figures\/doubao\.png$/);
        assert.equal(args.length, 4);
      }
    }
  });
}

test("Knockback handles Terra, vertical travel, a dash and its roll", () => {
  const seek = player("knockback", [{}, {x: -0.2}, {x: -0.2, y: 0.2},
    {x: 0.6, events: [{type: "dash", seat: 0, tick: 3, dir: [1, 0]}]}], {family: "terra"});
  assert.match(seek(2).path, /terra\/stride\.png$/);
  assert.equal(seek(2).facing, -1);
  assert.match(seek(3).path, /roll_map/);
  assert.match(player("knockback", [{}, {x: 0.1, skill: "hammer"}])(1).path, /hammer_charge_map/);
});

test("Smash gives air, hit reactions and attacks priority over horizontal travel", () => {
  const seek = player("smash", [{}, {x: 0.12, grounded: false, vy: 0.2},
    {x: 0.24, hitstun: 2}, {x: 0.35, act: "attack", phase: "windup"}]);
  assert.match(seek(1).path, /jump_map/);
  assert.match(seek(2).path, /hurt_map/);
  assert.match(seek(3).path, /strike_windup_map/);
});
