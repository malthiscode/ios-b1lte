// B2L Diag: the Metal shaders of the GPU tests (built into default.metallib by build.sh). Kept plain on purpose: each
// scene exercises one feature, so that a failure on the Mali points at that feature.
#include <metal_stdlib>
using namespace metal;

struct Uniforms {
    float4x4 mvp;
    float4x4 model;
    float time;
    float aspect;
    float2 pad;
};

struct VOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float3 normal;
};

// 2D: a triangle with a color at each corner (vertex attributes from a buffer, interpolation)
struct ColorVertex { float2 pos; float4 color; };
vertex VOut tri_vertex(uint vid [[vertex_id]], const device ColorVertex *v [[buffer(0)]], constant Uniforms &u [[buffer(1)]])
{
    float c = cos(u.time), s = sin(u.time);
    float2 p = float2(c * v[vid].pos.x - s * v[vid].pos.y, s * v[vid].pos.x + c * v[vid].pos.y);
    VOut o;
    o.position = float4(p.x / u.aspect, p.y, 0, 1);
    o.color = v[vid].color;
    o.uv = 0;
    o.normal = 0;
    return o;
}
fragment float4 color_fragment(VOut in [[stage_in]]) { return in.color; }

// a textured quad: a texture made on the CPU, a sampler with repeat and linear filtering
vertex VOut quad_vertex(uint vid [[vertex_id]], constant Uniforms &u [[buffer(1)]])
{
    float2 corners[4] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1) };
    float2 p = corners[vid] * 0.8;
    VOut o;
    o.position = float4(p.x / u.aspect, p.y, 0, 1);
    o.uv = corners[vid] * 2.0 + float2(u.time * 0.3, 0);
    o.color = 1;
    o.normal = 0;
    return o;
}
fragment float4 quad_fragment(VOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]])
{
    return tex.sample(smp, in.uv);
}

// 3D: a cube, a depth buffer, a matrix per frame, light from the normals
struct CubeVertex { float3 pos; float3 normal; float4 color; };
vertex VOut cube_vertex(uint vid [[vertex_id]], const device CubeVertex *v [[buffer(0)]], constant Uniforms &u [[buffer(1)]])
{
    VOut o;
    o.position = u.mvp * float4(v[vid].pos, 1);
    o.normal = (u.model * float4(v[vid].normal, 0)).xyz;
    o.color = v[vid].color;
    o.uv = 0;
    return o;
}
fragment float4 cube_fragment(VOut in [[stage_in]])
{
    float3 light = normalize(float3(0.4, 0.7, 1.0));
    float d = max(dot(normalize(in.normal), light), 0.0);
    return float4(in.color.rgb * (0.25 + 0.75 * d), 1);
}

// a full-screen fragment shader: plasma from sin/cos per pixel (ALU load, no texture)
vertex VOut full_vertex(uint vid [[vertex_id]])
{
    float2 p = float2((vid << 1) & 2, vid & 2);
    VOut o;
    o.position = float4(p * 2.0 - 1.0, 0, 1);
    o.uv = float2(p.x, 1.0 - p.y);
    o.color = 1;
    o.normal = 0;
    return o;
}
fragment float4 plasma_fragment(VOut in [[stage_in]], constant Uniforms &u [[buffer(1)]])
{
    float2 p = (in.uv - 0.5) * float2(u.aspect, 1) * 6.0;
    float t = u.time;
    float v = sin(p.x + t) + sin(p.y * 1.3 + t * 1.7) + sin((p.x + p.y) * 0.7 + t * 0.6) + sin(length(p) * 1.5 - t * 2.0);
    return float4(0.5 + 0.5 * sin(v * 1.2), 0.5 + 0.5 * sin(v * 1.2 + 2.1), 0.5 + 0.5 * sin(v * 1.2 + 4.2), 1);
}

