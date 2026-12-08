// Project one recorded frame onto the same team visibility used for seat decisions.
// Keep stable indices for players, batteries and drones: the HUD and camera refer to these by id.
const cache = new WeakMap();

export function strictFrame(frame, team) {
  let views = cache.get(frame);
  if (!views) { views = []; cache.set(frame, views); }
  if (views[team]) return views[team];
  const seen = (key, i) => (Number(frame.vis[key][i]) & (1 << team)) !== 0;
  const view = { ...frame };
  view.p = frame.p.map((p, i) => {
    if (!seen('p', i)) return [null, null, 0, 0, 0, 0];
    if (Math.floor(i / 4) === team) return p;
    const visible = p.slice();
    visible[6] = null;      // exact stamina is private
    visible[8] = null;      // charge level is visible, exact draw time is private
    visible[9] = p[20];     // only a nocked coating is visible
    visible[10] = false;    // inventory is private
    visible[17] = p[17] > 0 ? 1 : 0;
    return visible;
  });
  view.redlines = frame.p.filter((_, i) => seen('line', i));
  view.b = frame.b.map((b, i) => seen('b', i) ? b : [null, null, null, b[3], b[4]]);
  view.d = frame.d.map((d, i) => seen('d', i) ? d : [0, null, null, 0, 0, 0]);
  for (const key of ['ar', 'af', 'bf', 'fp', 'sr', 'mf', 'fire', 'gr']) {
    view[key] = frame[key].filter((_, i) => seen(key, i));
  }
  const bounds = frame.vision_cells[team];
  view.visibleCells = new Uint8Array(bounds.at(-1) ?? 0);
  for (let i = 0; i < bounds.length; i += 2) view.visibleCells.fill(1, bounds[i], bounds[i + 1]);
  views[team] = view;
  return view;
}
