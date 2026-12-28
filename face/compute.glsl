// One job of a face model, for OpenGL 4.3 and Direct3D 11 alike. Each place of `room` holds four channels of one point:
// a picture is stored slice by slice, row by row. `kept` has the weights, two 16 bit numbers in each part.
#ifdef HLSL
cbuffer Step : register(b0) { uint4 p[7]; };
StructuredBuffer<uint2> kept : register(t0);
Texture2D<float4> image : register(t1);
RWStructuredBuffer<float4> room : register(u0);
#ifdef MASK
RWTexture2D<float> mask : register(u1);
#define OLD(at) mask[at]
#define NEW(at, v) mask[at] = v
#endif
#define vec2 float2
#define vec4 float4
#define ivec2 int2
#define toFloat asfloat
#define MAIN(n) [numthreads(n, 1, 1)] void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 own : SV_GroupThreadID)
#define OWN own.x
#define WAIT GroupMemoryBarrierWithGroupSync()
#define SHARED groupshared
#define ID id.x
#define SLICE group.y
#define PIXEL(at) image.Load(int3(at, 0))
vec4 fours(uint at) { uint2 w = kept[at]; return vec4(f16tof32(w.x), f16tof32(w.x >> 16), f16tof32(w.y), f16tof32(w.y >> 16)); }
#else
layout(std140, binding = 0) uniform Step { uvec4 p[7]; };
layout(std430, binding = 0) readonly buffer Kept { uvec2 kept[]; };
layout(std430, binding = 1) buffer Room { vec4 room[]; };
layout(binding = 15) uniform sampler2D image;
#ifdef MASK
layout(binding = 0, r32f) uniform image2D mask;
#define OLD(at) imageLoad(mask, at).x
#define NEW(at, v) imageStore(mask, at, vec4(v, 0.0, 0.0, 0.0))
#endif
#define toFloat uintBitsToFloat
#define MAIN(n) layout(local_size_x = n) in; void main()
#define ID gl_GlobalInvocationID.x
#define SLICE gl_WorkGroupID.y
#define OWN gl_LocalInvocationID.x
#define WAIT barrier()
#define SHARED shared
#define PIXEL(at) texelFetch(image, at, 0)
vec4 fours(uint at) { uvec2 w = kept[at]; return vec4(unpackHalf2x16(w.x), unpackHalf2x16(w.y)); }
#endif

#define IN p[0].x
#define IN_W p[0].y
#define IN_H p[0].z
#define IN_S p[0].w
#define OUT p[1].x
#define OUT_W p[1].y
#define OUT_H p[1].z
#define OUT_S p[1].w
#define SIZE p[2].x
#define STRIDE p[2].y
#define PAD p[2].z
#define WEIGHTS p[2].w
#define BIAS p[3].x
#define ACT p[3].y
#define SLOPE p[3].z
#define SKIP p[3].w
#define SKIP_S p[4].x
#define SKIP_HALF p[4].y
#define ROW p[4].z
#define SKIP_PLANE p[4].w
#define GAIN p[6].x
#define PLUS p[6].y
#define TWICE p[6].z
#define AFTER p[6].w
#define NONE 0xffffffffu
#define ZERO vec4(0.0, 0.0, 0.0, 0.0)

