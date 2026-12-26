// The scenes of Renderer.swift. The structures are its own: change both.
#include <metal_stdlib>
using namespace metal;

struct Scene {
    float4x4 view, light;       // the world to the screen, and to the shadow map
    float4 eye, sun;            // sun: towards it
    float4 how;                 // time, aspect, travelled, backdrop
    float4 post;                // threshold of the glow, its strength, glass (0 or 1), shadows (0 or 1)
};
struct Instance { float4 place, turn, paint, shape; };   // xyz scale; axis angle; rgb kind; stretch alpha
enum { MATTE, GLOW, MIRROR, CHECKER, GRID, ROCK };

struct Point { packed_float3 position, normal; };
struct Lit { float4 position [[position]]; float3 world, normal; float4 paint [[flat]]; float alpha [[flat]]; };

static float3 turned(float3 p, float4 q)
{
    float c = cos(q.w), s = sin(q.w);
    return p * c + cross(q.xyz, p) * s + q.xyz * dot(q.xyz, p) * (1 - c);
}

static float3 placed(float3 p, Instance i, constant Scene &scene)
{
    float3 at = i.place.xyz;
    if (int(i.paint.w) == ROCK)
        at.z = fmod(at.z + scene.how.z, 90) - 84;
    return turned(p * i.shape.xyz * i.place.w, i.turn) + at;
}

vertex Lit mesh_vertex(uint v [[vertex_id]], uint k [[instance_id]], const device Point *points [[buffer(0)]],
                       constant Scene &scene [[buffer(1)]], const device Instance *all [[buffer(2)]])
{
    Instance i = all[k];
    float3 world = placed(points[v].position, i, scene);
    return { scene.view * float4(world, 1), world, turned(float3(points[v].normal) / i.shape.xyz, i.turn), i.paint, i.shape.w };
}

vertex float4 shadow_vertex(uint v [[vertex_id]], uint k [[instance_id]], const device Point *points [[buffer(0)]],
                            constant Scene &scene [[buffer(1)]], const device Instance *all [[buffer(2)]])
{
    return scene.light * float4(placed(points[v].position, all[k], scene), 1);
}

fragment float4 mesh_fragment(Lit in [[stage_in]], constant Scene &scene [[buffer(1)]], depth2d<float> shadow [[texture(0)]],
                              texturecube<float> room [[texture(1)]], texture2d<float> checker [[texture(2)]])
{
    constexpr sampler near(compare_func::less_equal, filter::linear, address::clamp_to_edge);
    constexpr sampler smooth(filter::linear, mip_filter::linear, address::repeat, max_anisotropy(8));
    float3 n = normalize(in.normal), eye = normalize(scene.eye.xyz - in.world), paint = in.paint.rgb;
    int kind = int(in.paint.w);
    if (kind == GLOW)
        return float4(paint, in.alpha);
    if (kind == MIRROR)
        return float4(room.sample(smooth, reflect(-eye, n)).rgb * paint + pow(1 - max(dot(n, eye), 0.0), 4) * 0.4, in.alpha);
    if (kind == CHECKER)
        paint *= checker.sample(smooth, in.world.xz * 0.25).rgb;
    if (kind == GRID) {
        float2 p = float2(in.world.x, in.world.z - scene.how.z) * 0.5, width = fwidth(p) * 1.5;
        float2 line = 1 - smoothstep(0, width, abs(fract(p) - 0.5));
        paint = mix(paint, float3(0.1, 0.9, 1.2), max(line.x, line.y) * exp(-length(in.world - scene.eye.xyz) * 0.05));
    }
    float lit = 1;
    if (scene.post.w > 0) {
        float4 l = scene.light * float4(in.world + n * 0.03, 1);
        float2 uv = l.xy * float2(0.5, -0.5) + 0.5;
        lit = 0;
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++)
                lit += shadow.sample_compare(near, uv + float2(x, y) / 1024, l.z - 0.002) / 9;
        if (any(uv < 0) || any(uv > 1))
            lit = 1;
    }
    float3 half_way = normalize(scene.sun.xyz + eye);
    float3 c = paint * (0.25 + 0.75 * lit * max(dot(n, scene.sun.xyz), 0.0)) + lit * pow(max(dot(n, half_way), 0.0), 50) * 0.5;
    if (kind == GRID || kind == ROCK)
        c = mix(float3(0.02, 0.02, 0.07), c, exp(-length(in.world - scene.eye.xyz) * 0.025));
    return float4(c, in.alpha);
}

