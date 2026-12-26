"""Build habitat-specific crowns on the original oak's harvestable stem (NumPy and Pillow)."""
import json
from math import tau
from random import Random
import struct

import numpy as np

from bark import bark_maps, encode
from vegetation import Plant, folder, radial, save, spiral, unit, up


class Oak:
    def __init__(self, stage):
        raw = (folder / "oak" / f"oak{stage}.glb").read_bytes()
        size = struct.unpack_from("<I", raw, 12)[0]
        self.doc = json.loads(raw[20:20 + size])
        self.data = memoryview(raw)[28 + size:]

    def read(self, index):
        item = self.doc["accessors"][index]
        view = self.doc["bufferViews"][item["bufferView"]]
        width = {"VEC2": 2, "VEC3": 3, "VEC4": 4, "SCALAR": 1}[item["type"]]
        dtype = np.dtype({5126: "<f4", 5125: "<u4", 5123: "<u2"}[item["componentType"]])
        return np.ndarray((item["count"], width), dtype=dtype, buffer=self.data,
                          offset=view.get("byteOffset", 0) + item.get("byteOffset", 0),
                          strides=(view.get("byteStride", width * dtype.itemsize), dtype.itemsize))

    def wood(self):
        for mesh in self.doc["meshes"]:
            name = mesh["name"]
            if name == "Oak leaves" or name.startswith("Torn oak fibre"):
                continue
            p = mesh["primitives"][0]
            pos = self.read(p["attributes"]["POSITION"])
            normals = self.read(p["attributes"]["NORMAL"])
            faces = self.read(p["indices"]).reshape(-1, 3)
            if len(pos) > 2000:
                # Branches are disconnected from the main stem. Weld UV seams for
                # connectivity only, keeping the original vertices and cut geometry.
                _, ids = np.unique(pos.round(4), axis=0, return_inverse=True)
                shared = ids.ravel()[faces]
                keep = shared[(pos[faces, 1].min(axis=1) < 1.2)]
                while True:
                    selected = np.isin(shared, keep).any(axis=1)
                    grown = shared[selected]
                    if len(grown) == len(keep):
                        break
                    keep = grown
                faces = faces[selected]
            # Coincident corners along the original split leave zero-area cut faces.
            a, b, c = pos[faces].transpose(1, 0, 2)
            faces = faces[np.any(np.cross(b - a, c - a) != 0, axis=1)]
            vertices, remap = np.unique(faces, return_inverse=True)
            uv = self.read(p["attributes"]["TEXCOORD_0"])[vertices]
            tangent = self.read(p["attributes"]["TANGENT"])[vertices]
            yield name, pos[vertices], normals[vertices].astype(float), remap.reshape(-1, 3), uv, tangent


def combine(*parts):
    out = Plant(parts[0].name)
    for p in parts:
        out.wood.extend(p.wood)
        if not p.points:
            continue
        out.faces.extend(np.asarray(p.faces) + len(out.points))
        out.points.extend(p.points)
        out.uv.extend(p.uv)
        out.foliage = p.foliage or out.foliage
        out.normals.extend(p.normals)
        out.colors.extend(p.colors)
    return out


def trunk(wood, albedo=None):
    out = Plant("Stem")
    for name, points, normals, faces, uv, tangent in wood:
        x, y, z = points.T
        if name in ("Stump cut face", "Broken log end"):
            tint = [.57, .31, .135] * (.89 + .11 * np.sin(105 * np.hypot(x + .12, z)))[:, None]
        else:
            # Two repeats around the trunk, keeping the original unwrap and tangent space.
            uv = uv * .5
            tint = np.array([1., .98, .94]) * (.67 + .33 * np.minimum(1, y))[:, None]
            if albedo is None:
                out.wood.append((points, normals, uv, tangent, tint, faces))
                continue
            u, v = (uv % 1 * albedo.shape[1::-1]).astype(int).T
            tint *= albedo[v, u]
        out.surface(points, tint, faces, normals=normals)
    return out