#ifdef LIGHT
// How light the middle of the first face is.
SHARED float parts[64];
MAIN(64)
{
    float sum = 0.0;
    for (uint i = OWN; i < 132u; i += 64u) {
        uint x = 80u + (i % 12u) * 8u, y = 88u + (i / 12u) * 8u;
        sum += dot(PIXEL(ivec2(int(x), int(ROW + y))).xyz, vec4(.3, .59, .11, 0.0).xyz);
    }
    parts[OWN] = sum;
    WAIT;
    if (OWN == 0u) {
        sum = 0.0;
        for (uint k = 0u; k < 64u; ++k)
            sum += parts[k];
        room[OUT] = vec4(sum / 132.0, 0.0, 0.0, 0.0);
    }
}
#elif defined(TOLD)
// The points the expressions are read from, two rows: around their middle and at one size.
SHARED vec2 pts[160];
SHARED vec2 sums[64];
SHARED float lens[64];
vec2 told(uint i)
{
    uint at = uint(fours(WEIGHTS + i / 4u)[i % 4u]) * 3u;
    return vec2(room[IN + at / 4u][at % 4u], room[IN + (at + 1u) / 4u][(at + 1u) % 4u]);
}
vec2 placed(uint i, vec2 middle, float size)
{
    return i < SIZE ? (pts[i] - middle) * size : vec2(0.0, 0.0);
}
MAIN(64)
{
    vec2 sum = vec2(0.0, 0.0);
    for (uint k = OWN; k < SIZE; k += 64u) {
        vec2 p_ = told(k);
        pts[k] = p_;
        sum += p_;
    }
    sums[OWN] = sum;
    WAIT;
    if (OWN == 0u) {
        sum = vec2(0.0, 0.0);
        for (uint k = 0u; k < 64u; ++k)
            sum += sums[k];
        sums[0] = sum / float(SIZE);
    }
    WAIT;
    vec2 middle = sums[0];
    float reach = 0.0;
    for (uint j = OWN; j < SIZE; j += 64u)
        reach += length(pts[j] - middle);
    lens[OWN] = reach;
    WAIT;
    if (OWN == 0u) {
        reach = 0.0;
        for (uint k = 0u; k < 64u; ++k)
            reach += lens[k];
        lens[0] = reach / float(SIZE);
    }
    WAIT;
    if (OWN < OUT_S) {
        float size = toFloat(p[5].x) / max(lens[0], .001);
        uint i = OWN * 4u;
        vec2 a = placed(i, middle, size), b = placed(i + 1u, middle, size), c = placed(i + 2u, middle, size),
             d = placed(i + 3u, middle, size);
        room[OUT + OWN * 2u] = vec4(a.x, b.x, c.x, d.x);
        room[OUT + OWN * 2u + 1u] = vec4(a.y, b.y, c.y, d.y);
    }
}
#elif defined(MEAN)
// The mean of each slice. A group shares the work.
SHARED vec4 parts[64];
MAIN(64)
{
    vec4 sum = ZERO;
    uint n = IN_W * IN_H, from = SLICE * n;
    for (uint i = OWN; i < n; i += 64u) {
        sum += room[IN + from + i];
        if (PLUS != NONE)
            sum += room[PLUS + from + i];
    }
    parts[OWN] = sum / float(n);
    WAIT;
    if (OWN == 0u) {
        sum = ZERO;
        for (uint k = 0u; k < 64u; ++k)
            sum += parts[k];
        room[OUT + SLICE] = sum;
    }
}
#elif defined(MASK)
// Each point becomes two by two, and a share from 0 to 1: how much of it is a person. What hardly changes follows
// slowly, so that an edge doesn't tremble, and what moves at once.
MAIN(64)
{
    if (ID < OUT_W * OUT_H) {
        uint x = ID % OUT_W, y = ID / OUT_W, from = IN + y / 2u * IN_W + x / 2u, at = WEIGHTS + (y % 2u * 2u + x % 2u) * 4u;
        float sum = fours(BIAS).x;
        for (uint k = 0u; k < 4u; ++k)
            sum += dot(room[from + k * IN_W * IN_H], fours(at + k));
        ivec2 place = ivec2(int(x), int(y));
        float now = 1.0 / (1.0 + exp(-clamp(sum, -30.0, 30.0))), old = OLD(place);
        NEW(place, old + (now - old) * min(1.0, 0.4 + 1.5 * abs(now - old)));
    }
}
#else
vec4 mixed(vec4 v, uint at)
{
    return v.x * fours(at) + v.y * fours(at + 1u) + v.z * fours(at + 2u) + v.w * fours(at + 3u);
}
// Each point by itself.
vec4 points(uint s, uint i)
{
    vec4 sum = ZERO;
    uint at = WEIGHTS + s * IN_S * 4u, from = IN + i;
    for (uint k = 0u; k < IN_S; ++k, at += 4u, from += IN_W * IN_H)
        sum += mixed(room[from], at);
    return sum;
}
// The same, with what is done to a value on the way in.
vec4 taken(uint k, uint i)
{
    uint from = k * IN_W * IN_H + i;
    vec4 v = room[IN + from];
    if (GAIN != NONE)
        v *= room[GAIN + k];
    if (PLUS != NONE)
        v += room[PLUS + from];
    return v;
}
vec4 rich(uint s, uint i)
{
    vec4 sum = ZERO;
    uint at = WEIGHTS + s * IN_S * 4u;
    // Between the four nearest, three parts of the nearer one.
    uint x = i % OUT_W, y = i / OUT_W, x0 = x / 2u, y0 = y / 2u;
    uint x1 = (x & 1u) == 1u ? min(x0 + 1u, IN_W - 1u) : max(x0, 1u) - 1u;
    uint y1 = (y & 1u) == 1u ? min(y0 + 1u, IN_H - 1u) : max(y0, 1u) - 1u;
    y0 *= IN_W;
    y1 *= IN_W;
    for (uint k = 0u; k < IN_S; ++k, at += 4u)
        if (TWICE == 0u)
            sum += mixed(taken(k, i), at);
        else
            sum += mixed((taken(k, y0 + x0) * 9.0 + (taken(k, y0 + x1) + taken(k, y1 + x0)) * 3.0 + taken(k, y1 + x1)) / 16.0, at);
    return sum;
}
#ifdef WIDE
#define SIDE 5u
#else
#define SIDE 3u
#endif
// Each slice by itself, with the points around.
vec4 each(uint s, uint i)
{
    vec4 sum = ZERO;
    int left = int(i % OUT_W * STRIDE) - int(PAD), top = int(i / OUT_W * STRIDE) - int(PAD);
    uint at = WEIGHTS + s * SIDE * SIDE, from = IN + s * IN_W * IN_H;
    for (uint j = 0u; j < SIDE * SIDE; ++j) {
        int px = left + int(j % SIDE), py = top + int(j / SIDE);
        if (px >= 0 && py >= 0 && px < int(IN_W) && py < int(IN_H))
            sum += room[from + uint(py) * IN_W + uint(px)] * fours(at + j);
    }
    return sum;
}
vec4 around(uint s, uint i)
{
    vec4 sum = ZERO;
    int left = int(i % OUT_W * STRIDE) - int(PAD), top = int(i / OUT_W * STRIDE) - int(PAD);
    uint at = WEIGHTS + s * SIZE * SIZE * IN_S * 4u;
    for (uint j = 0u; j < SIZE * SIZE; ++j) {
        int px = left + int(j % SIZE), py = top + int(j / SIZE);
        if (px < 0 || py < 0 || px >= int(IN_W) || py >= int(IN_H))
            continue;
#ifdef IMAGE
        vec4 v = PIXEL(ivec2(px, py + int(ROW))) * toFloat(p[5].x) + toFloat(p[5].y);
        sum += mixed(vec4(v.xyz, 0.0), at + j * 4u);
#else
        uint a = at + j * IN_S * 4u, from = IN + uint(py) * IN_W + uint(px);
        for (uint k = 0u; k < IN_S; ++k, a += 4u, from += IN_W * IN_H)
            sum += mixed(room[from], a);
#endif
    }
    return sum;
}
// Rows as columns: one number of the row `row`.
float turned(uint row, uint i) { return row < IN_W ? room[IN + i / 4u * IN_W + row][i % 4u] : 0.0; }
vec4 turn(uint s, uint i)
{
    if (i < PAD)
        return vec4(0.0, 0.0, 1.0, 0.0);
    i -= PAD;
    s *= 4u;
    return vec4(turned(s, i), turned(s + 1u, i), turned(s + 2u, i), turned(s + 3u, i));
}
// Mean and spread of all the numbers of one point.
vec2 spread(uint i)
{
    float mean = 0.0, sum = 0.0, inv = 1.0 / float(IN_S * 4u);
    for (uint k = 0u; k < IN_S; ++k)
        mean += dot(room[IN + k * IN_W + i], vec4(1.0, 1.0, 1.0, 1.0));
    mean *= inv;
    for (uint j = 0u; j < IN_S; ++j) {
        vec4 v = room[IN + j * IN_W + i] - mean;
        sum += dot(v, v);
    }
    return vec2(mean, 1.0 / sqrt(sum * inv + toFloat(p[5].y)));
}
#ifdef NORM
SHARED float s_part[64];
SHARED vec2 stats[4];
#endif
// What every kind ends with: what goes past it, then its curve.
void finish(uint s, uint i, vec4 sum)
{
    uint plane = OUT_W * OUT_H;
    vec4 past = ZERO;
    sum += fours(BIAS + s);
    if (s < SKIP_S) {
        if (SKIP_HALF != 0u) {
            uint wide = OUT_W * 2u, a = SKIP + s * SKIP_PLANE + i / OUT_W * 2u * wide + i % OUT_W * 2u;
            sum += max(max(room[a], room[a + 1u]), max(room[a + wide], room[a + wide + 1u]));
        } else {
            past = room[SKIP + s * SKIP_PLANE + i];
            if (AFTER == 0u)
                sum += past;
        }
    }
    if (ACT == 1u)
        sum = max(sum, ZERO);
    else if (ACT == 2u)
        sum = max(sum, ZERO) + min(sum, ZERO) * fours(SLOPE + s);
    else if (ACT == 3u)
        sum *= clamp(sum / 6.0 + 0.5, ZERO, ZERO + 1.0);
    else if (ACT == 4u)
        sum = 1.0 / (1.0 + exp(-clamp(sum, ZERO - 30.0, ZERO + 30.0)));
    if (AFTER != 0u)
        sum += past;
    room[OUT + s * plane + i] = sum;
}
MAIN(64)
{
#ifdef NORM
    if (SIZE == 0u) {
        if (ID < OUT_W) {
            vec2 by = spread(ID);
            for (uint s = 0u; s < OUT_S; ++s) {
                vec4 v = (room[IN + s * IN_W + ID] - by.x) * by.y;
                room[OUT + s * OUT_W + ID] = v * fours(WEIGHTS + s) + fours(SLOPE + s);
            }
        }
    } else {
        uint r = OWN >> 4u, lane = OWN & 15u, row = SLICE * 4u + r;
        float inv = 1.0 / float(IN_S * 4u);
        float m = 0.0;
        if (row < IN_W)
            for (uint k = lane; k < IN_S; k += 16u)
                m += dot(room[IN + k * IN_W + row], vec4(1.0, 1.0, 1.0, 1.0));
        s_part[OWN] = m;
        WAIT;
        if (lane == 0u) {
            float total = 0.0;
            for (uint k = 0u; k < 16u; ++k)
                total += s_part[r * 16u + k];
            stats[r].x = total * inv;
        }
        WAIT;
        float mean = stats[r].x, v2 = 0.0;
        if (row < IN_W)
            for (uint k = lane; k < IN_S; k += 16u) {
                vec4 d = room[IN + k * IN_W + row] - mean;
                v2 += dot(d, d);
            }
        s_part[OWN] = v2;
        WAIT;
        if (lane == 0u) {
            float total = 0.0;
            for (uint k = 0u; k < 16u; ++k)
                total += s_part[r * 16u + k];
            stats[r].y = 1.0 / sqrt(total * inv + toFloat(p[5].y));
        }
        WAIT;
        if (ID < OUT_W) {
            uint base = SLICE * 4u;
            vec4 v = vec4(
                base < IN_W ? (turned(base, ID) - stats[0].x) * stats[0].y : 0.0,
                base + 1u < IN_W ? (turned(base + 1u, ID) - stats[1].x) * stats[1].y : 0.0,
                base + 2u < IN_W ? (turned(base + 2u, ID) - stats[2].x) * stats[2].y : 0.0,
                base + 3u < IN_W ? (turned(base + 3u, ID) - stats[3].x) * stats[3].y : 0.0);
            float one = fours(WEIGHTS + ID / 4u)[ID % 4u], more = fours(SLOPE + ID / 4u)[ID % 4u];
            room[OUT + SLICE * OUT_W + ID] = v * vec4(one, one, one, one) + vec4(more, more, more, more);
        }
    }
#else
    // A group shares its slice, so that it reads each weight once for all of its points.
    if (ID < OUT_W * OUT_H)
#if defined(POINTS)
        finish(SLICE, ID, points(SLICE, ID));
#elif defined(TURN)
        finish(SLICE, ID, turn(SLICE, ID));
#elif defined(RICH)
        finish(SLICE, ID, rich(SLICE, ID));
#elif defined(EACH) || defined(WIDE)
        finish(SLICE, ID, each(SLICE, ID));
#else
        finish(SLICE, ID, around(SLICE, ID));
#endif
#endif
}
#endif
