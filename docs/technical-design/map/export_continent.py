# /// script
# requires-python = ">=3.12"
# dependencies = ["numpy==2.5.5", "scipy==1.18.1", "pillow==13.0.0", "pyyaml==6.0.5"]
# ///
"""Bake Boyu's geography for the server and draw the atlas from the same samples."""

import argparse
import heapq
import itertools
import json
import math
import re
import xml.etree.ElementTree as ET
from pathlib import Path

import numpy as np
import yaml
from PIL import Image, ImageDraw
from scipy import ndimage

HERE = Path(__file__).resolve().parent
MAPS = HERE.parents[2] / "runtime/server/maps"
SOURCE = HERE / "continent-present.svg"
OUTPUT = MAPS / "present-terrain.png"
COLUMNS, ROWS = 2250, 1500
CELL = 2400 / COLUMNS
TILE_SIZE = 16
ORIGIN = (-18752, -15744)
SHAPE = ROWS, COLUMNS


def read_outline():
    root = ET.parse(SOURCE).getroot()
    extent = tuple(map(float, root.attrib["viewBox"].split()))
    if extent != (0, 0, 2400, 1600):
        raise ValueError("Map coordinates have changed; review the world scale")
    shape = next(e for e in root.iter() if e.get("id") == "landshape")
    # Accept only absolute M/L/Z paths; reject curves and relative coordinates explicitly.
    path = shape.attrib["d"]
    number = r"-?\d+(?:\.\d+)?"
    pair = rf"({number})\s+({number})"
    polygons = []
    for part in path.split("Z")[:-1]:
        if not re.fullmatch(rf"\s*M{pair}(?:\s+L{pair})+\s*", part):
            raise ValueError("landshape must contain closed polygons using absolute M/L/Z commands")
        polygons.append([(float(x), float(y)) for x, y in re.findall(pair, part)])
    if not polygons or path.split("Z")[-1].strip():
        raise ValueError("landshape is empty or contains an unclosed polygon")
    return polygons


def rasterize(polygons):
    grid = np.zeros(SHAPE, bool)
    for row in range(ROWS):
        y = (row + 0.5) * 1600 / ROWS
        for polygon in polygons:
            crossings = []
            for a, b in zip(polygon, polygon[1:] + polygon[:1]):
                if (a[1] <= y < b[1]) or (b[1] <= y < a[1]):
                    crossings.append(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]))
            crossings.sort()
            if len(crossings) % 2:
                raise ValueError("An outline scanline has an odd number of intersections")
            for left, right in zip(crossings[::2], crossings[1::2]):
                start = max(0, math.ceil(left * COLUMNS / 2400 - 0.5))
                end = min(COLUMNS, math.ceil(right * COLUMNS / 2400 - 0.5))
                grid[row, start:end] = True
    return grid


