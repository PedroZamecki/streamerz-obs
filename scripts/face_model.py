"""Turn the pinned MediaPipe face models and mesh into ncnn graphs and C++ headers. Standard library only."""
from pathlib import Path
import struct
import sys


class Table:
    def __init__(self, data, start=None):
        self.data = data
        self.start = start if start is not None else self.get(0)
        self.vt = self.start - self.get(self.start)

    def get(self, pos, fmt='i'):
        return struct.unpack_from('<'+fmt, self.data, pos)[0]

    def field(self, index):
        offset = 4 + index*2
        if offset < self.get(self.vt, 'H'):
            p = self.get(self.vt+offset, 'H')
            if p:
                return self.start+p
        return None

    def scalar(self, i, fmt='i', default=0):
        pos = self.field(i)
        return self.get(pos, fmt) if pos else default

    def ref(self, i):
        pos = self.field(i)
        return pos+self.get(pos) if pos else None

    def child(self, i):
        pos = self.ref(i)
        return Table(self.data, pos) if pos else None

    def vec(self, i, fmt='i'):
        pos = self.ref(i)
        if not pos:
            return ()
        return struct.unpack_from('<'+str(self.get(pos))+fmt, self.data, pos+4)

    def raw(self, i):
        pos = self.ref(i)
        return self.data[pos+4:pos+4+self.get(pos)] if pos else b''

    def tables(self, i):
        start = self.ref(i)+4
        return [Table(self.data, start+4*j+k) for j,k in enumerate(self.vec(i))]


class Graph:
    def __init__(self, path):
        root = Table(path.read_bytes())
        self.buffers = [b.raw(0) for b in root.tables(4)]
        codes = [op.scalar(3) or op.scalar(0,'B') for op in root.tables(1)]
        graph, = root.tables(2)
        self.tensors = graph.tables(0)
        self.inputs = graph.vec(1)
        self.outputs = graph.vec(2)
        self.ops = [(codes[op.scalar(0)],op.vec(1),op.vec(2),op.child(4)) for op in graph.tables(3)]

    def shape(self, i):
        return self.tensors[i].vec(0)

    def data(self, i):
        return self.buffers[self.tensors[i].scalar(2)]


# Stop before the detector's NHWC reshapes. Decode the two scales directly
# from planar predictions. The landmarks graph has a raw presence logit.
MODELS = {
    'face_detector': ('b4578f35940bf5a1a655214a1cce5cab13eba73c1297cd78e1a04c2380b0152f',
                      {160:'score16', 163:'score8', 166:'box16', 169:'box8'}),
    'face_landmarks_detector': ('c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5',
                                {472:'presence', 473:'points'}),
}


def convert(source, path, outputs):
    from collections import Counter
    import math
    g = Graph(source)
    constants = {}
    layers = []
    model = bytearray()
    needs = Counter()
    for code, ins, (out,), opt in g.ops:
        if code == 6:
            constants[out] = g.data(ins[0])
        elif code not in (2, 14, 22) and out != 471:
            needs[ins[0]] += 1
            if code == 0:
                needs[ins[1]] += 1

    blobs = 0
    free = {}

    def add(kind, ins, out, params=''):
        nonlocal blobs
        inputs = [free[i].pop() for i in ins]
        name = outputs.get(out, 'v'+str(out))
        layers.append(' '.join([kind, 'l'+str(out), str(len(ins)), '1', *inputs, name, params]).rstrip())
        blobs += 1
        if needs[out] > 1:
            branches = [name+'_'+str(i) for i in range(needs[out])]
            layers.append(' '.join(['Split', 's'+str(out), '1', str(needs[out]), name, *branches]))
            free[out] = branches
            blobs += len(branches)
        else:
            free[out] = [name]

    def floats(i):
        values = constants[i]
        n = len(values)//2
        return struct.pack('<'+str(n)+'f', *struct.unpack('<'+str(n)+'e', values))

    add('Input', [], 0)
    for code, ins, (out,), opt in g.ops:
        if code in (2, 6, 14, 22) or out == 471:
            continue
        first = [ins[0]]
        if code in (3, 4):
            # OHWI to OIHW. A depthwise kernel is 1HWO instead.
            n, h, w, c = g.shape(ins[1])
            depthwise = code == 4
            channels = c if depthwise else n
            stride = opt.scalar(1)
            pad = -233 if opt.scalar(0, 'B') == 0 else 0
            count = math.prod(g.shape(ins[1]))
            params = f'0={channels} 1={w} 11={h} 3={stride} 4={pad} 5=1 6={count}'
            if depthwise:
                params += f' 7={c}'
            add('ConvolutionDepthWise' if depthwise else 'Convolution', first, out, params)
            weight = constants[ins[1]]
            model.extend(struct.pack('<I', 0x01306b47))
            for j in range(n):
                for k in range(c):
                    for xy in range(h*w):
                        off = 2*((j*h*w+xy)*c+k)
                        model.extend(weight[off:off+2])
            model.extend(bytes(-len(model)%4))
            model.extend(floats(ins[2]))
        elif code == 0:
            add('BinaryOp', ins, out, '0=0')
        elif code == 17:
            add('Pooling', first, out, '0=0 1=2 2=2 5=1')
        elif code == 19:
            add('ReLU', first, out)
        elif code == 34:
            pad = struct.unpack('<8i', g.data(ins[1]))
            if any(pad[:-1]):
                raise ValueError('unexpected padding')
            add('Padding', first, out, f'8={pad[-1]}')
        elif code == 54:
            add('PReLU', first, out, f'0={g.shape(ins[1])[-1]}')
            model.extend(floats(ins[1]))
        else:
            raise ValueError(code)
    param = f'7767517\n{len(layers)} {blobs}\n'+'\n'.join(layers)+'\n'
    path.with_suffix('.param').write_text(param, encoding='ascii', newline='\n')
    path.with_suffix('.bin').write_bytes(model)


