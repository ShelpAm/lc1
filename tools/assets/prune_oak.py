"""Refresh the three branchless sections of the authored oak in place.

The stem consists of disconnected bark surfaces. Welding coincident vertices
identifies the main trunk as the largest component; branches are separate.
"""
import collections

import numpy as np

from tree_variants import TreeAsset, oak_path

oak = TreeAsset(oak_path)
meshes = oak.doc["meshes"]
stem = next(n for n in oak.doc["nodes"] if n["name"] == "Falling stem")
primitive = meshes[stem["mesh"]]["primitives"][0]
positions = oak.read(primitive["attributes"]["POSITION"]).astype(float)
indices = oak.read(primitive["indices"]).reshape(-1)
parents = list(range(len(positions)))


def root(index):
    while parents[index] != index:
        parents[index] = parents[parents[index]]
        index = parents[index]
    return index


welded = {}
for index, point in enumerate(positions):
    key = tuple(round(value, 4) for value in point)
    if key in welded:
        parents[root(index)] = root(welded[key])
    else:
        welded[key] = index
for a, b, c in zip(indices[::3], indices[1::3], indices[2::3]):
    parents[root(b)] = root(a)
    parents[root(c)] = root(a)
groups = collections.defaultdict(list)
for index in range(len(positions)):
    groups[root(index)].append(index)
trunk = max(groups.values(), key=len)
assert len(trunk) > 500 and len(trunk) < len(positions) // 2
# Partition the authored trunk along its final fallen world X axis.
faces = indices.reshape(-1, 3)
faces = faces[np.isin(faces, trunk).all(axis=1)]
x = .104528 * (positions[:, 0] + .247131) + .994522 * (positions[:, 1] - .69)
owners = np.clip(x[faces].mean(axis=1) / 2.16, 0, 2).astype(int)
for i in range(3):
    section = next(n for n in oak.doc["nodes"] if n["name"] == f"Section{i}")
    meshes[section["mesh"]]["primitives"] = [oak.primitive(primitive, faces[owners == i])]
oak.save(oak_path)