# Attachment points follow the centreline of the original main stem. Above the
# final log, the central leader is part of the crown removed during pruning.
def spine(y):
    heights = [0, 1, 2.25, 3.25, 3.75, 4.2, 4.7, 5.16, 5.68, 6.17, 7.12, 10]
    x = np.interp(y, heights, [0, -.12, -.18, -.01, .12, .23, .395, .514, .515, .56, .675, .81])
    z = np.interp(y, heights, [0, -.06, -.11, -.07, -.06, -.01, -.05, -.14, -.20, -.25, -.216, -.16])
    return np.array([x, y, z])


def grow(kind, height, green):
    """Produce the branch skeleton and sprays once, then thin the same crown for each LOD."""
    rand = Random(kind).uniform
    branches, twigs, leaves = [], [], []
    if height > 7:
        branches.append(([spine(y) for y in (5.15, 6.17, 7.1, height)], [.088, .067, .047, .008]))
    evergreen = kind in ("pine", "spruce")
    count = {"spruce": 92, "pine": 37, "birch": 32, "willow": 31}[kind]
    for i in range(count):
        t = (i + rand(.1, .9)) / count
        angle = i * spiral + rand(-.33, .33)
        direction = radial(angle)
        side = np.cross(direction, up)
        low = {"spruce": 1.3, "pine": 3.5, "birch": 2.2, "willow": 2.05}[kind]
        y = low + (height - low) * t
        p = spine(y)
        if kind == "spruce":
            reach = (2.16 * (1 - t) ** .82 + .08) * rand(.68, 1.16)
            rise = rand(-.53, -.06) * (1 - t) + t * .36
        elif kind == "pine":
            reach = rand(1.62, 3.32) * (1 - t) ** .44 + .27
            rise = rand(.64, 1.72) * (1 - .55 * t)
        elif kind == "birch":
            reach = rand(1.25, 2.05) * (1 - t) ** .47 + .13
            rise = rand(.55, 1.82) * (1 - .7 * t)
        else:
            reach = rand(1.86, 3.37) * (1 - t) ** .32
            rise = rand(1.1, 2.5) * (1 - t) + .25
        end = p + direction * reach + up * rise
        elbow = p + direction * (.48 * reach) + side * rand(-.22, .22) * reach
        elbow += up * (rise * .48 + (rand(.3, .74) * min(1., reach) if kind == "willow" else -.16))
        radius = .019 + .041 * reach
        branches.append(([p, elbow, end], [radius, radius * .55, .009]))
        forks = 9 if evergreen else 13
        for j in range(forks):
            f = (j + rand(.4, .94)) / forks
            start = p + (elbow - p) * (2 * f) if f < .5 else elbow + (end - elbow) * (2 * f - 1)
            wing = (-1) ** j * side
            delta = wing * (.2 + rand(.12, .35) * reach) * (1.12 - f * .69)
            delta += direction * rand(.13, .52) + up * rand(-.19, .41)
            if kind == "spruce":
                delta *= 1 - .73 * t ** 3
            if evergreen:
                delta += up * (-.24 if kind == "spruce" else .22)
            tip = start + delta
            twigs.append((start, tip))
            warmth = rand(-.18, .18)
            shade = green * [1 + warmth, 1., 1 - warmth] * rand(.62, 1.24) * (.71 + .48 * t)
            if kind == "willow":
                drop = min(tip[1] - .74, rand(.97, 3.04))
                bend = tip + .23 * direction - .35 * drop * up
                tassel = tip + .33 * direction - drop * up + rand(-.16, .16) * wing
                twigs.extend([(tip, bend), (bend, tassel)])
            for k in range(22 if evergreen else 33):
                u = rand(.02, 1)
                if kind == "willow" and k > 3:
                    root = tip + (bend - tip) * (u / .35) if u < .35 else bend + (tassel - bend) * ((u - .35) / .65)
                    blade = radial(k * spiral) * rand(.046, .152) - up * rand(.18, .38)
                    width = rand(.014, .039)
                elif evergreen:
                    root = start + u * delta
                    blade = direction * rand(.08, .34) + wing * rand(-.21, .25)
                    blade += up * (rand(-.36, .08) if kind == "spruce" else rand(-.09, .32))
                    if kind == "spruce":
                        blade *= 1 - .56 * t ** 4
                    width = min(rand(.038, .085), .32 * np.linalg.norm(blade))
                else:
                    root = start + u * delta
                    blade = radial(k * spiral) * rand(.07, .23) + up * rand(-.21, .16)
                    width = rand(.045, .091)
                leaves.append((root, blade, width, shade * rand(.72, 1.28)))
    return branches, twigs, leaves


