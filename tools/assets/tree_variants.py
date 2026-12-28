"""Read and update the authored oak GLB, retaining its shared accessors and animation."""
import json
import struct
from pathlib import Path

import numpy as np


folder = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/vegetation/oak"
oak_path = folder / "oak.glb"


class TreeAsset:
    def __init__(self, path):
        raw = path.read_bytes()
        size = struct.unpack_from("<I", raw, 12)[0]
        self.doc = json.loads(raw[20:20 + size])
        data = memoryview(raw)[28 + size:]
        self.views = [data[v.get("byteOffset", 0):][:v["byteLength"]]
                      for v in self.doc["bufferViews"]]

    def read(self, index):
        item = self.doc["accessors"][index]
        view = self.doc["bufferViews"][item["bufferView"]]
        width = {"VEC2": 2, "VEC3": 3, "VEC4": 4, "SCALAR": 1}[item["type"]]
        dtype = np.dtype({5126: "<f4", 5125: "<u4", 5123: "<u2", 5121: "u1"}[item["componentType"]])
        return np.ndarray((item["count"], width), dtype=dtype, buffer=self.views[item["bufferView"]],
                          offset=item.get("byteOffset", 0),
                          strides=(view.get("byteStride", width * dtype.itemsize), dtype.itemsize))

    def append(self, item, values):
        item = dict(item, bufferView=len(self.views), byteOffset=0, count=len(values))
        if "min" in item:
            item.update(min=values.min(axis=0).tolist(), max=values.max(axis=0).tolist())
        self.views.append(values.tobytes())
        self.doc["bufferViews"].append(dict(buffer=0))
        self.doc["accessors"].append(item)
        return len(self.doc["accessors"]) - 1

    def primitive(self, part, triangles):
        """Copy only the vertices used by these triangles, retaining the authored attributes."""
        acc = self.doc["accessors"]
        vertices, remap = np.unique(triangles, return_inverse=True)
        attrs = {k: self.append(acc[i], self.read(i)[vertices])
                 for k, i in part["attributes"].items()}
        indices = self.append(acc[part["indices"]], remap.reshape(-1, 1).astype(triangles.dtype))
        return dict(attributes=attrs, indices=indices, material=part["material"])

    def save(self, path):
        """Compact the live accessors after splitting or replacing geometry."""
        doc = self.doc
        refs = []
        for mesh in doc["meshes"]:
            for part in mesh["primitives"]:
                refs.extend((part["attributes"], k) for k in part["attributes"])
                refs.append((part, "indices"))
        for skin in doc.get("skins", []):
            refs.append((skin, "inverseBindMatrices"))
        for clip in doc["animations"]:
            for s in clip["samplers"]:
                refs.extend([(s, "input"), (s, "output")])
        used = sorted({obj[key] for obj, key in refs})
        mapping = {old: i for i, old in enumerate(used)}
        for obj, key in refs:
            obj[key] = mapping[obj[key]]
        doc["accessors"] = [doc["accessors"][i] for i in used]
        views, data, offsets = [], bytearray(), {}
        for obj in doc["accessors"] + doc["images"]:
            old = obj["bufferView"]
            if old not in offsets:
                data.extend(b"\0" * (-len(data) % 4))
                offsets[old] = len(views)
                views.append(dict(doc["bufferViews"][old], byteOffset=len(data),
                                  byteLength=len(self.views[old])))
                data.extend(self.views[old])
            obj["bufferView"] = offsets[old]
        doc["bufferViews"] = views
        doc["buffers"][0]["byteLength"] = len(data)
        header = json.dumps(doc, separators=(",", ":")).encode()
        header += b" " * (-len(header) % 4)
        data.extend(b"\0" * (-len(data) % 4))
        path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, 28 + len(header) + len(data),
                                     len(header), b"JSON") + header
                         + struct.pack("<I4s", len(data), b"BIN\0") + data)
