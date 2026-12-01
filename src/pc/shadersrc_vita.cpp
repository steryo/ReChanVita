// Cg versions of every program in shadersrc.cpp, for the vitaGL backend
// (pddi/vita/vitaglrender.cpp). Vita only: the PC premake build globs src/pc.
//
// Each program mirrors its GLSL twin line for line where it can. Where Cg on
// sceGxm forces a difference, the comment at that spot says why. Shared rules:
//
//  - Matrices: pddi uploads GL column-major arrays untransposed and Cg reads
//    them row-major, so the GLSL `M * v` is written `mul(v, M)` here.
//  - Scalars that GLSL declares int are float here. The backend only writes
//    them with glUniform1f (vitaGL's int path for non-samplers is unverified).
//  - Varyings use TEXCOORDn, never COLOR: sceGxm may carry COLOR at reduced
//    precision and clamped to [0,1], and the mesh vertex colour can exceed 1.
//  - Precision is fp32 (float) throughout, not half. The mesh shader is the
//    only one with enough per-pixel work to matter, and its VRAM decode needs
//    exact integers up to 65535; fp16 is exact only up to 2048. The 2D/menu
//    shaders are a handful of ops per pixel, so half there would not show up
//    in the frame time. If the GPU profile says otherwise, revisit with numbers.
//  - GLSL mod() floors; Cg fmod() truncates toward zero. gmod() below is the
//    GLSL definition and is used wherever the GLSL used mod().
#if defined(RC_PLATFORM_VITA)

#include "pc/shadersrc.h"
#include "pddi/pddishadersrc.h"

#include <cstring>
#include <string>

static const char* kGmod = R"CG(
float  gmod(float x, float y)   { return x - y * floor(x / y); }
float2 gmod(float2 x, float2 y) { return x - y * floor(x / y); }
)CG";

// ---- 2D -----------------------------------------------------------------

static const char* kSimpleVert = R"CG(
void main(float2 aPos, float2 aUV,
          uniform float4x4 uProj,
          out float4 vPosition : POSITION,
          out float2 vUV : TEXCOORD0)
{
    vUV = aUV;
    vPosition = mul(float4(aPos, 0.0, 1.0), uProj);
}
)CG";

static const char* kSimpleFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uTint) : COLOR
{
    return tex2D(uTex, vUV) * uTint;
}
)CG";

static const char* kTiltVert = R"CG(
void main(float2 aPos, float2 aUV,
          uniform float4x4 uProj,
          uniform float4 uTiltRect,     // xy = center, zw = half width/height
          uniform float4 uTiltAngles,   // x pitch, y yaw, z roll (rad), w focal distance
          out float4 vPosition : POSITION,
          out float2 vUV : TEXCOORD0)
{
    vUV = aUV;
    float2 local = (aUV - 0.5) * 2.0 * uTiltRect.zw;
    float3 p = float3(local, 0.0);

    float cx = cos(uTiltAngles.x), sx = sin(uTiltAngles.x);
    p = float3(p.x, p.y * cx - p.z * sx, p.y * sx + p.z * cx);
    float cy = cos(uTiltAngles.y), sy = sin(uTiltAngles.y);
    p = float3(p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy);
    float cz = cos(uTiltAngles.z), sz = sin(uTiltAngles.z);
    p = float3(p.x * cz - p.y * sz, p.x * sz + p.y * cz, p.z);

    float focal = max(uTiltAngles.w, 1.0);
    float perspective = focal / max(focal - p.z, 0.0001);
    float2 screenPos = uTiltRect.xy + p.xy * perspective;
    vPosition = mul(float4(screenPos, 0.0, 1.0), uProj);
}
)CG";

static const char* kDotFrag = R"CG(
float hash11(float v) { return frac(sin(v * 127.1) * 43758.5453123); }

float angularNoise(float v) {
    float cell = floor(v);
    float blend = frac(v);
    blend = blend * blend * (3.0 - 2.0 * blend);
    return lerp(hash11(cell), hash11(cell + 1.0), blend);
}