def regions(grid):
    # IDs match make_present. Sample the terrain washes, not the faction overlay.
    result = grid.astype(np.uint8)
    for path in ET.parse(SOURCE).getroot().iter():
        if "d" not in path.attrib or path.get("filter") not in ("url(#soft)", "url(#softer)"):
            continue
        points = [
            (float(x), float(y)) for x, y in re.findall(r"[ML](-?[0-9.]+) (-?[0-9.]+)", path.get("d"))
        ]
        region = {"#f4f6f1": 6, "#d8ae72": 4, "#8fa566": 2}.get(path.get("fill"))
        if region is None:
            continue
        mask = rasterize([points]) & grid
        if region == 2:
            result[mask] = np.where(result[mask] == 6, 7, 2)
        else:
            result[mask] = region
    result[grid & ((np.arange(COLUMNS) + 0.5) * CELL >= 1940)] = 8
    return result


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def relief(plan, coast, region, rng):
    # Sample each belt once, even where adjacent segments overlap.
    def noise(period):
        lattice = rng.uniform(-1, 1, (math.ceil(ROWS / period), math.ceil(COLUMNS / period)))
        return ndimage.zoom(lattice, np.divide(SHAPE, lattice.shape), order=1, output=np.float32)

    y, x = np.indices(SHAPE, dtype=np.float32) * CELL
    x += 14 * noise(68) + 7 * noise(19) + 2 * noise(6)
    y += 14 * noise(68) + 7 * noise(19) + 2 * noise(6)
    uplift = np.zeros(SHAPE, np.float32)
    local = np.zeros_like(uplift)
    for belt in plan["relief"] + plan["landforms"]:
        points, radius = belt["points"], belt["halfWidth"]
        shape = belt.get("profile", "belt")
        taper = belt.get("taper", [1] * len(points))
        # Accumulate overlapping endpoints only once. Each form has a small
        # footprint compared to the whole continent, even after domain warping.
        pad = radius + 24
        lo = np.maximum(0, np.floor((np.min(points, axis=0) - pad) / CELL)).astype(int)
        hi = np.ceil((np.max(points, axis=0) + pad) / CELL).astype(int)
        bounds = np.s_[lo[1] : hi[1], lo[0] : hi[0]]
        value = np.zeros_like(x[bounds])
        for k, ((a, b), (c, d)) in enumerate(itertools.pairwise(points)):
            dx, dy = c - a, d - b
            u, v = x[bounds] - a, y[bounds] - b
            t = np.clip((u * dx + v * dy) / (dx * dx + dy * dy), 0, 1)
            weight = taper[k] + t * (taper[k + 1] - taper[k])
            distance = np.hypot(u - t * dx, v - t * dy) / radius
            if shape == "mesa":
                profile = 0.62 * smooth((0.68 - distance) / 0.18) + 0.38 * smooth((1 - distance) / 0.25)
            elif shape == "scarp":
                # The signed cross-track distance separates the scarp from the dip slope.
                across = (u * dy - v * dx) / (math.hypot(dx, dy) * radius)
                profile = smooth(1 - distance) * smooth((0.16 - across) / 0.19)
            elif shape == "valley":
                profile = np.maximum(0, 1 - distance) ** 1.7
            elif shape == "basin":
                profile = smooth((1 - distance) / 0.55)
            elif shape == "ridge":
                profile = np.maximum(0, 1 - distance) ** 1.25
            else:
                profile = smooth(1 - distance)
            np.maximum(value, weight * profile, out=value)
        if shape == "belt":
            uplift[bounds] += belt["weight"] * value
        else:
            local[bounds] += belt["rise"] * value
    for a, b in plan["volcanoes"]:
        r = np.hypot(x - a, y - b)
        # Summit crater and rim, surrounded by a much shallower apron.
        local += 338 * smooth(1 - r / 42) - 160 * smooth(1 - r / 9) + 62 * smooth(1 - r / 69)
    # A convex response keeps the lower shoulders below the game's snow line.
    ridges = sum(
        amplitude * (1 - np.abs(noise(period)))
        for period, amplitude in [(43, 0.36), (21, 0.21), (10, 0.12), (5, 0.065), (2, 0.024)]
    )
    height = 19 + 5 * noise(130) + 2 * noise(27) + 0.4 * noise(7)
    height += np.minimum(0, uplift) * 90 + 340 * np.maximum(0, uplift) ** 2 * (0.52 + ridges)
    height += local * (0.8 + 0.4 * ridges)
    # Shape wind-aligned dunes only on the open, low western shelves.
    sand = ndimage.gaussian_filter((region == 4).astype(np.float32), 6)
    sand *= smooth((noise(75) + 0.6 * noise(27) + 0.45) / 0.92)
    dunes = (0.5 + 0.5 * np.cos(0.16 * x + 0.35 * y + 6 * ridges + 4 * noise(37))) ** 2
    height += sand * (1 - smooth((height - 42) / 52)) * (3 + 10 * ridges) * dunes
    # Concentrate short rock ribs in the ranges, leaving the lowlands subdued.
    slope = smooth((height - 32) / 210)
    ribs = np.abs(np.sin(0.24 * x - 0.08 * y + 4.5 * ridges + 3 * noise(23)))
    height += slope * ((ribs - 0.55) * 25 + (ridges - 0.38) * 54)
    return np.maximum(height, 0) * smooth((coast - 1) / 48)


SIDES = ((0, 1), (0, -1), (1, 0), (-1, 0))
NEIGHBOURS = SIDES + ((1, 1), (1, -1), (-1, 1), (-1, -1))


