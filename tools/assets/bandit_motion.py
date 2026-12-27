"""Transfer the shared humanoid rig's combat, movement and gesture clips to the bandit."""
import json
import struct
from pathlib import Path

root = Path(__file__).resolve().parents[2] / "runtime/client/assets/models/characters/runtime"


def read(path):
    raw = path.read_bytes()
    size, = struct.unpack_from("<I", raw, 12)
    return json.loads(raw[20:20 + size]), bytearray(raw[28 + size:])


path = root / "bandit.glb"
model, data = read(path)
source, motion = read(root / "knight.glb")
names = {node["name"]: i for i, node in enumerate(model["nodes"]) if "name" in node}
# Retain the authored Idle and the original mesh, texture and skin data on re-runs.
idle, = [animation for animation in model["animations"] if animation["name"] == "Idle"]
model["animations"] = [idle]
last = max(sampler[k] for sampler in idle["samplers"] for k in ("input", "output"))
last = max(last, *(skin["inverseBindMatrices"] for skin in model["skins"]))
del model["accessors"][last + 1:]
last_view = max(x["bufferView"] for group in ("accessors", "images") for x in model[group])
del model["bufferViews"][last_view + 1:]
end = model["bufferViews"][-1]
del data[end.get("byteOffset", 0) + end["byteLength"]:]
pelvis = next(node for node in source["nodes"] if node.get("name") == "pelvis")
ratio = model["nodes"][names["pelvis"]]["translation"][2] / pelvis["translation"][2]
copied = {}


def transfer(index, translation):
    if index in copied:
        return copied[index]
    a = source["accessors"][index].copy()
    view = source["bufferViews"][a["bufferView"]]
    start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
    size = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}[a["type"]] * 4
    assert a["componentType"] == 5126 and view.get("byteStride", size) == size
    values = motion[start:start + a["count"] * size]
    if translation:
        for i, (value,) in enumerate(struct.iter_unpack("<f", values)):
            struct.pack_into("<f", values, i * 4, value * ratio)
        for key in ("min", "max"):
            if key in a:
                a[key] = [v * ratio for v in a[key]]
    data.extend(bytes(-len(data) % 4))
    a.update(bufferView=len(model["bufferViews"]), byteOffset=0)
    model["bufferViews"].append(dict(buffer=0, byteOffset=len(data), byteLength=len(values)))
    data.extend(values)
    copied[index] = len(model["accessors"])
    model["accessors"].append(a)
    return copied[index]


for clip in source["animations"]:
    if clip["name"] not in {"Idle", "Walk", "Sprint", "Slash", "HitReact", "Death", "Nod"}:
        continue
    # Keep the original unarmed Idle available for existing residents.
    if clip["name"] == "Idle":
        clip["name"] = "ArmedIdle"
        clip["extras"]["clip"] = clip["name"]
    for channel in clip["channels"]:
        target = channel["target"]
        target["node"] = names[source["nodes"][target["node"]]["name"]]
        sampler = clip["samplers"][channel["sampler"]]
        sampler["input"] = transfer(sampler["input"], False)
        sampler["output"] = transfer(sampler["output"], target["path"] == "translation")
    model["animations"].append(clip)
model["buffers"][0]["byteLength"] = len(data)
metadata = json.dumps(model, separators=(",", ":")).encode()
metadata += b" " * (-len(metadata) % 4)
size = 28 + len(metadata) + len(data)
path.write_bytes(struct.pack("<4sIII4s", b"glTF", 2, size, len(metadata), b"JSON")
                 + metadata + struct.pack("<I4s", len(data), b"BIN\0") + data)
lines = [f'LC1CLIPS1 {size} {len(model["animations"])}']
for clip in sorted(model["animations"], key=lambda c: c["name"]):
    duration = max(model["accessors"][s["input"]]["max"][0] for s in clip["samplers"])
    lines.append(f'"{clip["name"]}" {duration:.9g}')
path.with_suffix(".glb.clips").write_text("\n".join(lines) + "\n")