float4 main(float2 vUV : TEXCOORD0,
            uniform float4 uTint,
            uniform float uShapeSeed) : COLOR
{
    float2 centered = (vUV - 0.5) * 2.0;
    float dist = length(centered);
    float angle = atan2(centered.y, centered.x);

    float n1 = angularNoise(angle * 2.4 + uShapeSeed);
    float n2 = angularNoise(angle * 5.1 - uShapeSeed * 1.7 + 4.0);
    float wobble = (n1 * 0.6 + n2 * 0.4) - 0.5;
    float edge = 0.74 + wobble * 0.36;

    float alpha = 1.0 - smoothstep(edge - 0.18, edge, dist);
    if (alpha <= 0.0) discard;
    return float4(uTint.rgb, uTint.a * alpha);
}
)CG";

static const char* kGlowFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uGlowParams,   // x blur radius (uv), y intensity
            uniform float4 uGlowMotion,   // x ring rotation, y drift radius, z drift speed
            uniform float uTime) : COLOR
{
    float2 driftedUV = vUV + float2(cos(uTime * uGlowMotion.z), sin(uTime * uGlowMotion.z * 1.21)) * uGlowMotion.y;

    float4 center = tex2D(uTex, vUV);
    float3 color = center.rgb * center.a;
    float alpha = center.a;
    float total = 1.0;
    float rot = uTime * uGlowMotion.x;
    for (int ring = 1; ring <= 3; ++ring) {
        float radius = uGlowParams.x * ((float)ring / 3.0);
        float weight = 1.0 / (float)ring;
        for (int dir = 0; dir < 8; ++dir) {
            float angle = ((float)dir / 8.0) * 6.28318530718 + rot + (float)ring * 0.35;
            float2 offset = float2(cos(angle), sin(angle)) * radius;
            float4 tap = tex2D(uTex, driftedUV + offset);
            color += tap.rgb * tap.a * weight;
            alpha += tap.a * weight;
            total += weight;
        }
    }
    color /= total;
    alpha /= total;
    return float4(color * uGlowParams.y, alpha * uGlowParams.y);
}
)CG";

static const char* kGodraysFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uRayParams,   // xy light uv, z spread, w decay
            uniform float4 uRayMotion,   // x twist, y swirl speed, z orbit radius, w orbit speed
            uniform float uExposure,
            uniform float uTime) : COLOR
{
    float2 origin = uRayParams.xy
        + float2(cos(uTime * uRayMotion.w), sin(uTime * uRayMotion.w * 1.37)) * uRayMotion.z;

    float2 uv = vUV;
    float4 source = tex2D(uTex, uv);
    float3 color = source.rgb * source.a;
    float decay = 1.0;
    float stepFrac = uRayParams.z / 48.0;
    for (int i = 0; i < 48; ++i) {
        float2 stepv = (origin - uv) * stepFrac;
        float twist = uRayMotion.x * sin(uTime * uRayMotion.y + (float)i * 0.22);
        float ca = cos(twist);
        float sa = sin(twist);
        stepv = float2(stepv.x * ca - stepv.y * sa, stepv.x * sa + stepv.y * ca);
        uv += stepv;
        float4 tap = tex2D(uTex, uv);
        color += tap.rgb * tap.a * decay;
        decay *= uRayParams.w;
    }
    return float4(color * (uExposure / 48.0), 1.0);
}
)CG";

static const char* kMoviesharpFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uTexel,
            uniform float uSharpAmount) : COLOR
{
    float3 c = tex2D(uTex, vUV).rgb;
    float3 n = tex2D(uTex, vUV + float2(0.0, -uTexel.y)).rgb;
    float3 s = tex2D(uTex, vUV + float2(0.0,  uTexel.y)).rgb;
    float3 e = tex2D(uTex, vUV + float2( uTexel.x, 0.0)).rgb;
    float3 w = tex2D(uTex, vUV + float2(-uTexel.x, 0.0)).rgb;
    float3 blur = (n + s + e + w) * 0.25;
    float3 sharp = c + (c - blur) * uSharpAmount;
    return float4(saturate(sharp), 1.0);
}
)CG";

