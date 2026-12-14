"""Distance and line of sight on a grid of rows where `#` is a wall (standard library only).

`line_visible` preserves the supercover ray from ai-rpg `sim_kits/grid.py` at commit 84fb0549 with exact integers.
`within` and `sees` follow ai-rpg `simulations/dungeon/geometry.py` there: a radius is Euclidean and walls block sight.
"""
from __future__ import annotations


def within(a, b, radius: float) -> bool:
    return (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 <= radius * radius


def line_visible(tiles: list[str], origin, target) -> bool:
    """Supercover ray over rows where `#` blocks sight; the blocking wall itself is visible, diagonal corners block."""
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    # Cross-multiply the boundary times (2 * steps + 1) / (2 * abs(delta)).
    # For an axis-aligned ray, only the moving axis has a zero scaled crossing.
    next_x, next_y = abs(dy), abs(dx)
    step_x, step_y = 2 * next_x, 2 * next_y
    while (x, y) != (tx, ty):
        if next_x < next_y:
            x += sx
            next_x += step_x
        elif next_y < next_x:
            y += sy
            next_y += step_y
        else:
            if tiles[y][x + sx] == "#" or tiles[y + sy][x] == "#":
                return False
            x, y = x + sx, y + sy
            next_x += step_x
            next_y += step_y
        if (x, y) != (tx, ty) and tiles[y][x] == "#":
            return False
    return True


def sees(tiles: list[str], origin, target, radius: float) -> bool:
    """`target` is within `radius` (Euclidean) of `origin` and the line between them is not blocked by a wall."""
    return within(origin, target, radius) and line_visible(tiles, origin, target)


def line_cells(origin, target) -> list[tuple[int, int]]:
    """The cells `line_visible`'s ray steps through from `origin` to `target`: the start left out, the target last.
    At an exact corner the ray goes straight to the diagonal cell (the two side cells are only checked for walls),
    so they are not on the path. Walls are not looked at here."""
    x, y = origin
    tx, ty = target
    dx, dy = tx - x, ty - y
    sx, sy = (1 if dx > 0 else -1), (1 if dy > 0 else -1)
    # Cross-multiply the boundary times (2 * steps + 1) / (2 * abs(delta)).
    # For an axis-aligned ray, only the moving axis has a zero scaled crossing.
    next_x, next_y = abs(dy), abs(dx)
    step_x, step_y = 2 * next_x, 2 * next_y
    cells = []
    while (x, y) != (tx, ty):
        if next_x < next_y:
            x += sx
            next_x += step_x
        elif next_y < next_x:
            y += sy
            next_y += step_y
        else:
            x, y = x + sx, y + sy
            next_x += step_x
            next_y += step_y
        cells.append((x, y))
    return cells