struct Full { float4 position [[position]]; float2 uv; };

vertex Full full_vertex(uint i [[vertex_id]])
{
    float2 p = float2(i & 1, i >> 1) * 2;
    return { float4(p.x * 2 - 1, 1 - p.y * 2, 1, 1), p };
}

static float noise_at(float3 p)     // whole numbers only: the same on every GPU
{
    uint3 q = uint3(int3(p));
    uint x = q.x * 374761393u + q.y * 668265263u + q.z * 2147483647u;
    x = (x ^ (x >> 13)) * 1274126177u;
    return float((x ^ (x >> 16)) & 0xffff) / 65535;
}

static float noise(float3 p)
{
    float3 i = floor(p), f = p - i, u = f * f * (3 - 2 * f);
    float r = 0;
    for (int k = 0; k < 8; k++) {
        float3 o = float3(k & 1, (k >> 1) & 1, k >> 2), w = mix(1 - u, u, o);
        r += noise_at(i + o) * w.x * w.y * w.z;
    }
    return r;
}

static float clouds(float3 p)
{
    float r = 0, a = 0.5;
    for (int k = 0; k < 6; k++, a *= 0.5, p = p * 2.03 + 17)
        r += noise(p) * a;
    return r;
}

static float3 stars(float2 p)
{
    float2 cell = floor(p * 40), f = fract(p * 40) - 0.5;
    float h = noise_at(float3(cell + 500, 7));
    return h > 0.93 ? float3((1 - smoothstep(0.02, 0.12, length(f))) * (h - 0.9) * 10) : float3(0);
}

static float3 chart(float2 uv)
{
    if (uv.y < 0.25) {      // eight bars: white, yellow, cyan, green, magenta, red, blue, black
        int k = int(uv.x * 8);
        return float3((k & 2) == 0, (k & 4) == 0, (k & 1) == 0);
    }
    if (uv.y < 0.35) return float3(uv.x);
    if (uv.y < 0.45) return float3(floor(uv.x * 11) / 10);
    if (uv.y < 0.50) return float3(uv.x, 0, 0);
    if (uv.y < 0.55) return float3(0, uv.x, 0);
    if (uv.y < 0.60) return float3(0, 0, uv.x);
    return float3(0.5);
}

fragment float4 backdrop_fragment(Full in [[stage_in]], constant Scene &scene [[buffer(1)]])
{
    float2 p = (in.uv * 2 - 1) * float2(scene.how.y, 1);
    int kind = int(scene.how.w);
    if (kind == 1) {
        float3 c = chart(in.uv);
        float r = length(p - float2(0, 0.55));
        if (in.uv.y > 0.60 && r < 0.33)
            c = float3(smoothstep(-0.5, 0.5, sin(r * 120) / (fwidth(r) * 120 + 0.001)));
        return float4(c, 1);
    }
    float3 c = mix(float3(0.01, 0.01, 0.04), float3(0.08, 0.03, 0.16), in.uv.y) + stars(p);
    if (kind == 2) {
        float r = length(p) / 0.42;
        if (r < 1) {
            float3 n = float3(p.x / 0.42, -p.y / 0.42, sqrt(1 - r * r));
            float a = scene.how.x * 0.15;
            float3 q = float3(n.x * cos(a) + n.z * sin(a), n.y, n.z * cos(a) - n.x * sin(a));
            float land = clouds(q * 3 + 20), sky = clouds(q * 5 + float3(scene.how.x * 0.05 + 60, 40, 40));
            float3 ground = land < 0.5 ? mix(float3(0.01, 0.06, 0.25), float3(0.03, 0.3, 0.5), land * 2)
                                       : mix(float3(0.1, 0.35, 0.08), float3(0.6, 0.5, 0.35), (land - 0.5) * 5);
            ground = mix(ground, float3(1), smoothstep(0.52, 0.72, sky));
            float sun = max(dot(n, normalize(float3(-0.5, 0.5, 0.7))), 0.0);
            c = ground * (sun + 0.02) + float3(0.2, 0.5, 1) * pow(1 - n.z, 3) * sun;
        } else
            c += float3(0.15, 0.4, 1) * exp((1 - r) * 18) * max(dot(normalize(float2(p.x, -p.y)), float2(-0.7, 0.7)), 0.0);
    }
    return float4(c, 1);
}