static const char* kMoviedenoiseFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uTexel,
            uniform float uSharpAmount) : COLOR
{
    float3 c = tex2D(uTex, vUV).rgb;
    float sigma = lerp(0.02, 0.18, saturate(uSharpAmount));
    float invSigma2 = 1.0 / (sigma * sigma);

    float3 result = c;
    float totalW = 1.0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            // An if-block instead of the GLSL `continue`: same result, and no
            // reliance on Cg's continue support inside an unrolled loop.
            if (dx != 0 || dy != 0) {
                float2 off = float2((float)dx, (float)dy) * uTexel.xy;
                float3 s = tex2D(uTex, vUV + off).rgb;
                float3 diff = c - s;
                float w = exp(-dot(diff, diff) * invSigma2);
                if (dx != 0 && dy != 0) w *= 0.707;
                result += s * w;
                totalW += w;
            }
        }
    }
    return float4(result / totalW, 1.0);
}
)CG";

static const char* kMovieupscaleFrag = R"CG(
float4 CubicWeights(float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    return float4(-0.5 * t3 + t2 - 0.5 * t,
                   1.5 * t3 - 2.5 * t2 + 1.0,
                  -1.5 * t3 + 2.0 * t2 + 0.5 * t,
                   0.5 * t3 - 0.5 * t2);
}

float3 Row(sampler2D tex, float2 base, float dy, float4 wx, float2 texel) {
    return tex2D(tex, base + float2(-1.0, dy) * texel).rgb * wx.x
         + tex2D(tex, base + float2( 0.0, dy) * texel).rgb * wx.y
         + tex2D(tex, base + float2( 1.0, dy) * texel).rgb * wx.z
         + tex2D(tex, base + float2( 2.0, dy) * texel).rgb * wx.w;
}

float4 main(float2 vUV : TEXCOORD0,
            uniform sampler2D uTex,
            uniform float4 uTexel) : COLOR
{
    // The GLSL loops index a vec4 with the loop counter; written out here so
    // the Cg compiler never has to resolve a dynamic vector index.
    float2 pos = vUV / uTexel.xy - 0.5;
    float2 f = frac(pos);
    float2 base = (floor(pos) + 0.5) * uTexel.xy;
    float4 wx = CubicWeights(f.x);
    float4 wy = CubicWeights(f.y);

    float3 color = Row(uTex, base, -1.0, wx, uTexel.xy) * wy.x
                 + Row(uTex, base,  0.0, wx, uTexel.xy) * wy.y
                 + Row(uTex, base,  1.0, wx, uTexel.xy) * wy.z
                 + Row(uTex, base,  2.0, wx, uTexel.xy) * wy.w;
    return float4(saturate(color), 1.0);
}
)CG";

static const char* kGouraudVert = R"CG(
void main(float2 aPos, float4 aColor,
          uniform float4x4 uProj,
          out float4 vPosition : POSITION,
          out float4 vColor : TEXCOORD0)
{
    vColor = aColor;
    vPosition = mul(float4(aPos, 0.0, 1.0), uProj);
}
)CG";

static const char* kGouraudFrag = R"CG(
float4 main(float4 vColor : TEXCOORD0) : COLOR
{
    return vColor;
}
)CG";

static const char* kBatchVert = R"CG(
void main(float2 aPos, float2 aUV, float4 aColor,
          uniform float4x4 uProj,
          out float4 vPosition : POSITION,
          out float2 vUV : TEXCOORD0,
          out float4 vColor : TEXCOORD1)
{
    vUV = aUV;
    vColor = aColor;
    vPosition = mul(float4(aPos, 0.0, 1.0), uProj);
}
)CG";