// instancing: one quad drawn N times, each instance placed from its index
vertex VOut particle_vertex(uint vid [[vertex_id]], uint iid [[instance_id]], constant Uniforms &u [[buffer(1)]])
{
    float2 corners[4] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1) };
    float fi = float(iid);
    float a = fi * 2.39996 + u.time * (0.2 + fract(fi * 0.618) * 0.8);
    float r = sqrt(fract(fi * 0.0007 + 0.001)) * 0.95;
    float2 center = float2(cos(a), sin(a)) * r;
    VOut o;
    o.position = float4((center + corners[vid] * 0.012) * float2(1.0 / u.aspect, 1), 0, 1);
    o.color = float4(0.5 + 0.5 * cos(fi * 0.01 + float3(0, 2, 4)), 1);
    o.uv = corners[vid];
    o.normal = 0;
    return o;
}
fragment float4 particle_fragment(VOut in [[stage_in]])
{
    float d = length(in.uv);
    if (d > 1.0) {
        discard_fragment();
    }
    return float4(in.color.rgb, 1.0 - d);
}

// blending: translucent discs over each other (alpha blending set in the pipeline)
vertex VOut disc_vertex(uint vid [[vertex_id]], uint iid [[instance_id]], constant Uniforms &u [[buffer(1)]])
{
    float2 corners[4] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1) };
    float a = float(iid) * 2.0944 + u.time;
    float2 center = float2(cos(a), sin(a)) * 0.25;
    VOut o;
    o.position = float4((center + corners[vid] * 0.45) * float2(1.0 / u.aspect, 1), 0, 1);
    float3 rgb[3] = { float3(1, 0.2, 0.2), float3(0.2, 1, 0.2), float3(0.2, 0.4, 1) };
    o.color = float4(rgb[iid % 3], 0.55);
    o.uv = corners[vid];
    o.normal = 0;
    return o;
}
fragment float4 disc_fragment(VOut in [[stage_in]])
{
    if (length(in.uv) > 1.0) {
        discard_fragment();
    }
    return in.color;
}

// render to texture, then a post-process pass that reads it (blur + vignette)
fragment float4 post_fragment(VOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]],
                              constant Uniforms &u [[buffer(1)]])
{
    float2 px = 1.0 / float2(tex.get_width(), tex.get_height());
    float k = 2.0 + 2.0 * sin(u.time);
    float4 sum = 0;
    for (int y = -2; y <= 2; y++) {
        for (int x = -2; x <= 2; x++) {
            sum += tex.sample(smp, in.uv + float2(x, y) * px * k);
        }
    }
    float vig = 1.0 - 0.6 * length(in.uv - 0.5);
    return float4(sum.rgb / 25.0 * vig, 1);
}

// compute: c = a * b + a, checked on the CPU
kernel void madd(const device float *a [[buffer(0)]], const device float *b [[buffer(1)]], device float *c [[buffer(2)]],
                 uint i [[thread_position_in_grid]])
{
    c[i] = a[i] * b[i] + a[i];
}

// compute into a texture: the Mandelbrot set, then shown by the textured quad's sampler
kernel void mandel(texture2d<float, access::write> out [[texture(0)]], constant Uniforms &u [[buffer(1)]],
                   uint2 gid [[thread_position_in_grid]])
{
    if (gid.x >= out.get_width() || gid.y >= out.get_height()) {
        return;
    }
    float zoom = 1.5 * exp(-0.15 * fmod(u.time, 20.0));
    float2 c = float2(-0.743643, 0.131825) + (float2(gid) / float2(out.get_width(), out.get_height()) - 0.5) * zoom * 2.0;
    float2 z = 0;
    int n = 0;
    for (; n < 128 && dot(z, z) < 4.0; n++) {
        z = float2(z.x * z.x - z.y * z.y, 2.0 * z.x * z.y) + c;
    }
    float t = float(n) / 128.0;
    out.write(n == 128 ? float4(0, 0, 0, 1) : float4(0.5 + 0.5 * cos(6.28318 * (t + float3(0.0, 0.33, 0.67))), 1), gid);
}

// a texture shown as it is (the Mandelbrot compute scene)
fragment float4 tex_fragment(VOut in [[stage_in]], texture2d<float> tex [[texture(0)]], sampler smp [[sampler(0)]])
{
    return tex.sample(smp, in.uv);
}