def expressions(source, path):
    """A mixer of 97 tokens by 64. The caller centres and scales the points first, and reads the first token."""
    g = Graph(source)
    constant = {outs[0]: g.data(ins[0]) for code, ins, outs, _ in g.ops if code == 6}

    def half(i):
        return struct.unpack(f'<{len(constant[i])//2}e', constant[i])

    layers, model, blobs = [], bytearray(), 0

    def add(kind, name, ins, outs, params=''):
        nonlocal blobs
        layers.append(' '.join([kind, name, str(len(ins)), str(len(outs)), *ins, *outs, params]).rstrip())
        blobs += len(outs)

    def dense(name, before, op, relu):
        _, ins, _, _ = op
        shape = g.shape(ins[1])
        params = f'0={shape[0]} 1=1 2={shape[0]*shape[3]}'+(' 9=1' if relu else '')
        add('InnerProduct', name, [before], [name], params)
        model.extend(struct.pack('<I', 0x01306b47)+constant[ins[1]])
        model.extend(bytes(-len(model) % 4))
        bias = half(ins[2])
        model.extend(struct.pack(f'<{len(bias)}f', *bias))

    full = [op for op in g.ops if op[0] == 3]
    gains = [i for code, ins, _, _ in g.ops if code == 18 for i in ins if len(constant.get(i, b'')) == 128]
    scale, = [half(i)[0] for code, ins, _, _ in g.ops if code == 18 for i in ins if len(constant.get(i, b'')) == 2]
    token, = [half(ins[0]) for code, ins, _, _ in g.ops if code == 2]
    eps, = {half(i)[0] for code, ins, _, _ in g.ops if code == 0 for i in ins if len(constant.get(i, b'')) == 2}
    if len(full) != 19 or len(gains) != 8:
        raise ValueError('unexpected expression graph')
    add('Input', 'points', [], ['points'])
    dense('mix', 'points', full[0], False)
    add('Permute', 'turn', ['mix'], ['turn'], '0=1')
    dense('embed', 'turn', full[1], False)
    add('MemoryData', 'token', [], ['token'], '0=64 1=1')
    model.extend(struct.pack('<64f', *token))
    add('Concat', 'x0', ['token', 'embed'], ['x0'], '0=0')
    for n in range(8):
        x, y = f'x{n}', f'x{n+1}'
        add('Split', x+'s', [x], [x+'a', x+'b'])
        add('LayerNorm', x+'n', [x+'a'], [x+'n'], f'0=64 1={eps:.9g} 2=1')
        model.extend(struct.pack('<64f', *half(gains[n]))+bytes(256))
        inner = x+'n'
        if n % 2 == 0:
            add('Permute', x+'t', [inner], [x+'t'], '0=1')
            inner = x+'t'
        dense(x+'e', inner, full[2+2*n], True)
        dense(x+'f', x+'e', full[3+2*n], False)
        inner = x+'f'
        if n % 2 == 0:
            add('Permute', x+'u', [inner], [x+'u'], '0=1')
            inner = x+'u'
        add('BinaryOp', y, [x+'b', inner], [y], '0=0')
    dense('scores', 'x8', full[18], False)
    param = f'7767517\n{len(layers)} {blobs}\n'+'\n'.join(layers)+'\n'
    path.with_suffix('.param').write_text(param, encoding='ascii', newline='\n')
    path.with_suffix('.bin').write_bytes(model)
    return scale