static const char* kBatchFrag = R"CG(
float4 main(float2 vUV : TEXCOORD0,
            float4 vColor : TEXCOORD1,
            uniform sampler2D uTex) : COLOR
{
    return tex2D(uTex, vUV) * vColor;
}
)CG";

// ---- 3D -----------------------------------------------------------------

static const char* kMeshVert = R"CG(
void main(float3 aPos, float3 aColor, float2 aUV, float2 aTexInfo,
          uniform float4x4 uMVP,
          out float4 vPosition : POSITION,
          out float3 vColor : TEXCOORD0,
          out float2 vUV : TEXCOORD1,
          out float3 vTexInfo : TEXCOORD2)
{
    vColor = aColor;
    vUV = aUV;
    // tpage, CLUT column (cba % 64), CLUT row (cba / 64), split per vertex so
    // every interpolated value stays below 512. Interpolating the whole CBA
    // (up to 32767) let the GPU's interpolation error push some pixels past
    // the +-0.5 rounding window: wrong CLUT entry, black speckles on hardware.
    float tpage = floor(aTexInfo.x + 0.5);
    float cba = floor(aTexInfo.y + 0.5);
    float clutRow = floor(cba / 64.0);
    vTexInfo = float3(tpage, cba - clutRow * 64.0, clutRow);
    vPosition = mul(float4(aPos, 1.0), uMVP);
}
)CG";

// The GLES float decode (VRAM_FLOAT path of kVramDecode), in Cg. Every value
// is a small exact integer held in fp32, so the result matches the integer
// decode bit for bit. Two dependent texture reads per 4/8bpp pixel (index
// word, then CLUT entry): this is the shader to watch in the GPU profile.
static const char* kMeshFrag = R"CG(
// 16-bit VRAM word at (x, y), wrapping like PSX VRAM (10 bits of X, 9 of Y).
// tex2D at the texel centre with NEAREST filtering: same result as texelFetch,
// and every coordinate here is exact in fp32 (power-of-two divisors).
float VramWord(sampler2D vram, float x, float y) {
    float2 t = float2(gmod(x, 1024.0), gmod(y, 512.0)) + 0.5;
    float2 rg = tex2D(vram, t * float2(1.0 / 1024.0, 1.0 / 512.0)).xy;
    return floor(rg.x * 255.0 + 0.5) + floor(rg.y * 255.0 + 0.5) * 256.0;
}

float VramTexel(sampler2D vram, float tpageF, float cbaF, float2 uv, out float zeroTexel) {
    float tx    = gmod(tpageF, 16.0);
    float ty    = gmod(floor(tpageF / 16.0), 2.0);
    float depth = gmod(floor(tpageF / 128.0), 4.0);

    float pageX = tx * 64.0;
    float pageY = ty * 256.0;
    float clutX = gmod(cbaF, 64.0) * 16.0;
    float clutY = gmod(floor(cbaF / 64.0), 512.0);

    // + 1/64: same edge bias as the texture cache (vitatexcache.cpp, MapVertices):
    // keeps floor() from reading texel x0-1 along constant-UV triangle edges.
    float2 texel = floor(gmod(uv + (256.0 + 1.0 / 64.0), float2(256.0, 256.0)));
    float px = texel.x;
    float py = texel.y;

    zeroTexel = 0.0;
    if (depth < 0.5) {
        float word = VramWord(vram, pageX + floor(px * 0.25), pageY + py);
        float lane = gmod(px, 4.0);
        float scale = (lane < 0.5) ? 1.0 : ((lane < 1.5) ? 16.0 : ((lane < 2.5) ? 256.0 : 4096.0));
        float palIdx = gmod(floor(word / scale), 16.0);
        zeroTexel = (palIdx < 0.5) ? 1.0 : 0.0;
        return VramWord(vram, clutX + palIdx, clutY);
    }
    if (depth < 1.5) {
        float word = VramWord(vram, pageX + floor(px * 0.5), pageY + py);
        float palIdx = (gmod(px, 2.0) < 0.5) ? gmod(word, 256.0) : floor(word / 256.0);
        zeroTexel = (palIdx < 0.5) ? 1.0 : 0.0;
        return VramWord(vram, clutX + palIdx, clutY);
    }
    float word = VramWord(vram, pageX + px, pageY + py);
    zeroTexel = (word < 0.5) ? 1.0 : 0.0;
    return word;
}

