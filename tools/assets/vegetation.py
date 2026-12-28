"""Geometry and GLB export shared by the tree and understory generators."""
import json
from math import cos, pi, sin, tau
from pathlib import Path
from random import Random
import struct

import numpy as np

from leaves import albedo, leaf_maps, swatch_uv


folder = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/vegetation"
up = np.array([0., 1., 0.])
bark = np.array([.13, .072, .035])
spiral = pi * (3 - 5 ** .5)


def radial(angle):
    return np.array([cos(angle), 0., sin(angle)])


def unit(v):
    return v / np.linalg.norm(v)


class Plant:
    def __init__(self, name):
        self.name = name
        self.wood = []
        self.uniform = Random(name).uniform
        self.points, self.colors, self.normals, self.faces = [], [], [], []
        self.uv = []
        self.foliage = None

    def surface(self, points, colors, faces, *, blade=False, normals=None, uv=None, petal=False):
        points, faces = np.array(points), np.array(faces)
        if normals is None:
            a, b, c = points[faces].transpose(1, 0, 2)
            normals = np.zeros_like(points)
            np.add.at(normals, faces, np.cross(b - a, c - a)[:, None])
        normals = normals / np.linalg.norm(normals, axis=1, keepdims=True)
        if uv is None:
            uv = [(0., 0.)] * len(points)  # Stems and seeds use the neutral texel at export.
        else:
            self.foliage = self.name.lower()
            # Keep tint and shading variation without multiplying two dark greens together.
            colors = np.clip(np.asarray(colors) / albedo["petal" if petal else self.foliage], 0, 1)
            uv = .05 + .9 * np.asarray(uv)
            if self.foliage == "broom":
                uv[:, 0] = .5 * (uv[:, 0] + int(petal))
        # Foliage needs opposite normals on the lower surface with back-face culling.
        for side in range(2 if blade else 1):
            self.faces.extend((faces[:, ::-1] if side else faces) + len(self.points))
            self.points.extend(points)
            self.uv.extend(uv)
            self.colors.extend(colors)
            self.normals.extend(-normals if side else normals)

    def limb(self, points, radii, color=bark, sides=4):
        # Smooth tapered branch with shared rings at bends.
        axes = np.gradient(np.array(points), axis=0)
        axes /= np.linalg.norm(axes, axis=1, keepdims=True)
        normal = unit(np.cross(axes[0], [1, 0, 0]))
        rim, vertices, triangles = [], [], []
        for i, (p, r, axis) in enumerate(zip(points, radii, axes)):
            tangent = unit(np.cross(axis, normal))
            normal = np.cross(tangent, axis)
            for j in range(sides):
                angle = tau * j / sides
                n = normal * cos(angle) + tangent * sin(angle)
                vertices.append(p + n * r)
                rim.append(n)
                if i:
                    a = (i - 1) * sides + j
                    b = (i - 1) * sides + (j + 1) % sides
                    triangles.extend([(a, b, a + sides), (a + sides, b, b + sides)])
        self.surface(vertices, [color] * len(vertices), triangles, normals=np.array(rim))

    def stem(self, p, q, radius, tip, color=bark):
        axis = unit(q - p)
        x = unit(np.cross(axis, [1, 0, 0]))
        z = np.cross(axis, x)
        ring = np.array([x * cos(t) + z * sin(t) for t in (0, tau / 3, -tau / 3)])
        self.surface([*(p + radius * ring), *(q + tip * ring)],
                     [color * .74] * 3 + [color] * 3,
                     [(0, 1, 3), (3, 1, 4), (1, 2, 4), (4, 2, 5), (2, 0, 5), (5, 0, 3)],
                     normals=np.tile(ring + axis * (radius - tip) / np.linalg.norm(q - p), (2, 1)))

    def leaf(self, p, delta, width, color, *, textured=True):
        wing = width * (unit(np.cross(up, delta)) + up * self.uniform(-.44, .44))
        if textured:
            self.blade(p, delta, wing, .24 * width * up, color)
            return
        shoulder = p + .43 * delta + .25 * width * up
        self.surface([p, shoulder + wing, p + delta, shoulder - wing],
                     [color * .65, color, color * 1.17, color * .88],
                     [(0, 1, 2), (0, 2, 3)], blade=True)

    def blade(self, p, delta, wing, bend, color):
        a = p + .24 * delta + .8 * bend
        b = p + .65 * delta + bend
        self.surface([p, a + .82 * wing, b + .93 * wing, p + delta,
                      b - .86 * wing, a - .74 * wing],
                     [color * v for v in (.66, .89, 1.07, 1.25, .96, .81)],
                     [(0, 1, 5), (1, 2, 5), (5, 2, 4), (2, 3, 4)], blade=True,
                     uv=[(.5, 1), (.91, .76), (.965, .35), (.5, 0), (.07, .35), (.13, .76)])

    def bud(self, p, delta, width, color):
        x = unit(np.cross(delta, [1, 0, 0])) * width
        z = unit(np.cross(delta, x)) * width
        center = p + .45 * delta
        self.surface([p, center + x, center + z, center - x, center - z, p + delta],
                     [color * .55] + [color] * 4 + [color * 1.15],
                     [(0, 2, 1), (0, 3, 2), (0, 4, 3), (0, 1, 4),
                      (5, 1, 2), (5, 2, 3), (5, 3, 4), (5, 4, 1)])