def crown(kind, skeleton, level, bark):
    out = Plant(kind.title())
    branches, twigs, leaves = skeleton
    for points, radii in branches:
        if level == 2:
            out.stem(points[0], points[-1], radii[0], radii[-1], bark)
        else:
            out.limb(points, radii, bark, 6 if not level else 4)
    if level == 0:
        for a, b in twigs:
            out.stem(a, b, .016, .004, bark * .7)

    # Retain projected leaf area when merging individual leaves into sprays.
    rng = np.random.default_rng(17)
    # At middle distances a single tapered triangle replaces each needle spray.
    # Spend the saved triangles on narrower, more numerous sprays instead of broad cards.
    needles = kind in ("pine", "spruce")
    budget = [15000, 5550, 1420][level]
    n = min(len(leaves), budget * 2 if level and needles else budget)
    chosen = rng.choice(len(leaves), n, replace=False)
    roots, blades, widths, colors = (np.asarray(values)[chosen] for values in zip(*leaves))
    center = roots + .5 * blades
    size = np.sqrt(len(leaves) / n) * (.88 if kind == "spruce" else 1)
    wing = np.cross(up, blades)
    wing /= np.linalg.norm(wing, axis=1, keepdims=True)
    normal = np.cross(blades, wing)
    normal /= np.linalg.norm(normal, axis=1, keepdims=True)
    tilt = rng.uniform(-1.14, 1.14, (n, 1))
    wing = (np.cos(tilt) * wing + np.sin(tilt) * normal) * (widths[:, None] * size)
    half = blades * (.5 * size)
    fold = np.cross(wing, half)
    fold /= np.linalg.norm(fold, axis=1, keepdims=True)
    # The near mesh has a raised midrib. Split evergreen sprays into tapering
    # fingers and give the two broadleaf species different outlines.
    if level and needles:
        profile = [(-.92, -.82), (-.88, .82), (1.18, .03)]
        pattern = [[0, 1, 2]]
    elif level:
        profile = [(-1, 0), (-.16, 1), (1, 0), (-.16, -1)]
        pattern = [[0, 1, 2], [0, 2, 3]]
    else:
        if needles:
            profile = [(-1, 0), (.36, 1.17), (-.28, .37), (.84, .69), (.03, .22),
                       (1, 0), (.03, -.22), (.8, -.65), (-.28, -.37), (.43, -1.09)]
        elif kind == "birch":
            profile = [(-1, 0), (-.64, .86), (-.14, 1), (.53, .49), (1, 0),
                       (.52, -.57), (-.12, -.99), (-.71, -.74)]
        else:
            profile = [(-1, 0), (-.32, .9), (.32, .84), (1, 0), (.25, -.9), (-.44, -.88)]
        mid = len(profile)
        pattern = [[mid, i, (i + 1) % mid] for i in range(mid)]
        profile.append((-.78 if needles else -.1, 0))
    vertices, tints = [], []
    bend = fold * widths[:, None] * size
    for i, (along, across) in enumerate(profile):
        ridge = .23 if not level and i == mid else -.11 * along ** 2
        vertices.append(center + along * half + across * wing + ridge * bend)
        tints.append(colors * (1 + .23 * along + .07 * across))
    vertices = np.stack(vertices, axis=1)
    tint = np.stack(tints, axis=1)
    faces = len(profile) * np.arange(n)[:, None, None] + pattern
    uv = None
    if level < 2:
        # The raised rib and the photographed midrib run from the same base to tip.
        along, across = np.asarray(profile).T
        u = .5 + .5 * across / np.max(abs(across))
        v = (along.max() - along) / np.ptp(along)
        uv = np.tile(np.column_stack((u, v)), (n, 1))
        uv.reshape(n, -1, 2)[::2, :, 0] = 1 - u
    out.surface(vertices.reshape(-1, 3), tint.reshape(-1, 3), faces.reshape(-1, 3),
                blade=True, uv=uv)
    return out