float3 VramColour(float clutWord) {
    return float3(gmod(clutWord, 32.0),
                  gmod(floor(clutWord / 32.0), 32.0),
                  gmod(floor(clutWord / 1024.0), 32.0)) / 31.0;
}

// 0x7C1F with the semi-transparency bit ignored.
float VramIsMagenta(float clutWord) {
    return (abs(gmod(clutWord, 32768.0) - 31775.0) < 0.5) ? 1.0 : 0.0;
}

float4 main(float3 vColor : TEXCOORD0,
            float2 vUV : TEXCOORD1,
            float3 vTexInfo : TEXCOORD2,
            uniform sampler2D uVRAM,
            uniform float uHasVRAM,
            uniform float uAlphaScale,
            uniform float uUseZeroTexelKey,
            uniform float uTexInfoOverrideEnabled,
            uniform float2 uTexInfoOverride,
            uniform float uDebugMode) : COLOR
{
    // GLSL has this varying `flat`; Cg on sceGxm has no flat qualifier, so it
    // is interpolated. All three vertices of a PSX primitive carry the same
    // tpage/cba, so interpolation only adds float noise, and rounding removes
    // it as long as the noise stays under 0.5. The noise grows with the value,
    // which is why the vertex shader splits CBA into column/row (< 512 each):
    // with the whole CBA here, hardware showed speckles of wrong CLUT entries.
    float tpageF = floor(vTexInfo.x + 0.5);
    float cbaF = floor(vTexInfo.z + 0.5) * 64.0 + floor(vTexInfo.y + 0.5);
    if (uTexInfoOverrideEnabled != 0.0) {
        tpageF = uTexInfoOverride.x;
        cbaF = uTexInfoOverride.y;
    }

    // Untextured geometry (tpage < 0): flat per-vertex colour.
    if (uHasVRAM == 0.0 || tpageF < 0.0) {
        if (uDebugMode == 1.0) return float4(0.5, 0.5, 0.5, 1.0);
        return float4(vColor, uAlphaScale);
    }

    float zeroTexel;
    float clutWord = VramTexel(uVRAM, tpageF, cbaF, vUV, zeroTexel);

    // World/block content uses magenta keying, blended effects zero-texel keying.
    float keyed = (uUseZeroTexelKey != 0.0) ? zeroTexel : VramIsMagenta(clutWord);

    // Test-build views (L+R+Select on the console): 1 = dbg_bpp tints by decode
    // path (4bpp red, 8bpp green, 16bpp blue), 2 = dbg_keyed paints discarded
    // texels solid magenta instead of dropping them.
    if (uDebugMode == 1.0) {
        float depth = gmod(floor(tpageF / 128.0), 4.0);
        float3 tint = (depth < 0.5) ? float3(1.0, 0.2, 0.2)
                    : ((depth < 1.5) ? float3(0.2, 1.0, 0.2) : float3(0.2, 0.4, 1.0));
        return float4(tint * (0.35 + 0.65 * VramColour(clutWord)), 1.0);
    }
    if (keyed != 0.0) {
        if (uDebugMode == 2.0) return float4(1.0, 0.0, 1.0, 1.0);
        discard;
    }

    return float4(VramColour(clutWord) * vColor, uAlphaScale);
}
)CG";

