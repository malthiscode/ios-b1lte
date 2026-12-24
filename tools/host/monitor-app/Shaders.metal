// The pictures of GPU.swift, which has the same formulas for the expected ones.
#include <metal_stdlib>
using namespace metal;

struct Full { float4 position [[position]]; float2 uv; };

vertex Full full_vertex(uint i [[vertex_id]])
{
    float2 p = float2(i & 1, i >> 1) * 2;   // one triangle over the whole picture
    return { float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1), p };
}

fragment float4 gradient_fragment(Full in [[stage_in]]) { return float4(in.uv, 0.5, 1); }

struct Ball { float4 position [[position]]; float3 normal; };
struct Scene { float4x4 view; float grid; float spin; };

vertex Ball sphere_vertex(uint i [[vertex_id]], const device packed_float3 *points [[buffer(0)]])
{
    float3 n = points[i];
    return { float4(n.xy * 0.9, 0.5 - n.z * 0.4, 1), n };
}

fragment float4 normal_fragment(Ball in [[stage_in]]) { return float4(normalize(in.normal) * 0.5 + 0.5, 1); }

vertex float4 edge_vertex(uint i [[vertex_id]])
{
    const float2 p[3] = { float2(-0.8, -0.8), float2(0.8, -0.5), float2(-0.3, 0.8) };
    return float4(p[i], 0, 1);
}

fragment float4 white_fragment() { return float4(1); }

// six tiles, one a face: s and t cover nine tenths of it
fragment float4 cube_fragment(Full in [[stage_in]], texturecube<float> cube [[texture(0)]])
{
    float2 tile = in.uv * float2(3, 2);
    uint face = uint(tile.x) + 3 * uint(tile.y);
    float2 st = (fract(tile) * 2 - 1) * 0.9;
    float s = st.x, t = st.y;
    float3 d = face == 0 ? float3(1, -t, -s) : face == 1 ? float3(-1, -t, s) : face == 2 ? float3(s, 1, t)
             : face == 3 ? float3(s, -1, -t) : face == 4 ? float3(s, -t, 1) : float3(-s, -t, -1);
    constexpr sampler nearest(filter::nearest);
    return cube.sample(nearest, d);
}

constant float weights[5] = { 0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541, 0.0162162162 };

fragment float4 blur_fragment(Full in [[stage_in]], texture2d<float> source [[texture(0)]], constant int2 &step [[buffer(0)]])
{
    int2 p = int2(in.position.xy), last = int2(source.get_width(), source.get_height()) - 1;
    float4 sum = 0;
    for (int k = -4; k <= 4; k++)
        sum += source.read(uint2(clamp(p + step * k, 0, last))) * weights[abs(k)];
    return sum;
}

// a pane of glass over the picture: what is behind it blurred, enlarged by a third and lighter
fragment float4 glass_fragment(Full in [[stage_in]], texture2d<float> sharp [[texture(0)]], texture2d<float> soft [[texture(1)]])
{
    int2 p = int2(in.position.xy), size = int2(sharp.get_width(), sharp.get_height());
    if (any(p < size / 4) || any(p >= size * 3 / 4))
        return sharp.read(uint2(p));
    int2 behind = size / 2 + (p - size / 2) * 3 / 4;
    return mix(soft.read(uint2(behind)), float4(1), 0.25);
}

kernel void hash_kernel(const device uint *in [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]])
{
    uint x = in[i] ^ i;
    for (int k = 0; k < 16; k++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    out[i] = x;
}

// the load: a cube of turning spheres
vertex Ball load_vertex(uint i [[vertex_id]], uint k [[instance_id]], const device packed_float3 *points [[buffer(0)]],
                        constant Scene &scene [[buffer(1)]])
{
    float3 n = points[i];
    uint g = uint(scene.grid);
    float3 cell = (float3(k % g, k / g % g, k / (g * g)) + 0.5) / scene.grid * 2 - 1;
    float a = scene.spin, c = cos(a), s = sin(a);
    float3 p = cell + n * (0.7 / scene.grid);
    p = float3(c * p.x + s * p.z, p.y, c * p.z - s * p.x);
    return { scene.view * float4(p, 1), float3(c * n.x + s * n.z, n.y, c * n.z - s * n.x) };
}

fragment float4 load_fragment(Ball in [[stage_in]])
{
    float3 n = normalize(in.normal), l = normalize(float3(0.4, 0.7, 0.6));
    float light = max(dot(n, l), 0.0) * 0.8 + 0.2 + pow(max(dot(n, normalize(l + float3(0, 0, 1))), 0.0), 40);
    return float4((n * 0.3 + 0.6) * light, 1);
}

// ---- Perf.swift: its workload has a version; a change here changes the version there

vertex float4 plain_vertex(uint i [[vertex_id]]) { return float4(float2(i & 1, i >> 1) * 4 - 1, 0, 1); }

fragment float4 color_fragment(constant float4 &color [[buffer(0)]]) { return color; }

struct Tile { float4 position [[position]]; float4 color [[flat]]; };
struct TileData { float4 rect; float4 color; };   // x, y, width, height in the picture's units (0 to 1, from the top)

vertex Tile tile_vertex(uint i [[vertex_id]], constant TileData &t [[buffer(0)]])
{
    float2 p = t.rect.xy + float2(i & 1, i >> 1) * t.rect.zw;
    return { float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1), t.color };
}

fragment float4 tile_fragment(Tile in [[stage_in]]) { return in.color; }

// sixteen filtered reads around the pixel, whose mean is the pixel's own colour on a gradient
fragment float4 sample_fragment(Full in [[stage_in]], texture2d<float> source [[texture(0)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float2 one = 1 / float2(source.get_width(), source.get_height());
    float4 sum = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            sum += source.sample(smooth, in.uv + (float2(x, y) - 1.5) * 2 * one);
    return sum / 16;
}

// ---- Server.swift: work of the shape of backboardd's; same version as Perf.swift's

struct Quad { float4 position [[position]]; float2 uv; float4 color [[flat]]; };

vertex Quad quad_vertex(uint i [[vertex_id]], constant TileData &t [[buffer(0)]])
{
    float2 corner = float2(i & 1, i >> 1), p = t.rect.xy + corner * t.rect.zw;
    return { float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1), corner, t.color };
}

fragment float4 quad_fragment(Quad in [[stage_in]], texture2d<float> source [[texture(0)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    return source.sample(smooth, in.uv) + in.color;
}

struct Main { float4 color [[color(0)]]; float4 wide [[color(1)]]; float depth [[color(2)]]; };

fragment Main main_fragment(Quad in [[stage_in]], texture2d<float> source [[texture(0)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float4 c = source.sample(smooth, in.uv) + in.color;
    return { c, c, in.uv.y };
}

struct Taps { float4 tap[14]; };   // x, y: how far, in uv; z: its weight

// 27 taps in 14 reads: the middle, then 13 pairs of neighbours, each read once between the two
fragment float4 taps_fragment(Full in [[stage_in]], texture2d<float> source [[texture(0)]], constant Taps &t [[buffer(0)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float4 sum = 0;
    for (int i = 0; i < 14; i++)
        sum += source.sample(smooth, in.uv + t.tap[i].xy) * t.tap[i].z;
    return sum;
}

struct Many { float4 value[20]; };

fragment float4 constants_fragment(Full in [[stage_in]], constant Many &many [[buffer(0)]])
{
    float4 sum = 0;
    for (int i = 0; i < 20; i++)
        sum += many.value[i];
    return sum;
}
