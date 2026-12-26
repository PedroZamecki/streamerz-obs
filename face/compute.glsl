// One job of a face model, for OpenGL 4.3 and Direct3D 11 alike. Each place of `room` holds four channels of one point:
// a picture is stored slice by slice, row by row. `kept` has the weights, two 16 bit numbers in each part.
#ifdef HLSL
cbuffer Step : register(b0) { uint4 p[6]; };
StructuredBuffer<uint2> kept : register(t0);
Texture2D<float4> image : register(t1);
RWStructuredBuffer<float4> room : register(u0);
#define vec2 float2
#define vec4 float4
#define ivec2 int2
#define toFloat asfloat
#define MAIN(n) [numthreads(n, 1, 1)] void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID)
#define ID id.x
#define SLICE group.y
#define PIXEL(at) image.Load(int3(at, 0))
vec4 fours(uint at) { uint2 w = kept[at]; return vec4(f16tof32(w.x), f16tof32(w.x >> 16), f16tof32(w.y), f16tof32(w.y >> 16)); }
#else
layout(std140, binding = 0) uniform Step { uvec4 p[6]; };
layout(std430, binding = 0) readonly buffer Kept { uvec2 kept[]; };
layout(std430, binding = 1) buffer Room { vec4 room[]; };
layout(binding = 15) uniform sampler2D image;
#define toFloat uintBitsToFloat
#define MAIN(n) layout(local_size_x = n) in; void main()
#define ID gl_GlobalInvocationID.x
#define SLICE gl_WorkGroupID.y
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
#define ZERO vec4(0.0, 0.0, 0.0, 0.0)

#ifdef LIGHT
// How light the middle of the first face is.
MAIN(1)
{
    float sum = 0.0;
    for (uint y = 88u; y < 176u; y += 8u)
        for (uint x = 80u; x < 176u; x += 8u)
            sum += dot(PIXEL(ivec2(int(x), int(ROW + y))).xyz, vec4(.3, .59, .11, 0.0).xyz);
    room[OUT] = vec4(sum / 132.0, 0.0, 0.0, 0.0);
}
#elif defined(TOLD)
// The points the expressions are read from, two rows: around their middle and at one size.
vec2 told(uint i)
{
    uint at = uint(fours(WEIGHTS + i / 4u)[i % 4u]) * 3u;
    return vec2(room[IN + at / 4u][at % 4u], room[IN + (at + 1u) / 4u][(at + 1u) % 4u]);
}
vec2 placed(uint i, vec2 middle, float size)
{
    return i < SIZE ? (told(i) - middle) * size : vec2(0.0, 0.0);
}
MAIN(1)
{
    vec2 middle = vec2(0.0, 0.0);
    for (uint k = 0u; k < SIZE; ++k)
        middle += told(k) / float(SIZE);
    float reach = 0.0;
    for (uint j = 0u; j < SIZE; ++j)
        reach += length(told(j) - middle) / float(SIZE);
    float size = toFloat(p[5].x) / max(reach, .001);
    uint i = SLICE * 4u;
    vec2 a = placed(i, middle, size), b = placed(i + 1u, middle, size), c = placed(i + 2u, middle, size),
         d = placed(i + 3u, middle, size);
    room[OUT + SLICE * 2u] = vec4(a.x, b.x, c.x, d.x);
    room[OUT + SLICE * 2u + 1u] = vec4(a.y, b.y, c.y, d.y);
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
// Each slice by itself, with the points around.
vec4 each(uint s, uint i)
{
    vec4 sum = ZERO;
    int left = int(i % OUT_W * STRIDE) - int(PAD), top = int(i / OUT_W * STRIDE) - int(PAD);
    uint at = WEIGHTS + s * 9u, from = IN + s * IN_W * IN_H;
    for (uint j = 0u; j < 9u; ++j) {
        int px = left + int(j % 3u), py = top + int(j / 3u);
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
    float mean = 0.0, sum = 0.0, n = float(IN_S * 4u);
    for (uint k = 0u; k < IN_S; ++k)
        mean += dot(room[IN + k * IN_W + i], vec4(1.0, 1.0, 1.0, 1.0)) / n;
    for (uint j = 0u; j < IN_S; ++j) {
        vec4 v = room[IN + j * IN_W + i] - mean;
        sum += dot(v, v) / n;
    }
    return vec2(mean, 1.0 / sqrt(sum + toFloat(p[5].y)));
}
float normed(uint row, uint i)
{
    vec2 by = spread(min(row, IN_W - 1u));
    return row < IN_W ? (turned(row, i) - by.x) * by.y : 0.0;
}
vec4 norm(uint s, uint i)
{
    vec4 v, scale, shift;
    if (SIZE == 0u) {
        vec2 by = spread(i);
        v = (room[IN + s * IN_W + i] - by.x) * by.y;
        scale = fours(WEIGHTS + s);
        shift = fours(SLOPE + s);
    } else {
        uint row = s * 4u;
        v = vec4(normed(row, i), normed(row + 1u, i), normed(row + 2u, i), normed(row + 3u, i));
        float one = fours(WEIGHTS + i / 4u)[i % 4u], more = fours(SLOPE + i / 4u)[i % 4u];
        scale = vec4(one, one, one, one);
        shift = vec4(more, more, more, more);
    }
    return v * scale + shift;
}
// What every kind ends with: what goes past it, then its curve.
void finish(uint s, uint i, vec4 sum)
{
    uint plane = OUT_W * OUT_H;
    sum += fours(BIAS + s);
    if (s < SKIP_S) {
        if (SKIP_HALF != 0u) {
            uint wide = OUT_W * 2u, a = SKIP + s * SKIP_PLANE + i / OUT_W * 2u * wide + i % OUT_W * 2u;
            sum += max(max(room[a], room[a + 1u]), max(room[a + wide], room[a + wide + 1u]));
        } else {
            sum += room[SKIP + s * SKIP_PLANE + i];
        }
    }
    if (ACT == 1u)
        sum = max(sum, ZERO);
    else if (ACT == 2u)
        sum = max(sum, ZERO) + min(sum, ZERO) * fours(SLOPE + s);
    room[OUT + s * plane + i] = sum;
}
MAIN(64)
{
    // A group shares its slice, so that it reads each weight once for all of its points.
    if (ID < OUT_W * OUT_H)
#if defined(POINTS)
        finish(SLICE, ID, points(SLICE, ID));
#elif defined(TURN)
        finish(SLICE, ID, turn(SLICE, ID));
#elif defined(NORM)
        room[OUT + SLICE * OUT_W + ID] = norm(SLICE, ID);
#elif defined(EACH)
        finish(SLICE, ID, each(SLICE, ID));
#else
        finish(SLICE, ID, around(SLICE, ID));
#endif
}
#endif
