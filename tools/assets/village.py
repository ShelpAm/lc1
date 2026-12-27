"""Assemble the checked-in Modular Village kit. Run with uv run --with numpy tools/assets/village.py."""
from functools import cache
import json
from pathlib import Path
import struct
from zipfile import ZipFile

import numpy as np

runtime = Path(__file__).resolve().parents[2] / "runtime/client"
folder = runtime / "assets/models/buildings"
output = folder / "village"
output.mkdir(exist_ok=True)
kit = ZipFile(folder / "source/modular_village_collection.zip")

# Tile indices follow village_materials.py. Window panes and hardware use the neutral tile.
materials = {
    "Stucco": (4, (1, .94, .84)), "Wood_Light": (1, (1, .88, .72)),
    "Wood_Medium": (0, (1, .89, .74)), "Wood_Dark": (0, (.61, .46, .37)),
    "Wood_Darker": (0, (.38, .29, .23)), "Window": (8, (.045, .083, .105)),
    "Canvas": (8, (.68, .29, .13)), "Burlap": (7, (.8, .7, .5)),
    "Red_Roof": (5, (1, 1, 1)), "Dark_Red_Roof": (5, (.83, .8, .75)),
    "Candlelight": (8, (1, .73, .3)),
}


@cache
def part(name):
    vertices, triangles, tiles, colors = [], [], [], []
    for line in kit.read(f"Modular Village/{name}.obj").decode().splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "v":
            vertices.append(list(map(float, fields[1:4])))
        elif fields[0] == "usemtl":
            mat = fields[1]
            if mat.startswith("Stone"):
                tile, tint = 3, (1, 1, 1)
            elif mat.startswith("Iron"):
                tile, tint = 8, (.12, .13, .14)
            else:
                tile, tint = materials[mat]
        elif fields[0] == "f":
            a, b, c = [int(f.split("/")[0]) - 1 for f in fields[1:]]
            triangles.append([a, b, c])
            tiles.append(tile)
            colors.append(tint)
    return np.array(vertices)[triangles], np.array(tiles), np.array(colors)


