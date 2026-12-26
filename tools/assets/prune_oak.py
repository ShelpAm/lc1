"""Derive branchless oak and stump assets from the authored felling model.

The stem consists of disconnected bark surfaces. Welding coincident vertices
identifies the main trunk as the largest component; branches are separate.
"""
import collections
import copy
import json
from pathlib import Path
import struct

from oak_leaves import detach_leaf_maps

folder = Path(__file__).resolve().parents[2] / 'runtime/client/assets/models/vegetation/oak'
raw = (folder / 'oak-felling.glb').read_bytes()
length = struct.unpack_from('<I', raw, 12)[0]
source = json.loads(raw[20:20 + length])
detach_leaf_maps(source)
binary = raw[28 + length:]


def accessor(index):
    item = source['accessors'][index]
    view = source['bufferViews'][item['bufferView']]
    count = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[item['type']]
    fmt = '<' + {5126: 'f', 5123: 'H', 5125: 'I', 5121: 'B'}[item['componentType']] * count
    offset = view.get('byteOffset', 0) + item.get('byteOffset', 0)
    return [struct.unpack_from(fmt, binary, offset + i * view.get('byteStride', struct.calcsize(fmt)))
            for i in range(item['count'])], fmt


primitive = source['meshes'][1]['primitives'][0]
positions, _ = accessor(primitive['attributes']['POSITION'])
indices = [item[0] for item in accessor(primitive['indices'])[0]]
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
remap = {old: new for new, old in enumerate(trunk)}

for name in ['oak-pruned.glb', 'oak-stump.glb', 'oak-pruned-0.glb', 'oak-pruned-1.glb', 'oak-pruned-2.glb']:
    section = int(name[-5]) if name.startswith('oak-pruned-') else None
    selected = []
    for triangle in zip(indices[::3], indices[1::3], indices[2::3]):
        if not all(i in remap for i in triangle):
            continue
        # Partition the authored trunk along its final fallen world X axis.
        x = sum(.104528 * (positions[i][0] + .247131) + .994522 * (positions[i][1] - .69) for i in triangle) / 3
        owner = min(2, max(0, int(x / 2.16)))
        if section is None or owner == section:
            selected.extend(triangle)
    doc = copy.deepcopy(source)
    data = bytearray(binary)
    for node in doc['nodes']:
        label = node.get('name', '')
        keep = (section is None and label.startswith('Stump')) or (name != 'oak-stump.glb' and (label == 'Falling stem' or (label == 'Broken log end' and section in [None, 0])))
        if not keep:
            node.pop('mesh', None)
            node.pop('skin', None)
    if name != 'oak-stump.glb':
        target = doc['meshes'][1]['primitives'][0]
        for semantic, old in list(target['attributes'].items()) + [('indices', target['indices'])]:
            values, fmt = accessor(old)
            values = ([values[i] for i in trunk] if semantic != 'indices'
                      else [(remap[i],) for i in selected])
            while len(data) % 4:
                data.append(0)
            offset = len(data)
            for value in values:
                data.extend(struct.pack(fmt, *value))
            doc['bufferViews'].append({'buffer': 0, 'byteOffset': offset, 'byteLength': len(data) - offset})
            item = copy.deepcopy(source['accessors'][old])
            item.update(bufferView=len(doc['bufferViews']) - 1, byteOffset=0, count=len(values))
            if 'min' in item:
                item['min'] = [min(v[k] for v in values) for k in range(len(values[0]))]
                item['max'] = [max(v[k] for v in values) for k in range(len(values[0]))]
            doc['accessors'].append(item)
            if semantic == 'indices':
                target['indices'] = len(doc['accessors']) - 1
                assert len(values) % 3 == 0
            else:
                target['attributes'][semantic] = len(doc['accessors']) - 1
    # Drop unused leaf/branch geometry instead of duplicating it in both variants.
    used_meshes = sorted({node['mesh'] for node in doc['nodes'] if 'mesh' in node})
    mesh_ids = {old: new for new, old in enumerate(used_meshes)}
    doc['meshes'] = [doc['meshes'][i] for i in used_meshes]
    for node in doc['nodes']:
        if 'mesh' in node:
            node['mesh'] = mesh_ids[node['mesh']]
    used_accessors = set()
    references = []
    for mesh in doc['meshes']:
        for part in mesh['primitives']:
            references.extend((part['attributes'], key) for key in part['attributes'])
            if 'indices' in part:
                references.append((part, 'indices'))
    for skin in doc.get('skins', []):
        if 'inverseBindMatrices' in skin:
            references.append((skin, 'inverseBindMatrices'))
    for animation in doc.get('animations', []):
        for sampler in animation['samplers']:
            references.extend([(sampler, 'input'), (sampler, 'output')])
    used_accessors = sorted({obj[key] for obj, key in references})
    accessor_ids = {old: new for new, old in enumerate(used_accessors)}
    for obj, key in references:
        obj[key] = accessor_ids[obj[key]]
    doc['accessors'] = [doc['accessors'][i] for i in used_accessors]
    view_references = doc['accessors'] + doc.get('images', [])
    used_views = sorted({obj['bufferView'] for obj in view_references})
    view_ids = {old: new for new, old in enumerate(used_views)}
    packed = bytearray()
    views = []
    for old in used_views:
        view = doc['bufferViews'][old].copy()
        packed += b'\0' * (-len(packed) % 4)
        start = view.get('byteOffset', 0)
        view['byteOffset'] = len(packed)
        packed.extend(data[start:start + view['byteLength']])
        views.append(view)
    for obj in view_references:
        obj['bufferView'] = view_ids[obj['bufferView']]
    doc['bufferViews'] = views
    data = packed
    doc['buffers'][0]['byteLength'] = len(data)
    encoded = json.dumps(doc, separators=(',', ':')).encode()
    encoded += b' ' * (-len(encoded) % 4)
    data += b'\0' * (-len(data) % 4)
    result = struct.pack('<III', 0x46546c67, 2, 28 + len(encoded) + len(data))
    result += struct.pack('<I4s', len(encoded), b'JSON') + encoded
    result += struct.pack('<I4s', len(data), b'BIN\0') + data
    (folder / name).write_bytes(result)
    print(name, len(result), 'bytes')