kernel void particle_kernel(device float4 *out [[buffer(0)]], constant Scene &scene [[buffer(1)]], uint i [[thread_position_in_grid]])
{
    float a = noise_at(float3(i, 1, 0)), b = noise_at(float3(i, 2, 0)), c = noise_at(float3(i, 3, 0));
    float age = fract(a + scene.how.x * 0.2), turn = (b + age * 1.5) * 6.2831853, wide = 0.2 + age * 2 * (0.6 + 0.4 * c);
    out[i] = float4(cos(turn) * wide, age * 4.5 - 2.2 + (c - 0.5) * 0.3, sin(turn) * wide, age);
}

struct Spark { float4 position [[position]]; float2 uv; float3 paint [[flat]]; };

vertex Spark spark_vertex(uint v [[vertex_id]], uint k [[instance_id]], const device float4 *all [[buffer(0)]], constant Scene &scene [[buffer(1)]])
{
    float2 corner = float2(v & 1, v >> 1) * 2 - 1;
    float4 p = scene.view * float4(all[k].xyz, 1);
    p.xy += corner * 0.035 * float2(1 / scene.how.y, 1);
    float age = all[k].w;
    return { p, corner, mix(float3(1, 0.5, 0.1), float3(0.1, 0.3, 1), age) * (1 - age) * 0.35 };
}

fragment float4 spark_fragment(Spark in [[stage_in]]) { return float4(in.paint * max(1 - length(in.uv), 0.0), 0); }

fragment float4 bright_fragment(Full in [[stage_in]], texture2d<float> source [[texture(0)]], constant Scene &scene [[buffer(1)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    return float4(max(source.sample(smooth, in.uv).rgb - scene.post.x, 0), 1);
}

fragment float4 blur_fragment(Full in [[stage_in]], texture2d<float> source [[texture(0)]], constant float2 &step [[buffer(0)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float4 sum = 0;
    float total = 0;
    for (int k = -8; k <= 8; k++) {
        float w = exp(-k * k / 24.0);
        sum += source.sample(smooth, in.uv + step * k) * w;
        total += w;
    }
    return sum / total;
}

fragment float4 final_fragment(Full in [[stage_in]], texture2d<float> sharp [[texture(0)]], texture2d<float> soft [[texture(1)]],
                               constant Scene &scene [[buffer(1)]])
{
    constexpr sampler smooth(filter::linear, address::clamp_to_edge);
    float3 c = sharp.sample(smooth, in.uv).rgb;
    if (scene.post.z > 0) {
        float2 p = (in.uv * 2 - 1) * float2(scene.how.y, 1), box = float2(scene.how.y * 0.8, 0.28);
        float2 q = abs(p) - box + 0.14;
        float d = length(max(q, 0)) + min(max(q.x, q.y), 0.0) - 0.14, edge = fwidth(d);     // under 0: inside the pane
        float rim = smoothstep(-0.10, 0, d);
        float2 bent = in.uv - (in.uv - 0.5) * rim * rim * 0.35;
        float3 glass = soft.sample(smooth, bent).rgb * 0.85 + 0.12 + smoothstep(-0.012, 0, d) * 0.35;
        return float4(mix(glass, c, smoothstep(-edge, edge, d)), 1);
    }
    return float4(c + soft.sample(smooth, in.uv).rgb * scene.post.y, 1);
}
