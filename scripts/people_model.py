"""Turn the pinned MediaPipe model that tells people from what is behind them into jobs for the graphics card.

    python3 -P scripts/people_model.py selfie_segmenter_landscape.tflite people.h

Standard library only. What the graph says in several steps, the card does in one: a convolution takes along the
scale, the sum and the doubling of what it reads, and the sum and the curve of what it writes (face/compute.glsl).
"""
from collections import Counter
import hashlib
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from face_model import Graph  # noqa: E402

MODEL = '490e9ea734313e0de10fa0cd9e3c6133e36ea4db2b7a49bde9ef019f72796b8e'
IMAGE, POINTS, RICH, EACH, WIDE, MEAN, MASK = 'FromImage Points Rich Each Wide Mean Mask'.split()
RELU, HARD_SWISH, SIGMOID = 1, 3, 4


class Job:
    def __init__(self, program, reads, out, act=0, size=1, stride=1, pad=0, weights=0, bias=0):
        self.program, self.reads, self.out = program, reads, out
        self.act, self.size, self.stride, self.pad = act, size, stride, pad
        self.weights, self.bias = weights, bias
        self.skip, self.after = -1, 0


class Reads:
    """A tensor and what is done to it on the way in: times one number a channel, plus another, twice as large."""
    def __init__(self, tensor, gain=-1, plus=-1, twice=0):
        self.tensor, self.gain, self.plus, self.twice = tensor, gain, plus, twice

    def plain(self):
        return self.gain < 0 and self.plus < 0 and not self.twice


def convert(source):
    g = Graph(source)
    constants, tensors, jobs, values, made = {}, [], [], {}, {}
    weights = []
    uses = Counter(i for code, ins, _, _ in g.ops if code != 6 for i in ins)

    def tensor(i):
        _, h, w, c = g.shape(i)
        tensors.append((w, h, c))
        return len(tensors)-1

    def keep(count, at):
        """`count` numbers, each from `at`, by fours."""
        start = len(weights)//4
        weights.extend(at(i) for i in range(count))
        weights.extend([0]*(-len(weights) % 4))
        return start

    def half(i):
        data = constants[i]
        return struct.unpack(f'<{len(data)//2}H', data)

    def expect(what):
        if not what:
            raise ValueError('unexpected graph')

    values[g.inputs[0]] = Reads(tensor(g.inputs[0]))
    for code, ins, (out,), opt in g.ops:
        if code == 6:
            constants[out] = g.data(ins[0])
            continue
        first = values[ins[0]]
        if code in (3, 4):
            n, kh, kw, last = g.shape(ins[1])
            expect(kh == kw and opt.scalar(3 if code == 3 else 4, 'b') == 0)
            stride, w, bias = opt.scalar(1), half(ins[1]), half(ins[2])
            (iw, ih, ic), (_, oh, ow, oc) = tensors[first.tensor], g.shape(out)
            iw, ih = iw << first.twice, ih << first.twice
            over = [max(0, (o-1)*stride+kw-i) for o, i in ((ow, iw), (oh, ih))]
            expect(over[0]//2 == over[1]//2)
            places, outs = kw*kh, (oc+3)//4
            if code == 4:
                expect(first.plain() and kw in (3, 5))
                program = EACH if kw == 3 else WIDE
                at = keep(outs*places*4, lambda i: w[i//4 % places*last+i//4//places*4+i % 4]
                          if i//4//places*4+i % 4 < oc else 0)
            else:
                program = IMAGE if first.tensor == 0 else POINTS if first.plain() else RICH
                expect(first.tensor == 0 or kw == 1)
                fours = (ic+3)//4

                def matrix(i):
                    o, rest = i % 4, i//4
                    c, rest = rest % 4, rest//4
                    c, rest = c+rest % fours*4, rest//fours
                    k, o = rest % places, o+rest//places*4
                    return w[(o*places+k)*last+c] if o < oc and c < ic else 0
                at = keep(outs*places*fours*16, matrix)
            job = Job(program, first, tensor(out), 0, kw, stride, over[0]//2, at, keep(oc, bias.__getitem__))
            jobs.append(job)
            values[out], made[out] = Reads(job.out), job
        elif code in (14, 19, 117) and ins[0] in made:
            job = made[ins[0]]
            expect(uses[ins[0]] == 1 and not job.act and job.skip < 0)
            job.act = {14: SIGMOID, 19: RELU, 117: HARD_SWISH}[code]
            values[out], made[out] = first, job
        elif code == 14:
            expect(jobs[-1].program == MASK and out == g.outputs[0])
        elif code == 40:
            expect(first.gain < 0 and not first.twice)
            jobs.append(Job(MEAN, first, tensor(out)))
            values[out] = Reads(jobs[-1].out)
        elif code == 18:
            second = values[ins[1]]
            expect(first.plain() and second.plain() and tensors[second.tensor][:2] == (1, 1))
            values[out] = Reads(first.tensor, gain=second.tensor)
        elif code == 0:
            done = False
            for mine, other in (ins, ins[::-1]):
                job, skip = made.get(mine), values[other]
                if job and uses[mine] == 1 and job.skip < 0 and skip.plain() and skip.tensor < job.out:
                    job.skip, job.after = skip.tensor, int(job.act > 0)
                    values[out], done = Reads(job.out), True
                    break
            if not done:
                second = values[ins[1]]
                expect(second.plain() and first.plus < 0 and not first.twice)
                values[out] = Reads(first.tensor, first.gain, second.tensor)
        elif code == 23:
            expect(not first.twice and opt.scalar(3, 'b') == 1 and opt.scalar(2, 'b') == 0)
            values[out] = Reads(first.tensor, first.gain, first.plus, 1)
        elif code == 32:
            # Each point becomes two by two.
            w, bias = half(ins[1]), half(ins[2])
            expect(first.plain() and g.shape(ins[1])[1:3] == (2, 2) and len(bias) == 1)
            at = keep(len(w), w.__getitem__)
            jobs.append(Job(MASK, first, tensor(out), weights=at, bias=keep(1, bias.__getitem__)))
            values[out] = Reads(jobs[-1].out)
        else:
            raise ValueError(code)
    expect(jobs[-1].program == MASK)
    return tensors, jobs, weights


def main(source, header):
    if hashlib.sha256(source.read_bytes()).hexdigest() != MODEL:
        raise SystemExit(f'{source.name} is not the pinned model')
    tensors, jobs, weights = convert(source)
    rows = [', '.join(map(str, t)) for t in tensors]
    lines = [', '.join(map(str, (j.program, j.reads.tensor, j.out, j.reads.gain, j.reads.plus, j.reads.twice, j.skip, j.after,
                                 j.act, j.size, j.stride, j.pad, j.weights, j.bias))) for j in jobs]
    words = [f'0x{weights[i] | weights[i+1] << 16:08x}' for i in range(0, len(weights), 2)]
    with header.open('w', encoding='ascii', newline='\n') as out:
        out.write('#pragma once\n#include <cstdint>\nnamespace face {\n'
                  'inline constexpr int people_tensors[][3] = {\n{'+'},\n{'.join(rows)+'}};\n'
                  'inline constexpr int people_jobs[][14] = {\n{'+'},\n{'.join(lines)+'}};\n'
                  'alignas(64) inline const uint32_t people_weights[] = {\n')
        for i in range(0, len(words), 16):
            out.write(','.join(words[i:i+16])+',\n')
        out.write('};\n}\n')


if __name__ == '__main__':
    main(Path(sys.argv[1]), Path(sys.argv[2]))