class Mesh:
    def __init__(self, min_span=.001):
        self.min_span = min_span
        self.faces = []

    def add(self, points, tile, tint=(1, 1, 1)):
        # Project each face along its dominant normal. This covers unwrapped and
        # zero-area source UVs and keeps each sample inside one atlas gutter.
        p = np.asarray(points, dtype=np.float32)
        normal = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
        length = np.linalg.norm(normal, axis=1)
        valid = length > 0
        normal = normal[valid] / length[valid, None]
        tiles = np.broadcast_to(tile, len(p))[valid]
        # Keep vertical courses upright on both X and Z walls. Normalise in
        # object space so that thin beams don't flatten the UVs of other faces.
        # Metre-scale pieces use a minimum tile span even on small trim.
        coords = (p[valid] - p.min((0, 1))) / np.maximum(np.ptp(p, axis=(0, 1)), self.min_span)
        axes = np.array([[2, 1], [0, 2], [0, 1]])[np.argmax(abs(normal), axis=1)]
        uv = np.take_along_axis(coords, axes[:, None, :], axis=2)
        uv[:, :, 1] = 1 - uv[:, :, 1]
        uv = (np.stack([tiles % 3, tiles // 3], axis=1)[:, None] + (24 + 720 * uv) / 768) / 3
        colors = np.broadcast_to(tint, (len(p), 3))[valid]
        self.faces.append(np.concatenate([p[valid], np.repeat(normal[:, None], 3, axis=1),
                                          uv, np.repeat(colors[:, None], 3, axis=1)], axis=2))

    def place(self, name, scale, offset=(0, 0, 0), turns=0, roof_tile=5):
        points, tiles, colors = part(name)
        if name.startswith("Stucco_"):
            # Reuse the frames and glazing without their modular plaster wall.
            keep = tiles != 4
            points, tiles, colors = points[keep], tiles[keep], colors[keep]
        if roof_tile != 5:
            tiles = np.where(tiles == 5, roof_tile, tiles)
        p = points * scale
        for _ in range(turns % 4):
            p = p[:, :, [2, 1, 0]] * [1, 1, -1]
        self.add(p + offset, tiles, colors)

    def solid(self, corners, tile, tint):
        faces = np.array([[0, 1, 3, 2], [4, 6, 7, 5], [0, 4, 5, 1],
                          [2, 3, 7, 6], [0, 2, 6, 4], [1, 5, 7, 3]])
        points = corners[faces[:, [0, 1, 2, 0, 2, 3]].reshape(-1, 3)]
        self.add(points, tile, tint)

    def box(self, center, size, tile=0, tint=(.62, .48, .4)):
        corners = np.array([[x, y, z] for x in (-.5, .5) for y in (-.5, .5) for z in (-.5, .5)])
        self.solid(corners * size + center, tile, tint)

    def beam(self, start, end, width, tile=0, tint=(.62, .48, .4), pointed=False):
        direction = np.subtract(end, start)
        direction = direction / np.linalg.norm(direction)
        u = np.cross(direction, [0, 1, 0] if abs(direction[1]) < .99 else [1, 0, 0])
        u *= .5 * width / np.linalg.norm(u)
        v = np.cross(direction, u)
        self.solid(np.array([p + s * (a + b) for p, s in ((start, 1), (end, 0 if pointed else 1))
                             for a in (-u, u) for b in (-v, v)]), tile, tint)

    def turned(self, center, profile, tile, tint, front=False):
        # A vertical section of a turned object, from bottom to top. Rotate the
        # spindle onto +Z for shields, targets and other front-facing disks.
        angle = np.arange(16) * np.pi / 8
        rings = [np.column_stack((radius * np.sin(angle), np.full(16, h), radius * np.cos(angle)))
                 for h, radius in profile]
        for bottom, top in zip(rings, rings[1:]):
            faces = np.array([triangle for i in range(16) for triangle in
                              ((bottom[i - 1], bottom[i], top[i]),
                               (bottom[i - 1], top[i], top[i - 1]))])
            if front:
                faces = faces[:, :, [0, 2, 1]] * [1, -1, 1]
            self.add(faces + center, tile, tint)


def save(name, walls, roof, door):
    doc = dict(asset={"version": "2.0"}, scenes=[{"nodes": []}], scene=0, nodes=[],
               meshes=[], bufferViews=[], accessors=[])
    data = bytearray()

    def accessor(array, kind):
        array = np.ascontiguousarray(array)
        idx = len(doc["accessors"])
        doc["bufferViews"].append(dict(buffer=0, byteOffset=len(data), byteLength=array.nbytes))
        data.extend(array.tobytes())
        entry = dict(bufferView=idx, componentType=5125 if kind == "SCALAR" else 5126,
                     count=len(array), type=kind)
        if kind == "VEC3":
            entry.update(min=array.min(0).tolist(), max=array.max(0).tolist())
        doc["accessors"].append(entry)
        return idx

    for label, mesh, origin in (("Walls", walls, [0, 0, 0]), ("Roof", roof, [0, 1, 0]),
                                ("Door", door, [0, 0, .5])):
        if not mesh.faces:
            continue
        vertices, indices = np.unique(np.concatenate(mesh.faces).reshape(-1, 11).astype("<f4"),
                                      axis=0, return_inverse=True)
        attributes = dict(POSITION=accessor(vertices[:, :3], "VEC3"),
                          NORMAL=accessor(vertices[:, 3:6], "VEC3"),
                          TEXCOORD_0=accessor(vertices[:, 6:8], "VEC2"),
                          COLOR_0=accessor(vertices[:, 8:], "VEC3"))
        idx = len(doc["nodes"])
        doc["nodes"].append(dict(name=label, mesh=idx, translation=origin))
        doc["scenes"][0]["nodes"].append(idx)
        doc["meshes"].append(dict(primitives=[dict(attributes=attributes,
            indices=accessor(indices.reshape(-1).astype("<u4"), "SCALAR"))]))
    doc["buffers"] = [dict(byteLength=len(data))]
    header = json.dumps(doc, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    (output / f"{name}.glb").write_bytes(
        struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(data), len(header), b"JSON")
        + header + struct.pack("<I4s", len(data), b"BIN\0") + data)


# Shared architecture of the garrison. All lengths are in metres. The front
# faces +Z, with the model origin at the middle of the building footprint.
brick = (.95, .96, 1)
dark_oak = (.46, .35, .25)
iron = (.085, .098, .13)
brass = (.77, .47, .14)
red = (.53, .045, .027)


def gable(mesh, width, depth, eaves, ridge, tile=6):
    """Tiled roof with exposed trusses on both ends and a plank soffit."""
    x, z = width / 2, depth / 2
    mesh.box((0, eaves, 0), (width, .13, depth))
    mesh.box((0, ridge, 0), (width + .14, .12, .16))
    n = int(np.ceil(width / 4))
    for s in (-1, 1):
        for i in range(n):
            lo, hi = -x + width * i / n, -x + width * (i + 1) / n
            a, b = [lo, eaves, s * z], [hi, eaves, s * z]
            c, d = [hi, ridge, 0], [lo, ridge, 0]
            mesh.add([[a, b, c][::s], [a, c, d][::s]], tile)
        mesh.box((0, eaves, s * z), (width + .13, .19, .13))
        mesh.add([[[s * x, eaves, s * z], [s * x, eaves, -s * z], [s * x, ridge, 0]]], 1)
        mesh.box((s * x, (eaves + ridge) / 2, 0), (.14, ridge - eaves, .16))
        for end in (-z, z):
            mesh.beam((s * x, eaves, end), (s * x, ridge, 0), .14)
            mesh.beam((s * x, eaves, end * .7), (s * x, eaves + (ridge - eaves) * .78, 0), .1)


def shield(mesh, x, y, z):
    mesh.turned((x, y, z), [(0, .46), (.1, .46), (.1, .395)], 8, brass, front=True)
    mesh.turned((x, y, z), [(.1, .395), (.14, .14)], 8, red, front=True)
    mesh.turned((x, y, z), [(.14, .14), (.23, .09), (.25, 0)], 8, brass, front=True)


def lookout(mesh, half, base, top):
    """Corner supports stay clear of the firing deck and wall entrances."""
    post = .4 if base else .28
    d = half - post / 2
    brace = min(1.18, half * .45)
    for x in (-d, d):
        for z in (-d, d):
            mesh.box((x, (base + top) / 2, z), (post, top - base, post))
            for y in (base + .21, top - .35):
                mesh.box((x, y, z), (post + .05, .18, post + .05), 8, iron)
            mesh.box((x, base + .13, z), (post + .1, .26, post + .1), 3, brick)
            mesh.beam((x, top - brace, z), (x - np.sign(x) * brace, top, z), post * .56)
            mesh.beam((x, top - brace, z), (x, top, z - np.sign(z) * brace), post * .56)
        mesh.box((x, top - .095, 0), (post, .23, 2 * half + .34))
        mesh.box((0, top - .095, x), (2 * half + .34, .23, post))


def outworks(name, mesh):
    if name == "field_gate":
        for x in (-6.5, 6.5):
            mesh.box((x, 3, 0), (1, 6, 4), 2, brick)
            for y in (.36, 5.81):
                mesh.box((x, y, 0), (1, .66, 4.27), 3, brick)
            for z in (-2.05, 2.05):
                mesh.box((x, 3.1, z), (.38, 5, .18))
        for x in (-5.25, -1.75, 1.75, 5.25):
            mesh.box((x, 7.25, 0), (3.5, 2.5, 4), 4, (.87, .7, .51))
        for side in (-1, 1):
            z = side * 2.06
            for y in (6.15, 8.35):
                mesh.box((0, y, z), (14.23, .3, .24))
            for x in range(-7, 8, 2):
                mesh.box((x, 7.25, z), (.21, 2.5, .18))
                mesh.box((x, 6.16, z), (.3, .25, .46))
            for x in range(-6, 7, 2):
                if abs(x) == 6:
                    for dx in (-.94, .94):
                        mesh.beam((x - dx, 6.3, z), (x + dx, 8.25, z), .16)
                    if side == 1:
                        shield(mesh, x, 7.25, 2.17)
                else:
                    mesh.box((x, 7.26, z), (1.12, 1.31, .22), 8, (.021, .03, .04))
                    for dx in (-.56, 0, .56):
                        mesh.box((x + dx, 7.26, z * 1.05), (.1, 1.4, .17))
                    for y in (6.6, 7.94):
                        mesh.box((x, y, z * 1.04), (1.4, .13, .26))
        gable(mesh, 14.4, 4.9, 8.5, 10)
    elif name == "portcullis":
        # Separate moving grille, shared by the historic and player-built gates.
        for x in np.arange(-5.75, 6, .5):
            mesh.box((x, 3.21, 0), (.19, 5.58, .22), 0, dark_oak)
            mesh.box((x, .48, 0), (.23, .22, .25), 8, iron)
            mesh.beam((x, .39, 0), (x, 0, 0), .23, 8, iron, pointed=True)
            for y in (.81, 3.3, 5.75):
                mesh.box((x, y, 0), (.095, .095, .5), 8, brass)
        for y in (.81, 1.64, 2.47, 3.3, 4.13, 4.96, 5.75):
            mesh.box((0, y, 0), (12, .15, .32), 0, dark_oak)
        for y in (.81, 3.3, 5.75):
            mesh.box((0, y, 0), (12, .2, .42), 8, iron)
    elif name == "watch_post":
        lookout(mesh, 2, 0, 3)
        gable(mesh, 4.6, 4.6, 3, 4, 5)
        for x in (-1.86, 1.86):
            shield(mesh, x, 2.17, 2)
    elif name == "beacon":
        # The brazier and its logs support the volumetric flame at Y=3.3.
        for y, h, w in ((.2, .45, 2), (1.66, 2.6, 1.46), (3.01, .31, 1.82)):
            mesh.box((0, y, 0), (w, h, w), 3, brick)
        for x in (-.74, .74):
            for z in (-.74, .74):
                mesh.box((x, 1.7, z), (.2, 2.7, .2))
        mesh.turned((0, 0, 0), [(3.13, .61), (3.26, .77), (3.32, .77), (3.32, 0)], 8, iron)
        for angle in np.arange(12) * np.pi / 6:
            x, z = np.cos(angle), np.sin(angle)
            mesh.beam((.72 * x, 3.26, .72 * z), (.93 * x, 3.98, .93 * z), .072, 8, iron)
            mesh.beam((.54 * x, 3.29, .54 * z), (.28 * x, 3.98, .28 * z), .19, 0, dark_oak)
        mesh.turned((0, 0, 0), [(3.83, .95), (3.94, .95), (3.94, .86), (3.83, .86),
                                (3.83, .95)], 8, iron)
    elif name == "bell_frame":
        for x in (-.82, .82):
            mesh.box((x, 1.28, 0), (.24, 2.56, .28))
            mesh.box((x, .21, 0), (.36, .42, 1.82), 3, brick)
            for z in (-.81, .81):
                mesh.beam((x, .33, z), (x, 1.86, 0), .17)
        mesh.box((0, 2.14, 0), (2, .16, .16), 8, iron)
        gable(mesh, 2.15, 2.1, 2.54, 3)
    elif name == "bronze_bell":
        # Pivot is the headstock; rotate the bell around its horizontal axle.
        mesh.box((0, -.08, 0), (1.34, .24, .27))
        mesh.turned((0, 0, 0), [(-1.31, .63), (-1.24, .63), (-1.1, .52), (-.46, .37),
                                (-.29, .28), (-.23, .13), (-.13, .13)], 8, (.52, .265, .09))
        for y, r in ((-1.25, .648), (-1.05, .53), (-.47, .397)):
            mesh.turned((0, 0, 0), [(y, r), (y + .06, r), (y + .06, r - .05)], 8, brass)
        mesh.turned((0, 0, 0), [(-1.31, 0), (-1.31, .63)], 8, iron)
        mesh.turned((0, 0, 0), [(-1.64, 0), (-1.57, .13), (-1.42, .13), (-1.35, .05),
                                (-1.25, .05)], 8, brass)
    elif name == "barricade":
        mesh.box((0, .7, 0), (6, .23, .27), 0, dark_oak)
        for x in np.arange(-2.7, 3, .6):
            for side in (-1, 1):
                mesh.beam((x, .04, -.48 * side), (x, 1.26, .38 * side), .15)
                mesh.beam((x, 1.24, .36 * side), (x, 1.5, .58 * side), .16, 8, iron, True)
            mesh.box((x, .7, 0), (.21, .3, .32), 8, iron)
    elif name == "ditch":
        # Leave the trench empty; terrain editing provides the excavation.
        for side in (-1, 1):
            for x in range(-5, 6):
                mesh.box((x, -.25, 1.44 * side), (.12, 1.05, .12))
            for y in (-.12, -.37, -.62):
                mesh.box((0, y, 1.51 * side), (10, .23, .12), 1, dark_oak)
    elif name == "wall_stairs":
        for i in range(32):
            h = (i + 1) * .25
            z = 7.75 - .5 * i
            mesh.box((0, h / 2, z), (4, h, .5), 2, brick)
            mesh.box((0, h - .06, z + .22), (4.04, .09, .15), 3, brick)
        for x in (-1.96, 1.96):
            mesh.beam((x, 1, 8), (x, 9, -8), .115)
            for i in range(0, 33, 4):
                mesh.box((x, .49 + .25 * i, 8 - i * .5), (.125, 1.04, .125))


def garrison(name, mesh):
    if name == "training_ground":
        # Target rings share edges rather than overlapping at a distance.
        for x in (-2.1, 2.1):
            for side in (-1, 1):
                mesh.beam((x + side * .49, 0, -2.57), (x, 1.51, -2.57), .13)
            center = (x, 1.25, -2.42)
            mesh.turned(center, [(-.12, 0), (-.12, .7), (.08, .7)], 7, (1, .92, .64), True)
            for i, color in enumerate((red, brick, iron, brick, red)):
                mesh.turned(center, [(.08, (5 - i) * .14), (.08, (4 - i) * .14)], 8, color, True)
        mesh.box((0, .86, -2.5), (.13, 1.72, .14))
        mesh.box((0, 1.31, -2.5), (1.4, .12, .14))
        mesh.turned((0, 0, -2.5), [(.73, 0), (.76, .22), (1.39, .32), (1.56, .14),
                                    (1.56, 0)], 7, (1, .91, .61))
        mesh.turned((0, 0, -2.5), [(1.53, .1), (1.64, .21), (1.88, .19), (1.97, 0)],
                    7, (1, .91, .61))
        for y, r in ((.85, .26), (1.4, .32)):
            mesh.turned((0, 0, -2.5), [(y, r), (y + .08, r)], 8, red)
        for x in (-3.95, 3.95):
            mesh.box((x, .014, 0), (.08, .028, 6), 4, brick)
        mesh.box((0, .014, 2.47), (8, .028, .08), 4, brick)
        return

    if name == "stable":
        for x in (-3.86, 3.86):
            for z in (-2.36, 2.36):
                mesh.box((x, 1.6, z), (.28, 3.2, .28))
                mesh.box((x, .16, z), (.36, .34, .36), 3, brick)
                mesh.beam((x, 2.26, z), (x * .74, 3.2, z), .15)
            for y in (.37, .82, 1.28):
                mesh.box((x, y, 0), (.18, .22, 4.75), 1, brick)
        mesh.box((0, .68, -2.4), (7.8, 1.36, .2), 1, brick)
        for x in (-2.4, 0, 2.4):
            mesh.box((x, 1.78, -2.38), (.16, 2.76, .15))
            mesh.box((x, 1.45, -2.26), (1.7, .47, .2), 7, (1, .91, .68))
            mesh.box((x, 1.22, -2.19), (1.82, .38, .14))
        for x in (-2.6, -1.3, 0, 1.3, 2.6):
            mesh.box((x, 3.11, 0), (.14, .19, 5.46))
        gable(mesh, 8.45, 5.6, 3.2, 4, 7)
        return

    # Gate-facing halls share a masonry footing. Bays keep the brickwork at
    # village scale on the long walls of the keep and the barracks.
    w, h, d = {"barracks": (10, 4, 7), "armory": (6, 3.55, 5),
               "granary": (6, 3.42, 5), "keep": (12, 9.2, 10)}[name]
    wall = 1 if name == "granary" else 4 if name == "barracks" else 2
    bays = int(np.ceil(w / 4))
    levels = int(np.ceil(h / 5))
    for i in range(bays):
        x = (i + .5) * w / bays - w / 2
        for j in range(levels):
            for side in (-1, 1):
                mesh.box((x, (j + .5) * h / levels, side * d / 4),
                         (w / bays, h / levels, d / 2), wall, (1, .93, .81))
    mesh.box((0, .22, 0), (w + .15, .55, d + .15), 3, brick)
    for y in (.57, h - .23):
        mesh.box((0, y, 0), (w + .21, .22, d + .21))
    for x in (-w / 2, w / 2):
        for z in (-d / 2, 0, d / 2):
            mesh.box((x, h / 2, z), (.22, h, .22))
        for side in (-1, 1):
            mesh.beam((x, .72, side * (d / 2 - .14)), (x, h - .35, 0), .16)
    front = d / 2
    if name == "granary":
        gable(mesh, 6.75, 5.88, h, 5, 5)
        mesh.box((0, 1.54, front + .05), (2.24, 1.83, .13), 1, dark_oak)
        for y in (.75, 2.35):
            mesh.box((0, y, front + .14), (2.5, .16, .18))
        for sign in (-1, 1):
            mesh.beam((0, .75, front + .16), (sign * 1.1, 2.36, front + .16), .11)
            x = sign * 2.03
            for y in (1.2, 2.49):
                for line in range(4):
                    mesh.box((x, y + .12 * line, front + .06), (1.06, .08, .22), 0, dark_oak)
        for i in range(3):
            mesh.box((0, .1 + i * .2, front + .72 - .29 * i), (2.36, .2, .3))
        mesh.place("Prop_Barrel_2", (1.45, 1.5, 1.45), (1.78, 0, front + .44))
        mesh.place("Prop_Crate_1", (.8, .72, .76), (-1.6, 0, front + .52))
        return

    mesh.place("Wall_Prop_Door_Ornate", (.87, 1.8, 2.22), (0, 0, front - .28), 3)
    mesh.box((0, 1.21, front + .02), (1.84, 2.42, .12), 0, dark_oak)
    for x in (-1, 1):
        mesh.box((x, 1.31, front + .12), (.19, 2.65, .22), 3, brick)
    mesh.box((0, 2.59, front + .12), (2.32, .23, .24), 3, brick)
    if name == "keep":
        # Four battlemented turrets flank a slate-roofed central hall.
        gable(mesh, 12.5, 10.55, h, 11.42)
        for x in (-5, 5):
            for z in (-4, 4):
                for j in range(3):
                    mesh.box((x, 1.8 + j * 3.6, z), (2.32, 3.6, 2.32), 2, brick)
                    for sign in (-1, 1):
                        mesh.box((x, 2.2 + j * 3.6, z + sign * 1.19),
                                 (.16, 1.33, .07), 8, iron)
                mesh.box((x, 10.96, z), (2.74, .49, 2.74), 3, brick)
                for dx in (-1, 0, 1):
                    for dz in (-1, 0, 1):
                        if dx or dz:
                            mesh.box((x + dx, 11.58, z + dz), (.7, .84, .7), 2, brick)
        mesh.box((0, 4.56, 0), (12.4, .38, 10.4), 3, brick)
        for side in (-1, 1):
            for x in np.arange(-3, 4, 1.5):
                mesh.box((x, 6.93, side * 5.04), (.65, 2, .13), 8, iron)
                for dx in (-.36, .36):
                    mesh.box((x + dx, 6.93, side * 5.11), (.1, 2.28, .19), 3, brick)
                mesh.box((x, 5.86, side * 5.11), (.98, .16, .3), 3, brick)
            x = side * 2.66
            mesh.box((x, 2.77, 5.17), (1.21, 3.16, .08), 8, red)
            for dx in (-.57, .57):
                mesh.box((x + dx, 2.77, 5.22), (.045, 3.15, .046), 8, brass)
            shield(mesh, x, 3.2, 5.22)
        return

    if name == "barracks":
        gable(mesh, 10.65, 7.8, h, 6, 5)
        for x in (-4.25, -2.33, 2.33, 4.25):
            for side in (-1, 1):
                mesh.box((x, 1.95, side * 3.54), (.97, 1.53, .13), 8, iron)
                for dx in (-.5, 0, .5):
                    mesh.box((x + dx, 1.96, side * 3.62), (.12, 1.76, .16))
                for y in (1.18, 2.78):
                    mesh.box((x, y, side * 3.63), (1.19, .15, .17))
        for x in (-3.3, -1.49, 1.49, 3.3):
            mesh.box((x, 2, front), (.21, 4, .3))
            shield(mesh, x, 1.89, front + .18)
        mesh.place("Roof_Prop_Chimney_Stone", (1.42, 1.1, 1.42), (3.5, 4.6, -1))
    else:
        gable(mesh, 6.52, 5.58, h, 5)
        for x in (-2.03, 2.03):
            for y in (.54, 1.46):
                mesh.box((x, y, front + .29), (1.54, .2, .25))
            for dx in (-.55, -.27, 0, .27, .55):
                mesh.box((x + dx, 1.3, front + .42), (.066, 2.6, .066))
                mesh.beam((x + dx, 2.56, front + .42), (x + dx, 2.98, front + .42),
                          .18, 8, (.41, .44, .5), True)
            shield(mesh, x, 1.16, front + .52)
        mesh.place("Roof_Prop_Chimney_Stone", (1.46, 1.3, 1.46), (-1.93, 3.36, -.96))


def wall_masonry(mesh, *, tower):
    # The wall walk and the last stair tread share Y=8. Keep the level
    # paving inside the footprint and project the stone lip below it.
    stone = (.95, .96, 1)
    rock = (.62, .61, .6)
    # Adjacent walls and towers have flush facades. Give their bevels
    # different slopes so the projecting corners meet along an edge.
    shoulder = 7.66 if tower else 7.6
    for x in (-1, 1):
        for z in ((-1, 1) if tower else (0,)):
            # Split long spans into bays so the texture keeps its scale.
            def course(y, projection):
                if tower:
                    radius = 5 + projection
                    return sorted((0, x * radius)), y, sorted((0, z * radius))
                return sorted((0, x * 5)), y, (-2 - projection, 2 + projection)

            floor = course(-.04, .1 if tower else .075)
            sill = course(1.25, .15 if tower else .11)
            base = course(1.4, 0)
            body = course(7.4, 0)
            rim = course(shoulder, .26)
            deck = course(8, 0)
            for lower, upper, tile, tint in ((floor, sill, 3, rock), (sill, base, 3, stone),
                                             (base, body, 2, stone), (body, rim, 3, rock),
                                             (rim, deck, 3, stone)):
                mesh.solid(np.array([[xs[i], y, zs[j]] for i in (0, 1)
                                     for xs, y, zs in (lower, upper) for j in (0, 1)]), tile, tint)


def wall_tower(mesh):
    # Continue the 8 m wall walk onto the open platform. Only corner
    # supports connect the paving to the slate roof above the archers.
    stone = (.95, .96, 1)
    wall_masonry(mesh, tower=True)
    lookout(mesh, 5, 8, 13)
    mesh.box((0, 13.12, 0), (10.7, .24, 10.7))
    # Revolve the roof in bays to keep the slate rows horizontal.
    start = len(mesh.faces)

    def ring(y, radius, top, upper, tile, tint):
        half = np.tan(np.pi / 16)
        a, b = [-radius * half, y, radius], [radius * half, y, radius]
        c, d = [upper * half, top, upper], [-upper * half, top, upper]
        mesh.add([[a, b, c], [a, c, d]], tile, tint)

    timber = (.62, .46, .34)
    ring(13.05, 0, 13.05, 5.91, 0, timber)
    ring(13.05, 5.91, 13.34, 5.91, 0, timber)
    ring(13.34, 5.91, 14.65, 4.36, 6, stone)
    ring(14.65, 4.36, 19, 0, 6, stone)
    bay = np.concatenate(mesh.faces[start:])
    for angle in np.arange(1, 16) * np.pi / 8:
        c, s = np.cos(angle), np.sin(angle)
        copy = bay.copy()
        for axes in ([0, 2], [3, 5]):
            copy[:, :, axes] = bay[:, :, axes] @ [[c, -s], [s, c]]
        mesh.faces.append(copy)
    mesh.box((0, 18.96, 0), (.35, .67, .35))
    mesh.box((0, 19.46, 0), (.18, .48, .18), 8, (.62, .4, .17))


def gate_arch(mesh):
    # The block starts at the 6 m lintel. Keep all masonry out of the passage.
    def relief(points, front, depth, tile, tint):
        """Extrude a counterclockwise profile into the facade."""
        face = np.column_stack((points, np.full(len(points), front)))
        back = face - [0, 0, depth]
        triangles = [[face[0], p, q] for p, q in zip(face[1:], face[2:])]
        for i in range(len(face)):
            triangles.extend([[face[i - 1], back[i - 1], back[i]], [face[i - 1], back[i], face[i]]])
        mesh.add(triangles, tile, tint)

    stone = (.93, .94, 1)
    iron = (.034, .032, .03)
    for x in (-6, 0, 6):
        mesh.box((x, 1.49, 0), (6, 2.98, 3.6), 2, stone)
        mesh.box((x, 4.5, 0), (6, 3, 4.1), 4, (.92, .77, .56))
        for y in (3, 5.87):
            mesh.box((x, y, 0), (6, .30, 4.92))
        mesh.box((x, 6, 0), (6, .12, 6))  # Soffit under the projecting slate roof.
    # Repeat the arch, hoarding and eaves on the city side.
    for turn in range(2):
        start = len(mesh.faces)
        for x in (-7.54, 7.54):
            mesh.box((x, -2.96, 2.02), (2.95, 6.08, .46), 2, stone)
            mesh.box((x, -5.49, 2.14), (3.03, 1.1, .55), 3, (.65, .62, .6))
            mesh.box((x, .15, 2.2), (3.05, .3, .49), 3, stone)
        # Raised grille recessed under a segmented arch with a proud keystone.
        for i in range(21):
            a, b = np.pi * (np.array([i, i + 1]) + [.017, -.017]) / 21
            key = i == 10
            w, h = (6.74, 2.88) if key else (6.65, 2.65)
            inner_a = (6 * np.cos(a), 2.04 * np.sin(a))
            inner_b = (6 * np.cos(b), 2.04 * np.sin(b))
            relief([(0, 0), inner_a, inner_b], 1.98, .2, 8, (.01, .014, .017))
            shade = 1 if key else .74 + (i % 3) * .09
            relief([inner_a, (w * np.cos(a), h * np.sin(a)), (w * np.cos(b), h * np.sin(b)),
                    inner_b], 2.62 if key else 2.48, .6, 3, (shade,) * 3)
        for x in np.arange(-5.5, 6, .5):
            h = 2.1 * np.sqrt(1 - (x / 6) ** 2)
            mesh.box((x, h / 2, 2.06), (.115, h, .2))
        for y in (.15, .82, 1.47):
            mesh.box((0, y, 2.2), (12 * np.sqrt(1 - (y / 2.1) ** 2), .125, .11))
        # Timber gallery with recessed barred windows and diagonal end braces.
        for x in range(-9, 10, 2):
            mesh.box((x, 4.48, 2.3), (.20, 3.04, .24))
            mesh.box((x, 2.87, 2.36), (.28, .46, .48))
            mesh.box((x, 5.88, 2.57), (.21, .28, .85))
        for x in range(-8, 9, 2):
            if abs(x) == 8:
                for direction in (-1, 1):
                    dx = direction * .86
                    relief([(x - dx - .095, 3.16), (x - dx + .095, 3.16),
                            (x + dx + .095, 5.74), (x + dx - .095, 5.74)],
                           2.37 + direction * .012, .13, 0, (.6, .46, .35))
                continue
            mesh.box((x, 4.55, 2.11), (.98, 1.58, .18), 8, (.026, .04, .055))
            for dx in (-.54, .54):
                mesh.box((x + dx, 4.55, 2.31), (.12, 1.68, .18))
            for dx in (-.24, 0, .24):
                mesh.box((x + dx, 4.55, 2.3), (.052, 1.6, .06), 8, iron)
            for y in (3.73, 5.36):
                mesh.box((x, y, 2.34), (1.32, .14, .26))
        for x in (-6, 0, 6):
            mesh.add([[[x - 3, 6, 3], [x + 3, 6, 3], [x + 3, 9, 0]],
                      [[x - 3, 6, 3], [x + 3, 9, 0], [x - 3, 9, 0]]], 6)
            mesh.box((x, 6, 2.96), (6, .18, .22))
        if turn:
            for faces in mesh.faces[start:]:
                faces[:, :, [0, 2, 3, 5]] *= -1
    mesh.box((0, 9, 0), (18.3, .19, .31))
    # Inlay the wind rose and hem in a single cloth surface. Overlaid colours
    # would fight for depth when viewed from the road far outside the city.
    gold = (.96, .59, .15)
    red = (.52, .037, .023)
    star = [(0, .81), (-.13, -.16), (-.66, -.35), (-.13, -.54),
            (0, -1.51), (.13, -.54), (.66, -.35), (.13, -.16)]

    def cloth(w, tip):
        return [(0, 2.41), (-w, 2.41), (-w, -.35), (-w, tip + .78),
                (0, tip), (w, tip + .78), (w, -.35), (w, 2.41)]

    field, hem = cloth(.89, -3.46), cloth(.96, -3.6)
    for x in (-7.68, 7.68):
        mesh.box((x, 2.46, 2.61), (2.42, .13, .16))
        for dx in (-1.1, 1.1):
            mesh.box((x + dx, 2.46, 2.35), (.13, .2, .74), 8, iron)
            mesh.box((x + dx, 2.46, 2.73), (.16, .16, .08), 8, gold)
        faces, colors = [], []
        for i in range(8):
            j = (i + 1) % 8
            faces.append([(0, -.35), star[i], star[j]])
            colors.append(gold)
            for inner, outer, color in ((star, field, red), (field, hem, gold)):
                faces.extend([[inner[i], outer[i], outer[j]], [inner[i], outer[j], inner[j]]])
                colors.extend([color, color])
        points = np.dstack((faces, np.full((len(faces), 3), 2.6)))
        mesh.add(points + [x, 0, 0], 8, colors)


def defenses(name, mesh):
    # The curtain covers one bay. Shorter runs are fitted at placement.
    stone = (.95, .96, 1)
    trim = (.55, .52, .48)
    dark = (.028, .033, .035)
    if name == "curtain_wall":
        wall_masonry(mesh, tower=False)
        for sign in (-1, 1):
            for x in np.arange(-4.375, 5, 1.25):
                mesh.box((x, 7.1, 2.1 * sign), (.39, .55, .2), 3, stone)
                mesh.box((x, 7.26, 2.17 * sign), (.47, .21, .23), 3, stone)
            for y, w, depth, h in ((.87, 1.38, .36, 1.74), (1.77, 1.43, .40, .19),
                                   (3.98, 1.03, .21, 4.5), (6.29, 1.18, .3, .22),
                                   (6.89, 1.35, .35, 1.03)):
                mesh.box((0, y, (2 + depth / 2) * sign), (w, h, depth), 3, (1, .98, .95))
    elif name == "merlon":
        mesh.box((0, .69, 0), (2.4, 1.38, 4.2), 2, stone)
        mesh.box((0, 1.4, 0), (2.52, .2, 4.38), 3, stone)
        for s in (-1, 1):
            mesh.box((0, .7, s * 2.11), (.13, .88, .03), 8, dark)
            mesh.box((0, .22, s * 2.16), (.55, .1, .18), 3, trim)
    elif name == "wall_tower":
        wall_tower(mesh)
    elif name == "gate_arch":
        gate_arch(mesh)
    elif name in halls:
        garrison(name, mesh)
    else:
        outworks(name, mesh)


def build(name):
    walls, roof, door = Mesh(), Mesh(), Mesh()
    if name in fortifications:
        walls = Mesh(min_span=4.8)
        defenses(name, walls)
    elif name == "waterwheel":
        # The water simulation samples immersion at the bottom paddle.
        radius_scale = 2.57 / np.max(abs(part("Waterwheel_1")[0][:, :, 1]))
        walls.place("Waterwheel_1", (.96, radius_scale, radius_scale))
        # Continue the kit's short hub through the bank into the mill wall.
        walls.box((1.39, 0, 0), (2.16, .32, .32))
    elif name == "well":
        walls.place("Prop_Well_1", (1, .66, 1))
    elif name == "tent":
        walls.place("Canopy_Full", (.88, .825, .77))
    else:
        tower = name in ("keep_tower", "watchtower", "gatehouse", "belfry")
        open_sides = name in ("market", "canopy", "pavilion", "workshop", "smithy")
        floors = 3 if tower or name == "guildhall" else 2 if name in (
            "town", "town_end", "inn", "shop", "shop_end") else 1
        stone = tower or name in ("guildhall", "mill")
        wood = name in ("warehouse", "harbour", "woodcutter")
        if not open_sides:
            finish = 2 if stone else 1 if wood else 4
            wash = (1, .84, .64) if name in ("inn", "shop", "cottage_end") else (1, .96, .92)
            body = 15 / 19.5 if name == "belfry" else 1
            if name == "gatehouse":
                # Match the coursing on the adjacent curtain wall and gate arch.
                for x in (-.2415, .2415):
                    for z in (-.2415, .2415):
                        for floor in range(floors):
                            walls.box((x, (floor + .5) / floors, z), (.483, 1 / floors, .483),
                                      finish, wash)
                # Bring the curtain abutments out to the lot edges without
                # burying the windows in the recessed upper storeys.
                for x in (-.49, .49):
                    for y in (.125, .375):
                        walls.box((x, y, 0), (.02, .25, .4), 2, wash)
                    walls.box((x, .5, 0), (.034, .02, .425), 3, wash)
            else:
                walls.box((0, body / 2, 0), (.966, body, .966), finish, wash)
            if name == "belfry":
                for x in (-.417, .417):
                    for z in (-.417, .417):
                        walls.box((x, .88, z), (.166, .24, .166), 3, wash)
                for side, anchor in enumerate(((.417, .84, -.166), (-.166, .84, -.417),
                                               (-.417, .84, .166), (.166, .84, .417))):
                    walls.place("Stone_Arch", (.166, .05, .334), anchor, side)
            walls.box((0, .085 / floors, 0), (1, .17 / floors, 1), 3, (1, 1, 1))
            if not tower:
                for x in (-.155, .155):
                    walls.box((x, .5, 0), (.021, 1, .991))
                    walls.box((0, .5, x), (.991, 1, .021))
            # Both kit parts share the same anchor and opening. The runtime
            # preserves these metre dimensions regardless of the lot's aspect.
            sill = .75 if name == "mill" else 0
            door.place("Stucco_Doorway_Narrow_Tall", (.75, 1.44, 1.72), (0, sill, -.254), 3)
            door.place("Wall_Prop_Door_Simple", (.75, 1.60, 1.72), (0, sill, -.254), 3)
            door.box((0, sill + 1.08, -.22), (1.71, 2.16, .44))
            for level in range(floors):
                storey = body / floors
                walls.box((0, (level + .95) * storey, 0), (1, .065 * storey, 1))
                for side in range(4):
                    if tower and level == 0:
                        continue
                    for u in (-.305, .305):
                        x, z = [(.47, u), (u, -.47), (-.47, -u), (-u, .47)][side]
                        width = .16 if name in ("mill", "belfry") else .083 if tower else .115
                        walls.place("Stucco_Window_Double_Narrow_Tall", (.048, .49 * storey, width),
                                    (x, (level + .055) * storey, z), side)
        for x in (-.48, .48):
            for z in (-.48, .48):
                walls.box((x, .5, z), (.052, 1, .052))
            walls.box((x, .96, 0), (.064, .08, 1.06))
            walls.box((0, .96, x), (1.06, .08, .064))
        if name in ("market", "workshop"):
            walls.box((0, .17, .26), (.94, .34, .36), 1)
            walls.place("Prop_Crate_1", (.23, .28, .25), (.24, .34, .25))
        if name in ("shop", "shop_end", "inn"):
            door.place("Wall_Prop_Sign_1", (1.45, 1.20, 1.20), (1.42, 1.57, .61), 3)
        if name in ("shop", "shop_end"):
            # Match the two solid shop posts and counter in the city lanes.
            for x in (-3, 3):
                door.box((x, 1.575, 2.3), (.2, 3.15, .2))
            door.box((0, 3.2, 1.1), (6.75, .16, 2.7), 8, (.52, .22, .12))
            door.box((2, .47, 2.3), (2, .94, .84), 1)
            door.place("Prop_Crate_1_Open", (.63, .52, .61), (2.44, .94, 2.3))
        if name == "smithy":
            # The forge opens along local +Z. Match the hearth, chimney and anvil in layout.cpp.
            walls.box((0, .5, -.385), (1, 1, .23), 2, (1, 1, 1))
            walls.box((-.445, .5, 0), (.11, 1, 1), 2, (1, 1, 1))
            walls.box((0, .215, -.29), (.333, .43, .27), 3, (1, 1, 1))
            walls.place("Stone_Arch_Outer", (.093, .19, .13), (.065, .43, -.215), 3)
            walls.place("Roof_Prop_Chimney_Stone", (.44, .98, .308), (.0556, .93, -.3846))
            for z in (-.25, -.06, .13, .32):
                walls.box((0, .93, z), (.98, .092, .022))
            walls.box((-.011, .115, .208), (.13, .23, .093))
            walls.box((-.011, .29, .208), (.06, .16, .045), 8, (.08, .08, .08))
            walls.box((-.011, .34, .223), (.11, .06, .16), 8, (.13, .14, .15))
            walls.box((-.322, .285, .019), (.089, .05, .27), 1)
            for x in (-.352, -.292):
                for z in (-.10, .138):
                    walls.box((x, .13, z), (.022, .26, .015))
            walls.place("Prop_Crate_1_Open", (.069, .125, .045), (-.32, .31, -.062))
            walls.place("Prop_Barrel_2", (.18, .47, .126), (.24, 0, -.21))
        if tower or name == "pavilion":
            roof.box((0, -.017, 0), (1.165, .04, 1.165))
            for turn in range(4):
                p = np.array([[[-.58, 0, .58], [.58, 0, .58], [0, 1, 0]]])
                for _ in range(turn):
                    p = p[:, :, [2, 1, 0]] * [1, 1, -1]
                roof.add(p, 6)
        else:
            tile = 7 if name == "woodcutter" else 6 if name in (
                "inn", "mill", "guildhall", "warehouse", "harbour", "town_end") else 5
            for turn in (0, 2):
                for z in (-.375, -.125, .125, .375):
                    roof.place("Roof_Straight_Side_Eave", (.50, .88, .25),
                               (.25 if turn == 0 else -.25, -.055, z), turn, tile)
            roof.box((0, 1, 0), (.045, .055, 1.05))
            if not open_sides:
                for z in (-.502, .502):
                    p = [[-.51, -.06, z], [.51, -.06, z], [0, .975, z]]
                    roof.add([p if z > 0 else p[::-1]], finish, wash)
                    roof.box((0, -.015, z), (1.04, .066, .034))
                    for x in (-.25, 0, .25):
                        h = .94 - 2 * abs(x)
                        roof.box((x, h / 2, z), (.025, h, .026))
                if name not in ("warehouse", "mill", "guildhall"):
                    roof.place("Roof_Prop_Chimney_Stone", (.18, .65, .18), (-.21, .025, -.29))
            # Street-facing doors are local +Z. A quarter turn onto a north-south
            # lane swaps the axes of the ridge in the world.
            if name in ("shop", "town", "merchant", "cottage", "inn", "guildhall",
                        "warehouse", "harbour", "smithy"):
                for faces in roof.faces:
                    faces[:, :, [0, 2, 3, 5]] = faces[:, :, [2, 0, 5, 3]] * [1, -1, 1, -1]
    save(name, walls, roof, door)


halls = ("barracks", "stable", "training_ground", "armory", "granary", "keep")
fortifications = ("curtain_wall", "merlon", "wall_tower", "gate_arch", "field_gate", "portcullis",
                  "watch_post", "beacon", "barricade", "ditch", "wall_stairs", "bell_frame",
                  "bronze_bell") + halls
names = """gatehouse keep_tower shop_end shop town_end gabled_home town merchant guildhall
market cottage_end inn cottage smithy well belfry tent woodcutter warehouse harbour
homestead canopy workshop watchtower pavilion mill waterwheel""".split() + list(fortifications)
for key in names:
    build(key)
config = """material:
  metallic: 0
  roughness: 1
  base_color_texture: textures/buildings/albedo.jpg
  metallic_roughness_texture: textures/buildings/arm.jpg
  normal_texture: textures/buildings/normal.jpg
models:
"""
(runtime / "presentation/buildings.yaml").write_text(config + "".join(
    f"  {key}: models/buildings/village/{key}.glb\n" for key in names))