def distant(kind, height, bark, green, skeleton, level):
    # Beyond 125 m only the outline, tiering and broad tonal variation survive.
    out = Plant(kind.title())
    out.limb([spine(0), spine(3.5), spine(height)], [.39, .2, .028], bark, 4)
    rng = Random(kind)
    if level == 3:
        for points, _ in skeleton[0][1::2]:
            out.stem(points[0], points[-1], .08, .025, bark)
        count = 156
        samples = rng.sample(skeleton[2], count)
        for root, blade, _, shade in samples:
            along = unit(blade)
            width = .61 if kind == "willow" else .72
            out.leaf(root - along * .7, along * 1.48, width, shade, textured=False)
    else:
        layers = {
            "birch": [(2.55, 4.1, 2.22), (3.74, 6.52, 1.97), (5.6, 9.2, 1.46)],
            "pine": [(3.62, 5.07, 3.32), (4.45, 6.62, 2.98), (5.32, 7.97, 2.25)],
            "spruce": [(1.06, 4.2, 2.39), (2.8, 5.9, 2.13), (4.5, 7.69, 1.66), (6.2, 10.2, 1.17)],
            "willow": [(.8, 5.2, 3.57), (1.9, 6.35, 3.24), (3.15, 7.64, 2.74)]
        }
        for low, high, width in layers[kind]:
            mid = low + (high - low) * (.13 if kind == "spruce" else .53)
            points = [spine(low), spine(high)]
            colors = [green * .44, green * 1.3]
            faces = []
            for i in range(8):
                a = tau * i / 8 + mid
                points.append(spine(mid) + radial(a) * width * rng.uniform(.74, 1.12)
                              + up * rng.uniform(-.24, .24))
                colors.append(green * rng.uniform(.7, 1.11))
                j = (i + 1) % 8
                faces.extend([(0, i + 2, j + 2), (1, j + 2, i + 2)])
            out.surface(points, colors, faces)
    return out


if __name__ == "__main__":
    cuts = ["", "-cut-01", "-cut-02", "-cut-03"]
    stages = {s: list(Oak(s).wood()) for s in cuts + ["-pruned", "-stump", "-pruned-0",
                                                     "-pruned-1", "-pruned-2"]}
    oak = Oak("-pruned")
    samplers = oak.doc["animations"][0]["samplers"]
    motion = (oak.read(samplers[0]["input"]), oak.read(samplers[0]["output"]),
              oak.read(samplers[1]["output"]))
    for species, height, foliage in [
            ("birch", 8.71, [.114, .202, .042]),
            ("spruce", 9.68, [.036, .094, .055]),
            ("pine", 7.44, [.064, .132, .059]),
            ("willow", 6.91, [.126, .198, .065])]:
        output = folder / species
        output.mkdir(exist_ok=True)
        maps = bark_maps(species)
        albedo = (np.asarray(maps[0]) / 255.) ** 2.2
        bark = albedo.mean(axis=(0, 1))
        green = np.array(foliage)
        # The cuts and moving sections reuse smaller maps to limit resident texture memory.
        full, cut = encode(maps, 1024), encode(maps, 512)
        skeleton = grow(species, height, green)
        canopy = crown(species, skeleton, 0, bark)
        for stage in cuts:
            save(output / f"{species}{stage}.glb", combine(canopy, trunk(stages[stage])),
                 textures=cut if stage else full)
        stump = trunk(stages["-stump"])
        stem = trunk([m for m in stages["-pruned"] if not m[0].startswith("Stump")])
        save(output / f"{species}-felling.glb", stump, motion=motion, falling=combine(canopy, stem),
             textures=cut)
        save(output / f"{species}-stump.glb", stump, motion=motion, textures=cut)
        for i in range(3):
            section = trunk(stages[f"-pruned-{i}"])
            save(output / f"{species}-pruned-{i}.glb", None, motion=motion, falling=section, textures=cut)
        for level in (1, 2):
            model = crown(species, skeleton, level, bark)
            if level == 1:
                model = combine(model, trunk(stages[""], albedo))
            else:
                model.limb([spine(y) for y in [0, 2, 4.2, 6.17, 7.1]],
                     [.39, .27, .16, .065, .028], bark, 6)
            save(output / f"{species}-lod-{level}.glb", model, level=level)
        for level in (3, 4):
            model = distant(species, height, bark, green, skeleton, level)
            save(output / f"{species}-lod-{level}.glb", model)
