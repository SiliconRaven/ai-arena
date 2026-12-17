// Exercise the offline viewer itself without installing a browser or canvas library.
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const html = fs.readFileSync(path.join(__dirname, "../games/ai-dungeon/replay/index.html"), "utf8");
const script = html.split("<script>")[1].split("</script>")[0];

function viewer() {
  const draws = [];
  const ctx = new Proxy({drawImage: (...args) => draws.push(args)}, {get: (o,k) => o[k] ?? (()=>{})});
  const node = {value: "3", textContent: "", getContext: () => ctx, getAttribute: () => "true",
                addEventListener() {}, setAttribute() {}, style: {setProperty() {}}, replaceChildren() {}, append() {}};
  const env = vm.createContext({
    document: {getElementById: () => node, createElement: () => node, addEventListener() {}},
    ResizeObserver: class { observe() {} }, performance, requestAnimationFrame() {},
    Image: class { set src(s) {
      this.naturalWidth = s.endsWith("/stride.png") ? 1536 : 128;
      this.naturalHeight = this.naturalWidth === 1536 ? 192 : 128;
    } },
  });
  vm.runInContext(script, env);
  const unit = (x,y) => ({id:"A", owner:0, kind:"avatar", x, y, hp:23});
  env.open({header:{names:["GPT-6 Astra","Strong"], rows:Array(7).fill("......."), roster:{A:{}}},
    frames: [[1,2],[2,2],[3,2],[2,3],[2,4],[5,4]].map(([x,y],turn)=>({
      turn, units:[unit(x,y)], out:[false,false],
      events: turn === 3 ? [{unit:"A",type:"move",to:[2,2]},{unit:"A",type:"move",to:[2,3]}]
        : turn === 5 ? [{unit:"A",type:"blink",result:"blinked"}] : []
    }))});
  return {
    at: (t,q) => env.positionsAt(t,q).get("A"),
    draw(p, owner = 0) {
      draws.length=0;
      env.robot({...unit(1,2),owner},p,{scale:40,cx:()=>0,cy:()=>0},false);
      return draws[0];
    }
  };
}

test("captain walks eight atlas cells in two steps, holds still and falls back to markers", () => {
  const {at,draw} = viewer();
  const cells = new Set();
  for (let i=0;i<32;i++) {
    const [image,x,y,w,h] = draw(at(Math.floor(i/16),(i%16+.5)/16));
    assert.deepEqual([image.naturalWidth,y,w,h],[1536,0,192,192]);
    cells.add(x/192);
  }
  assert.deepEqual([...cells].sort(),[0,1,2,3,4,5,6,7]);
  assert.equal(draw(at(0,0))[0].naturalWidth,128);
  assert.equal(draw(at(0,.3),1),undefined);
  assert.equal(at(4,.3).phase,null);
});

test("the path turns at the recorded corner and vertical movement keeps the heading", () => {
  const {at} = viewer();
  const corner = at(2,.25);
  assert.equal(corner.y,2);
  assert.ok(corner.x < 3 && corner.x > 2);
  assert.equal(at(2,.75).x,2);
  assert.equal(at(3,.3).facing,-1);
  assert.equal(at(5,0).x,5);
  assert.deepEqual(at(2,.25),corner);
});