def flood(height, domain, shore, neighbours, travel=None):
    """Fill depressions up to the lowest spillway, visiting lower receivers first."""
    visited = ~domain
    visited[shore] = True
    height[shore] = 0
    queue = [(0.0, int(j), int(i)) for j, i in zip(*np.nonzero(shore))]
    heapq.heapify(queue)
    while queue:
        h, j, i = heapq.heappop(queue)
        if not shore[j, i]:
            yield j, i
        for dy, dx in neighbours:
            y, x = j + dy, i + dx
            if visited[y, x]:
                continue
            visited[y, x] = True
            level = max(h + (0 if travel is None else travel[y, x]), float(height[y, x]))
            height[y, x] = level
            heapq.heappush(queue, (level, y, x))


def north_drainage(height, north, coast, lake, rng):
    """Priority flood from the north sea. Reverse the receivers to accumulate runoff."""
    # Break up the uniform coastal ramp into short spurs and winding hollows.
    folds = ndimage.zoom(rng.uniform(-1, 1, (40, 225)), 10, output=np.float32)
    height[north] *= 1 + 0.32 * folds[north] * (1 - smooth(height[north] / 150))
    # Keep a flat lake, allowing its lowest spillway to choose the outlet.
    height[lake] = height[lake].min()
    shore = north & (coast == 1)
    # Break ties over flat floodplains by travel time, not scanline order.
    travel = rng.uniform(0.0005, 0.002, height.shape)
    order = list(flood(height, north, shore, NEIGHBOURS, travel))
    # Choose the steepest downhill slope after filling depressions. The first
    # flooded neighbour alone would favour diagonals even on a uniform slope.
    height_slope = np.where(north, height, np.inf)
    best = np.zeros_like(height)
    offset = np.zeros((*height.shape, 2), np.int8)
    for dy, dx in NEIGHBOURS:
        grade = (height - np.roll(height_slope, (-dy, -dx), (0, 1))) / math.hypot(dy, dx)
        downhill = north & (grade > best)
        offset[downhill] = [dy, dx]
        best[downhill] = grade[downhill]
    receivers = []
    for y, x in order:
        dy, dx = offset[y, x].tolist()
        receivers.append((y, x, y + dy, x + dx))
    # A relative precipitation field, including additional upland snow supply.
    rain = rng.uniform(0.65, 1.15, (8, 24))
    flow = ndimage.zoom(rain, np.divide(height.shape, rain.shape), order=1) + np.minimum(1, height / 200)
    for y, x, j, i in reversed(receivers):
        flow[j, i] += flow[y, x]
    streams = north & (flow >= 1150)
    print(f"North coast: {np.count_nonzero(shore & streams)} river mouths")
    # Bridge diagonal steps so thin streams also connect in the four-neighbour tile grid.
    for y, x, j, i in receivers:
        if streams[y, x] and y != j and x != i:
            a, b = min(((j, x), (y, i)), key=lambda p: height[p])
            streams[a, b] = True
            flow[a, b] = max(flow[a, b], flow[y, x])
            height[a, b] = min(height[a, b], height[y, x])
    # Only major downstream reaches spread into the adjacent floodplain.
    wide = streams & (flow > 4800) & ~lake
    banks = ndimage.binary_dilation(wide) & north & ~streams & ~lake
    height[banks] = ndimage.minimum_filter(np.where(wide, height, np.inf), size=3)[banks]
    height[lake] = height[lake].min()
    return streams | banks | lake