def number(data, p):
    value = shift = 0
    while True:
        byte = data[p]
        p += 1
        value |= (byte & 127) << shift
        shift += 7
        if byte < 128:
            return value, p


def fields(data):
    """The fields of a Protocol Buffers message."""
    p = 0
    while p < len(data):
        key, p = number(data, p)
        if key & 7 == 0:
            value, p = number(data, p)
        elif key & 7 == 2:
            size, p = number(data, p)
            value = data[p:p+size]
            p += size
        else:
            value, = struct.unpack_from('<f', data, p)
            p += 4
        yield key >> 3, value


def mesh(source, header):
    """The canonical face: points, places on the skin, triangles, and how much each point tells of the head's pose."""
    vertices, triangles, weights = [], [], []
    for field, value in fields(source.read_bytes()):
        if field == 1:
            for part, v in fields(value):
                if part == 3:
                    vertices.append(v)
                elif part == 4:
                    triangles.append(v)
        elif field == 2:
            entry = dict(fields(value))
            weights.append((entry[1], entry[2]))
    if len(vertices) != 468*5 or len(triangles) != 898*3 or len(weights) != 33:
        raise ValueError('unexpected mesh')

    def rows(values, n):
        return ',\n'.join(','.join(map(str, values[i:i+n])) for i in range(0, len(values), n))

    header.write('#pragma once\nnamespace face {\n')
    header.write('constexpr unsigned mesh_points = 468, mesh_triangles = 898;\n')
    header.write('// x, y, z in centimetres (right, up, to the camera), then the place on the skin.\n')
    header.write('constexpr float mesh_vertices[] = {\n'+rows([f'{v:.6f}f' for v in vertices], 10)+'};\n')
    header.write('constexpr unsigned short mesh_indices[] = {\n'+rows(triangles, 24)+'};\n')
    header.write('struct Hold { unsigned point; float weight; };\nconstexpr Hold mesh_holds[] = {\n')
    header.write(rows([f'{{{i},{w:.7f}f}}' for i, w in weights], 6)+'};\n}\n')


PINS = {
    'face_blendshapes.tflite': '4f36dded049db18d76048567439b2a7f58f1daabc00d78bfe8f3ad396a2d2082',
    'geometry_pipeline_metadata_landmarks.binarypb': 'bdbcda96dfcb7da883da124aaa2c55dee49770d934f0fcc71747f8c21bdc75b4',
}


if __name__ == '__main__':
    import hashlib
    folder = Path(sys.argv[2])
    folder.mkdir(exist_ok=True, parents=True)
    for name, (expected, outputs) in MODELS.items():
        source = Path(sys.argv[1])/(name+'.tflite')
        if hashlib.sha256(source.read_bytes()).hexdigest() != expected:
            raise SystemExit('Wrong model: '+name)
        convert(source, folder/name, outputs)
    for name, expected in PINS.items():
        if hashlib.sha256((Path(sys.argv[1])/name).read_bytes()).hexdigest() != expected:
            raise SystemExit('Wrong model: '+name)
    scale = expressions(Path(sys.argv[1])/'face_blendshapes.tflite', folder/'face_blendshapes')
    with (folder/'mesh.h').open('w', encoding='ascii', newline='\n') as header:
        mesh(Path(sys.argv[1])/'geometry_pipeline_metadata_landmarks.binarypb', header)
    with (folder/'weights.h').open('w', encoding='ascii', newline='\n') as header:
        header.write(f'constexpr float expression_scale = {scale}f;\n')
        for name in [*MODELS, 'face_blendshapes']:
            param = (folder/(name+'.param')).read_text()
            # MSVC limits a single literal to 16 KiB.
            header.write(f'static const char {name}_graph[] =\n')
            for line in param.splitlines():
                header.write(f'"{line}\\n"\n')
            header.write(';\n')
            data = (folder/(name+'.bin')).read_bytes()
            header.write(f'alignas(64) static const uint32_t {name}_weights[] = {{\n')
            for i in range(0,len(data),64):
                header.write(''.join(f'0x{v:08x},' for v, in struct.iter_unpack('<I',data[i:i+64]))+'\n')
            header.write('};\n')