def blade_tangents(plant):
    """Derive the tangent from the leaf UVs. Each blade side has its own vertices."""
    normals = np.asarray(plant.normals)
    faces = np.asarray(plant.faces)
    uv = np.asarray(plant.uv)
    faces = faces[uv[faces[:, 0], 0] != 0]
    p, q, r = np.asarray(plant.points)[faces].transpose(1, 0, 2)
    a, b, c = uv[faces].transpose(1, 0, 2)
    ds, dt = b - a, c - a
    det = ds[:, 0] * dt[:, 1] - ds[:, 1] * dt[:, 0]
    tangent = ((q - p) * dt[:, 1:] - (r - p) * ds[:, 1:]) / det[:, None]
    # A perpendicular basis for the constant-UV parts of the same primitive.
    axis = np.eye(3)[np.argmin(abs(normals), axis=1)]
    result = np.cross(axis, normals)
    result[faces] = 0
    np.add.at(result, faces, tangent[:, None, :])
    result -= normals * (normals * result).sum(axis=1, keepdims=True)
    result /= np.linalg.norm(result, axis=1, keepdims=True)
    sign = np.ones(len(normals))
    sign[faces] = np.sign(det)[:, None]
    return np.column_stack((result, sign))


def save(path, fixed, *, motion=None, parts=None, textures=None, level=0):
    """Export a static plant or attach shared meshes to fixed and falling nodes."""
    data, views, accessors = bytearray(), [], []

    def pack(values, kind, dtype="<f4", bounds=False, normalized=False):
        data.extend(b"\0" * (-len(data) % 4))
        a = np.asarray(values, dtype=dtype)
        views.append(dict(buffer=0, byteOffset=len(data), byteLength=a.nbytes))
        component = {"u1": 5121, "<u2": 5123, "<u4": 5125, "<f4": 5126}[dtype]
        item = dict(bufferView=len(accessors), componentType=component, type=kind,
                    count=a.size if kind == "SCALAR" else len(a))
        if normalized:
            item["normalized"] = True
        if bounds:
            item.update(min=a.min(axis=0).tolist(), max=a.max(axis=0).tolist())
        accessors.append(item)
        data.extend(a.tobytes())
        return len(accessors) - 1

    meshes, nodes, roots = [], [], []
    foliage = fixed.foliage

    def add(plant):
        primitives = []
        if plant.points:
            attrs = {"POSITION": pack(plant.points, "VEC3", bounds=True),
                     "NORMAL": pack(plant.normals, "VEC3")}
            material_id = 0
            if plant.foliage:
                material_id = 2 if textures else 1
                rgba = np.column_stack((plant.colors, np.ones(len(plant.points))))
                attrs["COLOR_0"] = pack(np.rint(rgba * 255), "VEC4", "u1", normalized=True)
                uv = np.asarray(plant.uv)
                uv[uv[:, 0] == 0] = swatch_uv(plant.foliage, level)
                attrs["TEXCOORD_0"] = pack(np.rint(uv * 65535), "VEC2", "<u2", normalized=True)
                if level == 0:
                    attrs["TANGENT"] = pack(blade_tangents(plant), "VEC4")
            else:
                attrs["COLOR_0"] = pack(plant.colors, "VEC3")
            indices = pack(plant.faces, "SCALAR", "<u2" if len(plant.points) < 65536 else "<u4")
            primitives.append(dict(attributes=attrs, indices=indices, material=material_id))
        for xyz, normals, uv, tangents, tint, faces in plant.wood:
            attrs = {"POSITION": pack(xyz, "VEC3", bounds=True),
                     "NORMAL": pack(normals, "VEC3"), "TEXCOORD_0": pack(uv, "VEC2"),
                     "TANGENT": pack(tangents, "VEC4"), "COLOR_0": pack(tint, "VEC3")}
            primitives.append(dict(attributes=attrs, indices=pack(faces, "SCALAR", "<u2"),
                                   material=1))
        meshes.append(dict(primitives=primitives))

    material = dict(pbrMetallicRoughness=dict(metallicFactor=0, roughnessFactor=.73))
    model = dict(asset=dict(version="2.0", generator="lc1 vegetation.py"), scene=0,
                 scenes=[dict(nodes=roots)], nodes=nodes, meshes=meshes, materials=[material],
                 accessors=accessors, bufferViews=views)
    if motion is not None:
        time, translation, rotation = motion
        roots.append(0)
        nodes.append(dict(name="Fall pivot", translation=translation[0].tolist()))
        nodes[0]["children"] = []
        for plant, static, moving in parts:
            mesh = len(meshes)
            add(plant)
            if static:
                roots.append(len(nodes))
                nodes.append(dict(mesh=mesh, name=plant.name, extras=dict(lc1_variants=static)))
            if moving:
                nodes[0]["children"].append(len(nodes))
                nodes.append(dict(mesh=mesh, name="Moving " + plant.name,
                                  translation=(-translation[0]).tolist(),
                                  extras=dict(lc1_variants=moving)))
        keys = pack(time, "SCALAR", bounds=True)
        samplers, channels = [], []
        for key, values, fmt in [("translation", translation, "VEC3"), ("rotation", rotation, "VEC4")]:
            channels.append(dict(sampler=len(samplers), target=dict(node=0, path=key)))
            samplers.append(dict(input=keys, output=pack(values, fmt), interpolation="LINEAR"))
        model["animations"] = [dict(name="Fell", samplers=samplers, channels=channels)]
    else:
        roots.append(0)
        nodes.append(dict(mesh=0, name=fixed.name))
        add(fixed)

    def add_material(name, maps, strength):
        images = model.setdefault("images", [])
        slots = model.setdefault("textures", [])
        pbr = dict(metallicFactor=0)
        item = dict(name=name, pbrMetallicRoughness=pbr)
        model["materials"].append(item)
        for key, image in zip(("baseColorTexture", "normalTexture", "metallicRoughnessTexture"), maps):
            if key == "normalTexture":
                if not strength:
                    continue
                item[key] = dict(index=len(slots), scale=strength)
            else:
                pbr[key] = dict(index=len(slots))
            data.extend(b"\0" * (-len(data) % 4))
            slots.append(dict(source=len(images)))
            images.append(dict(bufferView=len(views), mimeType="image/jpeg"))
            views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(image)))
            data.extend(image)

    if textures:
        add_material("Bark", textures, .85)
    if foliage:
        add_material("Foliage", leaf_maps(foliage, level), 0 if level else .56)
    model["buffers"] = [dict(byteLength=len(data))]
    header = json.dumps(model, separators=(",", ":")).encode()
    header += b" " * (-len(header) % 4)
    data += b"\0" * (-len(data) % 4)
    path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(data),
                                 len(header), b"JSON") + header
                     + struct.pack("<I4s", len(data), b"BIN\0") + data)
    print(path.name, sum(accessors[p["indices"]]["count"] // 3
                         for m in meshes for p in m["primitives"]), "triangles")