def waterways(plan, height, land, coast, rng, layout):
    # The two main crests separate north-flowing catchments from the authored southern rivers.
    divide = [
        p for belt in plan["relief"] if belt["name"] in ("西北主脊", "东北主脊") for p in belt["points"]
    ]
    edge = np.interp(np.arange(COLUMNS) * CELL, *zip(*divide))
    north = land[:400] & (np.arange(400)[:, None] * CELL < edge)
    north[:, np.arange(COLUMNS) * CELL > 1900] = False
    # Route streams around the built footprints of existing settlements.
    j, i = np.ogrid[:400, :COLUMNS]
    for place in layout["locations"]:
        a, b = place["entrance"]
        if b < ORIGIN[1] + 400 * TILE_SIZE:
            north &= (i * TILE_SIZE + ORIGIN[0] - a) ** 2 + (j * TILE_SIZE + ORIGIN[1] - b) ** 2 > 96**2
    lakes = Image.new("1", (COLUMNS, ROWS))
    for p in ET.parse(SOURCE).getroot().iter():
        if p.get("fill") == "#a6c4c7":
            points = [
                (float(a) / CELL, float(b) / CELL)
                for a, b in re.findall(r"[ML]([0-9.]+) ([0-9.]+)", p.get("d"))
            ]
            ImageDraw.Draw(lakes).polygon(points, fill=1)
    lakes = np.asarray(lakes)
    water = np.zeros(SHAPE, bool)
    water[:400] = north_drainage(height[:400], north, coast[:400], lakes[:400], rng)

    # Prescribed long profiles keep tributary junctions level and mouths at sea level.
    level = np.full(SHAPE, np.inf, np.float32)
    level[lakes & (np.arange(ROWS)[:, None] >= 400)] = 6
    for river in plan["rivers"]:
        points = np.array(river["points"], float)
        points[:, :2] /= CELL
        for start, end in itertools.pairwise(points):
            axis = end - start
            length = np.linalg.norm(axis[:2])
            t = np.linspace(0, 1, math.ceil(length * 3) + 1)
            x, y, h = (start + t[:, None] * axis).T
            bend = np.interp(
                t, np.linspace(0, 1, int(length / 8) + 2), rng.uniform(-3, 3, int(length / 8) + 2)
            )
            bend *= np.sin(t * np.pi)
            i = np.rint(x - bend * axis[1] / length).astype(int)
            j = np.rint(y + bend * axis[0] / length).astype(int)
            r = river["radius"]
            for dx in range(-int(r), int(r) + 1):
                for dy in range(-int(r), int(r) + 1):
                    if dx * dx + dy * dy <= r * r:
                        np.minimum.at(level, (j + dy, i + dx), h)
    channels = np.isfinite(level)
    dist, nearest = ndimage.distance_transform_edt(~channels, return_indices=True)
    bank = level[tuple(nearest)]
    # Floodplain, two abandoned river terraces and a graded transition to the valley sides.
    terraces = 0.12 * dist + 2.4 * smooth((dist - 6) / 3) + 4 * smooth((dist - 17) / 4)
    lowland = 1 - smooth((height - 25) / 65)
    bench = np.clip(height, bank + terraces, bank + terraces + dist * (1.7 - 1.6 * lowland))
    height[:] += (bench - height) * (1 - smooth(dist / (20 + 20 * lowland)))
    height[lakes & channels] = 6
    height[~land] = 0
    water = (water | channels) & land
    # Tile heights live at corners. Carry lake levels over all four corners,
    # then grade out from each low bank instead of cutting a vertical wall.
    lake_level = ndimage.minimum_filter(np.where(lakes, height, np.inf), size=2)
    height[:] = np.minimum(height, lake_level)
    bank = np.where(water[:400], height[:400], np.inf)
    for step in range(48):
        bank = np.minimum(bank, ndimage.minimum_filter(bank, size=3) + 5 + step)
    height[:400] = np.minimum(height[:400], bank)
    softened = ndimage.gaussian_filter(height[:400], 1.6)
    slopes = north & ~water[:400]
    height[:400][slopes] = softened[slopes]
    # Repair small steps introduced by rasterizing bends and diagonal connections.
    mouths = water & (coast == 1)
    reached = sum(1 for _ in flood(height, water, mouths, SIDES))
    if reached + mouths.sum() != water.sum():
        raise ValueError("Inland water has no outlet to the sea")
    return water


def pads(height, water, layout):
    # Follow the actual footprint of buildings and roads rather than clearing
    # a straight strip from the gates to the sea.
    def cell(point):
        return tuple(round((v - o) / TILE_SIZE) for v, o in zip(point, ORIGIN, strict=True))

    mask = Image.new("1", (COLUMNS, ROWS))
    draw = ImageDraw.Draw(mask)
    for loc in layout["locations"]:
        draw.rectangle([cell(loc["low"]), cell(loc["high"])], fill=1)
    for road in layout["roads"]:
        draw.line([cell(p) for p in road["points"]], fill=1, width=math.ceil(road["width"] / TILE_SIZE))
    distance = ndimage.distance_transform_edt(~np.asarray(mask)) * TILE_SIZE
    if np.any(water & (distance < 36)):
        raise ValueError("River crosses a road or settlement")
    blend = smooth((distance - 40) / 520)
    banks = 1 - smooth(ndimage.distance_transform_edt(~water) / 4)
    height *= np.maximum(blend, banks)


