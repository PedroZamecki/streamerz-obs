"""dummy_model.py UAL1_Standard.glb: make face/dummy.bin, the mannequin the looks are shown on.

The model is from Quaternius' Universal Animation Library (CC0): https://quaternius.com/packs/universalanimationlibrary.html
Only its head, neck and shoulders are kept, with the arms down, smoothed once and in the centimetres of the face mesh.
"""
import json
import math
import struct
import sys
from pathlib import Path

ARMS = ('clavicle', 'upperarm', 'lowerarm')
SIZE = (.875, .77, .80)  # of a head that is larger than life
UP, FORWARD = 168.2, 5.2  # centimetres of the model that go to 0
BOTTOM = -31
KINDS = {5121: 'B', 5123: 'H', 5125: 'I', 5126: 'f'}
WIDTHS = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}


class Model:
    def __init__(self, path):
        data = Path(path).read_bytes()
        size = struct.unpack_from('<I', data, 12)[0]
        self.json, self.bin = json.loads(data[20:20+size]), data[28+size:]

    def read(self, index):
        a = self.json['accessors'][index]
        view, n = self.json['bufferViews'][a['bufferView']], WIDTHS[a['type']]
        start = view.get('byteOffset', 0)+a.get('byteOffset', 0)
        flat = struct.unpack_from(f'<{a["count"]*n}{KINDS[a["componentType"]]}', self.bin, start)
        return [flat[i:i+n] for i in range(0, len(flat), n)]


def times(a, b):
    return [[sum(a[i][k]*b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def matrix(move, turn, size):
    x, y, z, w = turn
    r = ((1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)), (2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)),
         (2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)))
    return [[r[i][j]*size[j] for j in range(3)]+[move[i]] for i in range(3)]+[[0, 0, 0, 1]]


def standing(model):
    """The matrix of each joint, with the arms as in the first moment of standing still."""
    nodes = model.json['nodes']
    clips = {clip['name']: clip for clip in model.json['animations']}
    local = {}
    for name in ('A_TPose', 'Idle_Loop'):
        for channel in clips[name]['channels']:
            node, path = channel['target']['node'], channel['target']['path']
            if name == 'A_TPose' or (path == 'rotation' and nodes[node]['name'].startswith(ARMS)):
                local[node, path] = model.read(clips[name]['samplers'][channel['sampler']]['output'])[0]
    world = {}

    def walk(i, parent):
        node = nodes[i]
        own = matrix(*(local.get((i, path), node.get(path, rest)) for path, rest in
                       (('translation', (0, 0, 0)), ('rotation', (0, 0, 0, 1)), ('scale', (1, 1, 1)))))
        world[i] = times(parent, own)
        for child in node.get('children', ()):
            walk(child, world[i])
    for root in model.json['scenes'][0]['nodes']:
        walk(root, [[float(i == j) for j in range(4)] for i in range(4)])
    skin = model.json['skins'][0]
    binds = [[[m[c*4+r] for c in range(4)] for r in range(4)] for m in model.read(skin['inverseBindMatrices'])]
    return [times(world[j], bind) for j, bind in zip(skin['joints'], binds)], [nodes[j]['name'] for j in skin['joints']]


def bust(model):
    joints, names = standing(model)
    points, triangles, known = [], [], {}
    for part, p in enumerate(model.json['meshes'][0]['primitives']):
        at, bones, weights = (model.read(p['attributes'][k]) for k in ('POSITION', 'JOINTS_0', 'WEIGHTS_0'))
        index = [i for i, in model.read(p['indices'])]
        own = []
        for v, js, ws in zip(at, bones, weights):
            total = sum(ws)
            q = [sum(w/total*sum(joints[j][r][c]*(*v, 1)[c] for c in range(4)) for j, w in zip(js, ws) if w) for r in range(3)]
            head = sum(w/total for j, w in zip(js, ws) if names[j] == 'Head')
            q = (q[0]*100*SIZE[0], (q[1]*100-UP)*SIZE[1], (q[2]*100-FORWARD)*SIZE[2])
            # Vertices are apart where the texture has a seam.
            key = (part, *(round(c*50) for c in q))
            if key not in known:
                known[key] = len(points)
                points.append((*q, head))
            own.append(known[key])
        for i in range(0, len(index), 3):
            t = [own[k] for k in index[i:i+3]]
            if len(set(t)) == 3 and max(points[k][1] for k in t) > BOTTOM:
                triangles.append((*t, part))
    return points, triangles