// Test view "notex" (L+R+Select on the console): the mesh vertex shader with a
// fragment shader that only returns the vertex colour. No VRAM reads and no
// discard, so the FPS difference against "mesh" is the decode shader's cost.
// A separate program rather than a uniform branch inside kMeshFrag: the
// compiler may flatten that branch, and the discard alone keeps the GPU's
// hidden-surface removal from culling early.
static const char* kMeshFlatFrag = R"CG(
float4 main(float3 vColor : TEXCOORD0,
            uniform float uAlphaScale) : COLOR
{
    return float4(vColor, uAlphaScale);
}
)CG";

// Texture-cache mesh program (vendor/libp3d/pddi/vita/vitatexcache.h). The CPU
// decodes PSX pages into an RGBA8 atlas and rewrites mesh UVs to it, so this
// is one texture read straight from a varying: no page/CLUT address maths and
// no dependent reads. Untextured vertices point at a white texel.
static const char* kMeshCacheVert = R"CG(
void main(float3 aPos, float3 aColor, float2 aUV,
          uniform float4x4 uMVP,
          out float4 vPosition : POSITION,
          out float3 vColor : TEXCOORD0,
          out float2 vUV : TEXCOORD1)
{
    vColor = aColor;
    vUV = aUV;
    vPosition = mul(float4(aPos, 1.0), uMVP);
}
)CG";

// Atlas alpha carries the two key flags: 1.0 none, 0.75 magenta (world/block
// keying), 0.5 palette index 0 (blended-effect keying), 0.25 both.
static const char* kMeshCacheFrag = R"CG(
float4 main(float3 vColor : TEXCOORD0,
            float2 vUV : TEXCOORD1,
            uniform sampler2D uAtlas,
            uniform float uAlphaScale,
            uniform float uUseZeroTexelKey) : COLOR
{
    float4 t = tex2D(uAtlas, vUV);
    float zeroTexel = (t.a < 0.625) ? 1.0 : 0.0;
    float magenta = (t.a < 0.375 || (t.a > 0.625 && t.a < 0.875)) ? 1.0 : 0.0;
    float keyed = (uUseZeroTexelKey != 0.0) ? zeroTexel : magenta;
    if (keyed != 0.0) discard;
    return float4(t.rgb * vColor, uAlphaScale);
}
)CG";

struct CgProgram {
    const char* name;
    const char* vertex;
    const char* fragment;
};

// No shadow_depth: cascade shadows are off on Vita and the backend never asks.
static const CgProgram kCgPrograms[] = {
    { "simple",       kSimpleVert,  kSimpleFrag },
    { "tilt",         kTiltVert,    kSimpleFrag },
    { "dot",          kSimpleVert,  kDotFrag },
    { "glow",         kSimpleVert,  kGlowFrag },
    { "godrays",      kSimpleVert,  kGodraysFrag },
    { "moviesharp",   kSimpleVert,  kMoviesharpFrag },
    { "moviedenoise", kSimpleVert,  kMoviedenoiseFrag },
    { "movieupscale", kSimpleVert,  kMovieupscaleFrag },
    { "gouraud",      kGouraudVert, kGouraudFrag },
    { "batch",        kBatchVert,   kBatchFrag },
    { "mesh",         kMeshVert,    kMeshFrag },
    { "meshflat",     kMeshVert,    kMeshFlatFrag },
    { "meshcache",    kMeshCacheVert, kMeshCacheFrag },
};

const char* RechanGetCgShaderSource(const char* programName, pddiShaderStage stage) {
    if (!programName) return nullptr;
    for (const CgProgram& p : kCgPrograms) {
        if (std::strcmp(p.name, programName) != 0) continue;
        if (stage == PDDI_SHADER_STAGE_VERTEX) return p.vertex;
        // gmod() goes in front of every fragment body. Built once per program
        // and kept, so the pointer stays valid while the backend compiles.
        static std::string composed[sizeof(kCgPrograms) / sizeof(kCgPrograms[0])];
        std::string& s = composed[&p - kCgPrograms];
        if (s.empty()) s = std::string(kGmod) + p.fragment;
        return s.c_str();
    }
    return nullptr;
}

#endif // RC_PLATFORM_VITA