def generate():
    plan = json.loads((HERE / "tectonics.json").read_text())
    layout = yaml.safe_load((MAPS / "present.yaml").read_text())
    if tuple(layout["origin"]) != ORIGIN or layout["tile_size"] != TILE_SIZE:
        raise ValueError("Map coordinates no longer match the atlas")
    drainage = np.random.default_rng(np.random.SeedSequence(layout["seed"], spawn_key=(1,)))
    grid = rasterize(read_outline())
    region = regions(grid)
    land = region != 0
    coast = ndimage.distance_transform_edt(land)
    # Additional relief detail must not change the sampled rain or river bends.
    height = relief(plan, coast, region, np.random.default_rng(layout["seed"]))
    water = waterways(plan, height, land, coast, drainage, layout)
    pads(height, water, layout)
    region[~land] = 5
    region[(height > 115) & (region != 8)] = 3
    # Surface level and channel depth are separate from the ground biome.
    width = ndimage.distance_transform_edt(water)
    coverage = ndimage.gaussian_filter(water.astype(np.float32), 0.85)
    depth = np.minimum(10.0, 0.65 + width * 0.98 + (coverage - 0.45) * 2.2) * water
    dm = np.round(height * 10).astype(np.uint16)
    print(f"{land.sum()} land and inland water tiles, {water.sum()} freshwater, peak {dm.max() / 10} m")
    return np.stack([region, dm >> 8, dm & 255, 255 - np.rint(20 * depth)], axis=-1).astype(np.uint8)


def preview(atlas):
    region = atlas[:, :, 0]
    h = atlas[:, :, 1].astype(float) * 25.6 + atlas[:, :, 2] * 0.1
    palette = np.array(
        [
            [0, 0, 0],
            [220, 222, 175],
            [144, 179, 128],
            [187, 167, 144],
            [223, 187, 132],
            [151, 198, 210],
            [210, 222, 215],
            [128, 165, 146],
            [191, 209, 163],
            [46, 135, 168],
        ]
    )
    color = palette[region]
    y, x = np.gradient(h)
    # Approximate the game's snow retention at atlas resolution.
    up = TILE_SIZE / np.sqrt(TILE_SIZE**2 + x * x + y * y)
    convex = (h - ndimage.gaussian_filter(h, 1.5)) / (2 * TILE_SIZE)
    windward = (0.8 * x + 0.6 * y) * up / TILE_SIZE
    shelter = up - 0.17 * windward - 0.62 * np.clip(convex, -0.4, 0.4)
    snowline = 194 + 54 * smooth((np.arange(ROWS)[:, None] * TILE_SIZE + ORIGIN[1] + 11500) / 14000)
    snow = smooth((h - snowline) / 205) * smooth((shelter - 0.67) / 0.31) * smooth((up - 0.45) / 0.35)
    color = color * (1 - snow[:, :, None]) + snow[:, :, None] * np.array([245, 248, 244])
    shade = 1 + 0.48 * np.tanh((x + y) / 12) * (1 - 0.55 * snow)
    color *= shade[:, :, None]
    sea = region == 5
    shallow = np.exp(-ndimage.distance_transform_edt(sea) / 30)
    color[sea] = palette[5] + shallow[sea, None] * [51, 27, 18]
    color[atlas[:, :, 3] < 255] = palette[9]
    return Image.fromarray(np.clip(color, 0, 255).astype(np.uint8))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    atlas = generate()
    for path, image in [(OUTPUT, Image.fromarray(atlas)), (HERE / "terrain.png", preview(atlas))]:
        if args.check:
            if not np.array_equal(np.asarray(Image.open(path)), np.asarray(image)):
                raise SystemExit(f"Stale {path.name}. Run uv run docs/technical-design/map/export_continent.py")
        else:
            image.save(path)