def smooth(points, triangles):
    """One step of Loop's subdivision, edges of a part as curves of their own."""
    edges = {}
    for a, b, c, _ in triangles:
        for i, j, k in ((a, b, c), (b, c, a), (c, a, b)):
            edges.setdefault((min(i, j), max(i, j)), []).append(k)

    def blend(parts):
        return tuple(sum(w*points[i][k] for i, w in parts) for k in range(4))
    near, rim = {}, {}
    for (i, j), across in edges.items():
        for a, b in ((i, j), (j, i)):
            near.setdefault(a, []).append(b)
            if len(across) != 2:
                rim.setdefault(a, []).append(b)
    out = []
    for i in range(len(points)):
        if i in rim:
            out.append(blend([(i, .75)]+[(k, .125) for k in rim[i]]) if len(rim[i]) == 2 else points[i])
        elif i in near:
            n = len(near[i])
            w = (.625-(.375+.25*math.cos(2*math.pi/n))**2)/n
            out.append(blend([(i, 1-n*w)]+[(k, w) for k in near[i]]))
        else:
            out.append(points[i])
    middle = {}
    for (i, j), across in edges.items():
        middle[i, j] = middle[j, i] = len(out)
        out.append(blend([(i, .375), (j, .375), (across[0], .125), (across[1], .125)] if len(across) == 2 else [(i, .5), (j, .5)]))
    split = []
    for a, b, c, part in triangles:
        ab, bc, ca = middle[a, b], middle[b, c], middle[c, a]
        split += [(a, ab, ca, part), (ab, b, bc, part), (ca, bc, c, part), (ab, bc, ca, part)]
    return out, split


def shade(points, normal, triangles):
    """How much of the light around reaches each point: seen or hidden from many sides."""
    side, reach, many = 160, 44, 96
    light, whole = [0]*len(points), [0]*len(points)
    for k in range(many):
        up = 1-2*(k+.5)/many
        ring, turn = math.sqrt(1-up*up), k*2.39996323
        d = (ring*math.cos(turn), up, ring*math.sin(turn))
        u = (d[2]/math.hypot(d[0], d[2]), 0, -d[0]/math.hypot(d[0], d[2]))
        v = (d[1]*u[2]-d[2]*u[1], d[2]*u[0]-d[0]*u[2], d[0]*u[1]-d[1]*u[0])
        flat = [tuple((sum(a*b for a, b in zip(p, axis))/reach+.5)*side for axis in (u, v))+(sum(a*b for a, b in zip(p, d)),)
                for p in points]
        depth = {}
        for *t, _ in triangles:
            a, b, c = (flat[i] for i in t)
            area = (b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])
            if abs(area) < 1e-6:
                continue
            for y in range(math.ceil(min(a[1], b[1], c[1])), math.floor(max(a[1], b[1], c[1]))+1):
                for x in range(math.ceil(min(a[0], b[0], c[0])), math.floor(max(a[0], b[0], c[0]))+1):
                    r = ((b[0]-x)*(c[1]-y)-(b[1]-y)*(c[0]-x))/area
                    s = ((c[0]-x)*(a[1]-y)-(c[1]-y)*(a[0]-x))/area
                    if r >= 0 and s >= 0 and r+s <= 1:
                        z = r*a[2]+s*b[2]+(1-r-s)*c[2]
                        depth[x, y] = max(depth.get((x, y), -1e9), z)
        for i, n in enumerate(normal):
            w = sum(a*b for a, b in zip(n, d))
            if w > 0:
                x, y, z = flat[i]
                whole[i] += w
                if depth.get((round(x), round(y)), -1e9) < z+.7:
                    light[i] += w
    return [a/b if b else 1 for a, b in zip(light, whole)]


def main(path):
    points, triangles = smooth(*bust(Model(path)))
    normal = [[0, 0, 0] for _ in points]
    for *t, _ in triangles:
        a, b, c = (points[i] for i in t)
        u, v = [b[k]-a[k] for k in range(3)], [c[k]-a[k] for k in range(3)]
        n = (u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
        for i in t:
            normal[i] = [x+y for x, y in zip(normal[i], n)]
    normal = [[c/(math.hypot(*n) or 1) for c in n] for n in normal]
    light = shade(points, normal, triangles)
    # Shell first, then the joints. Points nobody uses go.
    triangles.sort(key=lambda t: t[3])
    order = {}
    for *t, _ in triangles:
        for i in t:
            order.setdefault(i, len(order))
    shell = sum(t[3] == 0 for t in triangles)
    out = bytearray(struct.pack('<4H', len(order), len(triangles), shell, 0))
    for i in order:
        x, y, z, head = points[i]
        out += struct.pack('<3h3b2B', *(round(c*512) for c in (x, y, z)), *(round(c*127) for c in normal[i]),
                           round(max(0, min(1, head))*255), round(light[i]*255))
    for *t, _ in triangles:
        out += struct.pack('<3H', *(order[i] for i in t))
    target = Path(__file__).resolve().parents[1]/'face'/'dummy.bin'
    target.write_bytes(out)
    print(f'{len(order)} points, {len(triangles)} triangles, {len(out)} bytes')


if __name__ == '__main__':
    main(sys.argv[1])
