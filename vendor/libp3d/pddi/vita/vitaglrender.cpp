// Vita only. The PC premake build globs every .cpp under libp3d.
#if defined(RC_PLATFORM_VITA)

#include "pddi/vita/vitaglrender.h"
#include "pddi/vita/vitagamepad.h"
#include "pddi/vita/vitaperf.h"

#include <vitaGL.h>
#include <psp2/display.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/dirent.h>
#include <cerrno>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Init and error lines go to ux0:data/rechan/pddi_vita.log (the working
// directory). libp3d cannot reach the game's Log, and these lines matter most
// exactly when the game never gets far enough to open its own.
__attribute__((format(printf, 1, 2)))
static void LogVita(const char* fmt, ...) {
    FILE* f = std::fopen("pddi_vita.log", "a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fclose(f);
}

// Draw calls issued this second; read and reset by the frame report in SwapBuffers.
static unsigned int g_drawCalls = 0;

// PSX texture cache for meshes (vitatexcache.h). One per process: there is one
// vitaContext, and the VRAM texture calls arrive through it.
static VitaTexCache g_texCache;

// Main-thread CPU split (vitaperf.h), summed over the [perf] window.
struct MainSplit {
    SceUInt64 logicUs = 0, drawUs = 0, uvMapUs = 0, uploadUs = 0;
    unsigned int logicSteps = 0, uvSkips = 0;
    SceUInt64 drawBegin = 0;
    SceUInt64 zoneUs[kVitaZoneCount] = {};
};
static MainSplit g_split;

unsigned long long VitaPerfNowUs() { return sceKernelGetProcessTimeWide(); }
void VitaPerfLogic(unsigned long long us, int steps) {
    g_split.logicUs += us;
    g_split.logicSteps += (unsigned int)steps;
}
void VitaPerfDrawBegin() { g_split.drawBegin = sceKernelGetProcessTimeWide(); }
void VitaPerfZoneAdd(int zone, unsigned long long us) {
    if (zone >= 0 && zone < kVitaZoneCount) g_split.zoneUs[zone] += us;
}
static VitaGeomCounters g_geom;
VitaGeomCounters& VitaGeom() { return g_geom; }
static bool s_dumpRequested = false;
static vitaDisplay* s_dumpDisplay = nullptr;   // set by SwapBuffers, for the screen dump

// vitaGL uniform locations are pointer-derived, so a valid one can be negative.
static inline bool HasLoc(int loc) { return loc != -1; }

// ---- shader building --------------------------------------------------------

// Prepended to every Cg body (contract: pddi/pddishadersrc.h). Cg has no
// version line or precision statements; NOPERSP/HIGHP stay empty and none of
// the optional HAS_* features are defined.
static const char* kVitaPreamble =
    "#define NOPERSP\n"
    "#define HIGHP\n"
    "#define VITA_CG 1\n";

static unsigned int CompileVitaShader(GLenum type, const char* src, const char* programName, const char* stageName) {
    if (!src) {
        LogVita("[gpu][GPU-bound] no Cg source: program=%s stage=%s", programName, stageName);
        return 0;
    }
    // One string, not two: the preamble is joined here rather than relying on
    // vitaGL concatenating a multi-string glShaderSource.
    std::string full = std::string(kVitaPreamble) + src;
    const GLchar* text = full.c_str();
    const GLint length = (GLint)full.size();

    unsigned int shader = glCreateShader(type);
    glShaderSource(shader, 1, &text, &length);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        LogVita("[gpu][GPU-bound] Cg compile FAILED: program=%s stage=%s\n%s", programName, stageName, log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// Attribute locations per program. Fixed by name because sceGxm drops unused
// inputs and vitaGL's default binding is declaration order, so relying on the
// default would shift indices whenever the compiler eliminates one.
struct AttribBinding { const char* name; int location; };

static void BindAttributes(unsigned int program, const char* programName) {
    static const AttribBinding kMesh[]    = { { "aPos", 0 }, { "aColor", 1 }, { "aUV", 2 }, { "aTexInfo", 3 }, { nullptr, 0 } };
    static const AttribBinding kBatch[]   = { { "aPos", 0 }, { "aUV", 1 }, { "aColor", 2 }, { nullptr, 0 } };
    static const AttribBinding kGouraud[] = { { "aPos", 0 }, { "aColor", 1 }, { nullptr, 0 } };
    static const AttribBinding kMeshCache[] = { { "aPos", 0 }, { "aColor", 1 }, { "aUV", 2 }, { nullptr, 0 } };
    static const AttribBinding kQuad[]    = { { "aPos", 0 }, { "aUV", 1 }, { nullptr, 0 } };

    const AttribBinding* table = kQuad;
    if (std::strcmp(programName, "mesh") == 0 || std::strcmp(programName, "meshflat") == 0) table = kMesh;
    else if (std::strcmp(programName, "batch") == 0) table = kBatch;
    else if (std::strcmp(programName, "gouraud") == 0) table = kGouraud;
    else if (std::strcmp(programName, "meshcache") == 0) table = kMeshCache;

    for (; table->name; ++table) {
        glBindAttribLocation(program, table->location, table->name);
    }
}

// ---- test-build view ---------------------------------------------------------
// Cycled on the console with Select while L and R are held (vitagamepad.cpp).
// Round 2 used empty flag files in ux0:data/rechan; none was ever found on the
// tester's console, so the A/B and debug views silently never ran.
//   cache     : texture cache (vitatexcache.h), the default since round 4
//   normal    : the per-pixel VRAM decode shader ("mesh")
//   notex     : meshes drawn by "meshflat" (vertex colour, no VRAM decode, no
//               discard). FPS against normal = the decode shader's GPU cost.
//   dbg_bpp   : mesh texels tinted by decode path (4bpp red, 8bpp green, 16bpp blue)
//   dbg_keyed : texels the shader would discard drawn solid magenta
static int s_testMode = 0;
enum { kViewCache = 0, kViewNormal, kViewNoTex, kViewDbgBpp, kViewDbgKeyed, kViewCount };
static const char* const kTestModeNames[kViewCount] = { "cache", "normal", "notex", "dbg_bpp", "dbg_keyed" };

void VitaCycleTestMode() {
    s_dumpRequested = true;   // dumped at the next SwapBuffers, in the new view
    s_testMode = (s_testMode + 1) % kViewCount;
    LogVita("[test] view -> %s (L+R+Select cycles cache, normal, notex, dbg_bpp, dbg_keyed)",
            kTestModeNames[s_testMode]);
}

// ---- compiled-program cache --------------------------------------------------
// SceShaccCg compiles on the main thread: ~9 s in total on hardware (glow alone
// ~3.8 s), paid the first time each program is used, which froze the title
// screen and menus. vitaGL can dump a linked program (both GXP binaries plus the
// attribute bindings) with glGetProgramBinary and restore it with
// glProgramBinary, so each program is compiled once and loaded afterwards.
// Key: FNV-1a of preamble + both sources, so any shader edit misses the cache.
static const char* kShaderCacheDir = "ux0:data/rechan/shadercache";

static unsigned long long Fnv1a64(const char* s, unsigned long long h) {
    for (; s && *s; ++s) { h ^= (unsigned char)*s; h *= 1099511628211ull; }
    return h;
}

static std::string ShaderCachePath(const char* programName, const char* vsSrc, const char* fsSrc) {
    unsigned long long h = 14695981039346656037ull;
    h = Fnv1a64(kVitaPreamble, h);
    h = Fnv1a64(vsSrc, h);
    h = Fnv1a64("\x01", h);
    h = Fnv1a64(fsSrc, h);
    char path[160];
    std::snprintf(path, sizeof(path), "%s/%s_%016llx.bin", kShaderCacheDir, programName, h);
    return path;
}

static unsigned int LoadCachedProgram(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> data(size > 0 ? (size_t)size : 0);
    const bool readOk = size > 0 && std::fread(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    if (!readOk) return 0;

    unsigned int program = glCreateProgram();
    glProgramBinary(program, 0, data.data(), (GLsizei)data.size());
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        LogVita("[gpu] shader cache entry rejected by glProgramBinary (%ld bytes): %s", size, path.c_str());
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static void StoreCachedProgram(unsigned int program, const std::string& path) {
    GLint length = 0;
    glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
    if (length <= 0) {
        LogVita("[gpu] shader cache: GL_PROGRAM_BINARY_LENGTH=%d, not stored: %s", (int)length, path.c_str());
        return;
    }
    std::vector<unsigned char> data((size_t)length);
    GLsizei written = 0;
    GLenum format = 0;
    glGetProgramBinary(program, length, &written, &format, data.data());
    if (written <= 0 || written > length) {
        LogVita("[gpu] shader cache: glGetProgramBinary wrote %d of %d bytes, not stored", (int)written, (int)length);
        return;
    }
    const int mk = sceIoMkdir(kShaderCacheDir, 0777);   // 0x80010011 = already exists
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        LogVita("[gpu] shader cache: cannot create %s (errno %d, mkdir 0x%08X)", tmp.c_str(), errno, (unsigned)mk);
        return;
    }
    const bool ok = std::fwrite(data.data(), 1, (size_t)written, f) == (size_t)written;
    const bool closed = std::fclose(f) == 0;
    // Write-then-rename: a crash mid-write never leaves a truncated cache file.
    if (ok && closed) {
        sceIoRemove(path.c_str());
        const int rn = sceIoRename(tmp.c_str(), path.c_str());
        if (rn < 0) LogVita("[gpu] shader cache: rename failed 0x%08X: %s", (unsigned)rn, path.c_str());
        else LogVita("[gpu] shader cache: stored %d bytes: %s", (int)written, path.c_str());
    } else {
        LogVita("[gpu] shader cache: write failed (errno %d): %s", errno, tmp.c_str());
        sceIoRemove(tmp.c_str());
    }
}

static unsigned int LinkVitaProgram(const char* programName) {
    if (!pddiShaderSource) {
        LogVita("[gpu][GPU-bound] no shader source provider installed (program=%s)", programName);
        return 0;
    }

    const unsigned int t0 = sceKernelGetProcessTimeLow();
    const char* vsSrc = pddiShaderSource(programName, PDDI_SHADER_STAGE_VERTEX);
    const char* fsSrc = pddiShaderSource(programName, PDDI_SHADER_STAGE_FRAGMENT);
    const std::string cachePath = (vsSrc && fsSrc) ? ShaderCachePath(programName, vsSrc, fsSrc) : std::string();
    if (!cachePath.empty()) {
        if (unsigned int cached = LoadCachedProgram(cachePath)) {
            LogVita("[gpu] program %-12s loaded from cache in %.1f ms", programName,
                    (sceKernelGetProcessTimeLow() - t0) / 1000.0);
            return cached;
        }
    }
    // GL_CG_*_SHADER_EXT, not GL_VERTEX_SHADER/GL_FRAGMENT_SHADER: vitaGL's
    // glCreateShader marks every plain GL type as GLSL (custom_shaders.c sets
    // is_glsl for the default case), runs our Cg through its GLSL translator and,
    // in postponed mode, compiles only inside glLinkProgram. On hardware that
    // crashed in SceGxm under glLinkProgram("gouraud") (psp2core, 2026-11-28);
    // in Vita3K it linked but every uniform lookup returned -1.
    unsigned int vs = CompileVitaShader(GL_CG_VERTEX_SHADER_EXT, vsSrc, programName, "vertex");
    unsigned int fs = CompileVitaShader(GL_CG_FRAGMENT_SHADER_EXT, fsSrc, programName, "fragment");
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }

    unsigned int program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    BindAttributes(program, programName);
    glLinkProgram(program);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        LogVita("[gpu][GPU-bound] link FAILED: program=%s\n%s", programName, log);
        glDeleteProgram(program);
        program = 0;
    }
    // Dump before the shaders are released (the program still references them).
    if (program && !cachePath.empty()) StoreCachedProgram(program, cachePath);
    glDeleteShader(vs);
    glDeleteShader(fs);

    // Runtime compilation runs on the main thread (core 0) during boot.
    LogVita("[gpu][CPU-bound] program %-12s %s in %.1f ms (SceShaccCg runtime compile, core 0)",
            programName, program ? "built" : "FAILED",
            (sceKernelGetProcessTimeLow() - t0) / 1000.0);
    return program;
}

// ---- textures ---------------------------------------------------------------

static void ApplyTextureFilterMode(unsigned int handle, pddiFilterMode mode) {
    if (!handle) return;
    const GLint filter = (mode == PDDI_FILTER_BILINEAR || mode == PDDI_FILTER_TRILINEAR) ? GL_LINEAR : GL_NEAREST;
    glBindTexture(GL_TEXTURE_2D, handle);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static pddiTexture* s_defaultWhiteTexture = nullptr;
static s32 s_defaultWhiteTextureUsers = 0;

static pddiTexture* GetDefaultWhiteTexture() {
    if (!s_defaultWhiteTexture) {
        vitaTexture* tex = new vitaTexture();
        const u8 whitePixel[4] = { 255, 255, 255, 255 };
        tex->SetData(1, 1, 32, 8, whitePixel);
        s_defaultWhiteTexture = tex;
    }
    return s_defaultWhiteTexture;
}

vitaTexture::~vitaTexture() {
    if (handle) glDeleteTextures(1, &handle);
}

void vitaTexture::SetData(int w, int h, int b, int a, const void* rgba) {
    // Same size: update in place. Recreating meant a CDRAM free + alloc (and
    // vitaGL garbage-collector work) on every call; the movie player calls this
    // 15 times a second.
    if (handle && w == width && h == height && rgba) {
        bpp = b;
        alphaDepth = a;
        glBindTexture(GL_TEXTURE_2D, handle);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glBindTexture(GL_TEXTURE_2D, 0);
        return;
    }

    width = w;
    height = h;
    bpp = b;
    alphaDepth = a;

    if (handle) glDeleteTextures(1, &handle);
    glGenTextures(1, &handle);
    glBindTexture(GL_TEXTURE_2D, handle);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    ApplyTextureFilterMode(handle, filterMode);
}

void vitaTexture::SetFilterMode(pddiFilterMode mode) {
    filterMode = mode;
    ApplyTextureFilterMode(handle, filterMode);
}

void vitaTexture::Bind(int unit) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, handle);
}

bool vitaTexture::SetColourTargetStorage(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    width = w;
    height = h;
    // RGBA8 even when RGBA16F is asked for: the only colour targets are the
    // title screen's glow buffers, and half-float doubles their bandwidth.
    bpp = 32;
    alphaDepth = 8;
    if (handle) glDeleteTextures(1, &handle);
    glGenTextures(1, &handle);
    glBindTexture(GL_TEXTURE_2D, handle);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    filterMode = PDDI_FILTER_BILINEAR;
    ApplyTextureFilterMode(handle, filterMode);
    return handle != 0;
}

// ---- shaders (pddiBaseShader) -----------------------------------------------

vitaShader::vitaShader(const char* shaderType) : type(shaderType ? shaderType : "simple") {
    program = LinkVitaProgram(type.c_str());
}

vitaShader::~vitaShader() {
    if (program) glDeleteProgram(program);
}

void vitaShader::SetTexture(u32 param, pddiTexture* t) {
    texSlots[param < (u32)kMaxTextureSlots ? param : 0] = t;
}

// The Cg sources declare every scalar uniform as float, because vitaGL's
// glUniform1i path for non-sampler uniforms is unverified. Ints become floats.
void vitaShader::SetInt(const char* param, int value) {
    if (param) floatParams[param] = (float)value;
}

void vitaShader::SetFloat(const char* param, float value) {
    if (param) floatParams[param] = value;
}

void vitaShader::SetVector(const char* param, float x, float y, float z, float w) {
    if (param) vectorParams[param] = { x, y, z, w };
}

void vitaShader::SetMatrix(const char* param, const float* m) {
    if (!param || !m) return;
    std::memcpy(matrixParams[param].data(), m, sizeof(float) * 16);
}

int vitaShader::FindUniform(const std::string& name) {
    const auto it = uniformLocations.find(name);
    if (it != uniformLocations.end()) return it->second;
    const int location = glGetUniformLocation(program, name.c_str());
    uniformLocations.emplace(name, location);
    return location;
}

void vitaShader::PreRender() {
    glUseProgram(program);

    pddiTexture* slot0 = texSlots[0] ? texSlots[0] : GetDefaultWhiteTexture();
    slot0->Bind(0);
    const int baseSampler = FindUniform("uTex");
    if (HasLoc(baseSampler)) glUniform1i(baseSampler, 0);

    for (s32 slot = 1; slot < kMaxTextureSlots; slot++) {
        if (!texSlots[slot]) continue;
        texSlots[slot]->Bind(slot);
        char name[16];
        std::snprintf(name, sizeof(name), "uTex%d", (int)slot);
        const int loc = FindUniform(name);
        if (HasLoc(loc)) glUniform1i(loc, slot);
    }

    const int tint = FindUniform("uTint");
    if (HasLoc(tint)) {
        glUniform4f(tint, diffuse.r / 255.0f, diffuse.g / 255.0f, diffuse.b / 255.0f, diffuse.a / 255.0f);
    }
    for (const auto& [name, value] : floatParams) {
        const int loc = FindUniform(name);
        if (HasLoc(loc)) glUniform1f(loc, value);
    }
    for (const auto& [name, value] : vectorParams) {
        const int loc = FindUniform(name);
        if (HasLoc(loc)) glUniform4fv(loc, 1, value.data());
    }
    for (const auto& [name, value] : matrixParams) {
        const int loc = FindUniform(name);
        if (HasLoc(loc)) glUniformMatrix4fv(loc, 1, GL_FALSE, value.data());
    }
}

void vitaShader::PostRender() {
    glUseProgram(0);
}

// ---- prim buffers -----------------------------------------------------------

// Same recycling as the GLES backend: effects and trails create and release a
// pddiPrimBuffer per primitive, hundreds per frame. vitaGL's buffer writes are
// copy-on-write for storage the GPU used within the last frames, so reusing a
// pooled buffer never races the GPU.
struct vitaPrimBufferPoolEntry {
    u32 vertexFormat;
    unsigned int vao, vbo, ebo;
    u32 vertexCapacity, indexCapacity;
};
static std::vector<vitaPrimBufferPoolEntry> s_primBufferPool;
static constexpr size_t kPoolMaxBytes = 32 * 1024;

static u32 StrideFor(u32 format) {
    u32 stride = 0;
    if (format & PDDI_V_POSITION) stride += 3 * sizeof(f32);
    if (format & PDDI_V_COLOUR)   stride += 3 * sizeof(f32);
    if (format & PDDI_V_UV)       stride += 2 * sizeof(f32);
    if (format & PDDI_V_TEXINFO)  stride += 2 * sizeof(f32);
    return stride;
}

vitaPrimBuffer::vitaPrimBuffer(const pddiPrimBufferDesc& desc)
    : primType(desc.primType), vertexFormat(desc.vertexFormat)
    , vertexCount(desc.vertexCount), indexCount(desc.indexCount)
    , stride(StrideFor(desc.vertexFormat)) {
    {
        u32 off = 0;
        if (vertexFormat & PDDI_V_POSITION) off += 3 * sizeof(f32);
        if (vertexFormat & PDDI_V_COLOUR)   off += 3 * sizeof(f32);
        uvOff = off;
        if (vertexFormat & PDDI_V_UV)       off += 2 * sizeof(f32);
        tiOff = off;
    }
    for (size_t i = 0; i < s_primBufferPool.size(); i++) {
        if (s_primBufferPool[i].vertexFormat != vertexFormat) continue;
        const vitaPrimBufferPoolEntry e = s_primBufferPool[i];
        vao = e.vao; vbo = e.vbo; ebo = e.ebo;
        vertexCapacity = e.vertexCapacity;
        indexCapacity = e.indexCapacity;
        s_primBufferPool[i] = s_primBufferPool.back();
        s_primBufferPool.pop_back();
        return;
    }

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, stride * (desc.vertexCount ? desc.vertexCount : 1), nullptr, GL_STATIC_DRAW);
    SetupVertexAttribs();
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (desc.indexCount ? desc.indexCount : 1) * sizeof(u16), nullptr, GL_STATIC_DRAW);
    vertexCapacity = desc.vertexCount;
    indexCapacity = desc.indexCount;
    glBindVertexArray(0);
}

vitaPrimBuffer::~vitaPrimBuffer() {
    if (cacheUVVBO) glDeleteBuffers(1, &cacheUVVBO);
    if (cacheVAO) glDeleteVertexArrays(1, &cacheVAO);
    if (!vao) return;
    // Pool only small buffers (effects, trails: the per-primitive churn the
    // pool exists for). Why: the block geometry cache made world blocks
    // release 100+ KiB buffers on every level change; pooled, a small effect
    // later reused one (the pool matches format, not size) and kept its
    // storage alive, so up to 256 large buffers piled up. Hardware: vitaGL RAM
    // pool 20 -> 6 MiB free over 12 levels with CDRAM at 0, then a crash; the
    // C heap stayed flat [VMEM-bound].
    const size_t bytes = (size_t)vertexCapacity * stride + (size_t)indexCapacity * sizeof(u16);
    if (bytes <= kPoolMaxBytes && s_primBufferPool.size() < 256) {
        s_primBufferPool.push_back({ vertexFormat, vao, vbo, ebo, vertexCapacity, indexCapacity });
        return;
    }
    glDeleteBuffers(1, &ebo);
    glDeleteBuffers(1, &vbo);
    glDeleteVertexArrays(1, &vao);
}

void vitaPrimBuffer::UploadVertexBytes(const void* data, u32 count) {
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    if ((vertexFormat & PDDI_V_UV) && (vertexFormat & PDDI_V_TEXINFO)) {
        const u8* bytes = static_cast<const u8*>(data);
        const size_t size = (size_t)count * stride;
        // Skinned characters re-upload every frame, but only their positions
        // and colours move; UV and texinfo are fixed. The atlas UVs depend on
        // nothing else, so keep the serial (and skip MapVertices) when those
        // two columns match the previous upload byte for byte. Hardware logs:
        // ~20-27 UV rebuilds per frame in levels.
        bool uvSame = (cpuVerts.size() == size);
        for (u32 v = 0; uvSame && v < count; v++) {
            const size_t o = (size_t)v * stride;
            uvSame = std::memcmp(cpuVerts.data() + o + uvOff, bytes + o + uvOff, 2 * sizeof(f32)) == 0 &&
                     std::memcmp(cpuVerts.data() + o + tiOff, bytes + o + tiOff, 2 * sizeof(f32)) == 0;
        }
        cpuVerts.assign(bytes, bytes + size);
        if (uvSame) ++g_split.uvSkips;
        else ++uploadSerial;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    if (count <= vertexCapacity) {
        glBufferSubData(GL_ARRAY_BUFFER, 0, stride * count, data);
    } else {
        glBufferData(GL_ARRAY_BUFFER, stride * count, data, GL_DYNAMIC_DRAW);
        vertexCapacity = count;
    }
    g_split.uploadUs += sceKernelGetProcessTimeWide() - t0;
}

bool vitaPrimBuffer::NeedsFlatFix() const {
    return primType == PDDI_PRIM_TRIANGLES && (vertexFormat & PDDI_V_TEXINFO);
}

static unsigned int s_flatFixLogs = 0;

void vitaPrimBuffer::BuildFlatRemap(const u8* verts, u32 vcount, const u16* indices, u32 icount) {
    VitaPerfScope perf(kVitaZoneFlatFix);
    remapValid = false;
    const u32 tiOff = stride - 2 * sizeof(f32);   // texinfo is the last attribute
    auto texOf = [&](u32 v, f32& t0, f32& t1) {
        std::memcpy(&t0, verts + v * stride + tiOff, sizeof(f32));
        std::memcpy(&t1, verts + v * stride + tiOff + sizeof(f32), sizeof(f32));
    };

    remapIndices.assign(indices, indices + icount);
    dupSource.clear();
    outTexInfo.assign(vcount * 2, 0.0f);
    std::vector<u8> assigned(vcount, 0);
    // (source vertex, texinfo) -> duplicate index, for vertices that need it.
    std::unordered_map<unsigned long long, u16> dupOf;
    u32 splitTris = 0;

    const u32 triCount = icount / 3;
    for (u32 t = 0; t < triCount; t++) {
        const u32 prov = indices[t * 3 + 2];
        if (prov >= vcount) return;                  // stale indices: leave it raw
        f32 p0, p1;
        texOf(prov, p0, p1);
        bool split = false;
        for (u32 k = 0; k < 3; k++) {
            const u32 v = indices[t * 3 + k];
            if (v >= vcount) return;
            if (!assigned[v]) {
                assigned[v] = 1;
                outTexInfo[v * 2] = p0;
                outTexInfo[v * 2 + 1] = p1;
                continue;
            }
            if (outTexInfo[v * 2] == p0 && outTexInfo[v * 2 + 1] == p1) continue;
            u32 b0, b1;
            std::memcpy(&b0, &p0, 4);
            std::memcpy(&b1, &p1, 4);
            const unsigned long long key = ((unsigned long long)v << 40) ^ ((unsigned long long)b0 << 20) ^ b1;
            auto it = dupOf.find(key);
            u16 idx;
            if (it != dupOf.end()) {
                idx = it->second;
            } else {
                const u32 newIndex = vcount + (u32)dupSource.size();
                if (newIndex > 0xFFFFu) return;          // u16 indices: cannot split
                idx = (u16)newIndex;
                dupSource.push_back((u16)v);
                outTexInfo.push_back(p0);
                outTexInfo.push_back(p1);
                dupOf.emplace(key, idx);
            }
            remapIndices[t * 3 + k] = idx;
            split = true;
        }
        splitTris += split ? 1u : 0u;
    }
    // Vertices no triangle uses keep their own texinfo.
    for (u32 v = 0; v < vcount; v++) {
        if (!assigned[v]) texOf(v, outTexInfo[v * 2], outTexInfo[v * 2 + 1]);
    }
    remapSourceCount = vcount;
    remapValid = true;
    if (!dupSource.empty() && s_flatFixLogs < 16) {
        ++s_flatFixLogs;
        LogVita("[gpu] flat texinfo split: %u of %u triangles mixed pages, +%u vertices (%u -> %u)%s",
                splitTris, triCount, (unsigned)dupSource.size(), vcount, vcount + (unsigned)dupSource.size(),
                s_flatFixLogs == 16 ? " (further lines suppressed)" : "");
    }
}

void vitaPrimBuffer::UploadRemapped(const u8* verts, u32 vcount) {
    VitaPerfScope perf(kVitaZoneFlatFix);
    const u32 outCount = vcount + (u32)dupSource.size();
    const u32 tiOff = stride - 2 * sizeof(f32);
    std::vector<u8>& out = remapScratch;
    out.resize((size_t)outCount * stride);
    std::memcpy(out.data(), verts, (size_t)vcount * stride);
    for (size_t i = 0; i < dupSource.size(); i++) {
        std::memcpy(out.data() + (vcount + i) * stride, verts + (size_t)dupSource[i] * stride, stride);
    }
    for (u32 v = 0; v < outCount; v++) {
        std::memcpy(out.data() + (size_t)v * stride + tiOff, &outTexInfo[v * 2], 2 * sizeof(f32));
    }
    UploadVertexBytes(out.data(), outCount);
}

bool vitaPrimBuffer::UpdateVertexRange(u32 first, const void* data, u32 count) {
    // Only when the buffer holds exactly what was uploaded: no flat-texinfo
    // duplicates appended (their copies would go stale), and in range.
    if (count == 0) return true;
    if (!dupSource.empty() || first + count > vertexCount || first + count > vertexCapacity) return false;
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const u8* bytes = static_cast<const u8*>(data);
    const size_t off = (size_t)first * stride, size = (size_t)count * stride;
    if ((vertexFormat & PDDI_V_UV) && (vertexFormat & PDDI_V_TEXINFO)) {
        if (cpuVerts.size() < off + size) return false;
        bool uvSame = true;
        for (u32 v = 0; uvSame && v < count; v++) {
            const size_t o = (size_t)v * stride;
            uvSame = std::memcmp(cpuVerts.data() + off + o + uvOff, bytes + o + uvOff, 2 * sizeof(f32)) == 0 &&
                     std::memcmp(cpuVerts.data() + off + o + tiOff, bytes + o + tiOff, 2 * sizeof(f32)) == 0;
        }
        std::memcpy(cpuVerts.data() + off, bytes, size);
        if (uvSame) ++g_split.uvSkips;
        else ++uploadSerial;
    }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)off, (GLsizeiptr)size, data);
    g_split.uploadUs += sceKernelGetProcessTimeWide() - t0;
    return true;
}

void vitaPrimBuffer::SetVertexData(const void* data, u32 count) {
    vertexCount = count;
    if (!NeedsFlatFix()) {
        UploadVertexBytes(data, count);
        return;
    }
    const u8* bytes = static_cast<const u8*>(data);
    // Kept until the next SetIndices (which rebuilds the remap and frees it),
    // so a rebuild with new indices never pairs them with a stale remap. Only
    // buffers updated every frame without SetIndices keep this one copy.
    pendingVerts.assign(bytes, bytes + (size_t)count * stride);
    if (remapValid && count == remapSourceCount) {
        // Per-frame update (skinning, lighting) with unchanged indices.
        UploadRemapped(bytes, count);
        return;
    }
    remapValid = false;
    UploadVertexBytes(data, count);
}

void vitaPrimBuffer::SetIndices(const u16* indices, u32 count) {
    indexCount = count;
    const u16* upload = indices;
    if (NeedsFlatFix() && !pendingVerts.empty()) {
        const u32 vcount = (u32)(pendingVerts.size() / stride);
        BuildFlatRemap(pendingVerts.data(), vcount, indices, count);
        if (remapValid) {
            UploadRemapped(pendingVerts.data(), vcount);   // texinfo rewritten even with no splits
            upload = remapIndices.data();
        }
        std::vector<u8>().swap(pendingVerts);   // free: only the remap is kept
    } else if (NeedsFlatFix()) {
        // New indices without vertex data to rebuild from: the old remap no
        // longer matches, so drop it and draw unsplit rather than wrong.
        remapValid = false;
    }
    glBindVertexArray(vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    if (count <= indexCapacity) {
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, count * sizeof(u16), upload);
    }
    else {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, count * sizeof(u16), upload, GL_DYNAMIC_DRAW);
        indexCapacity = count;
    }
    glBindVertexArray(0);
}

unsigned int vitaPrimBuffer::PrepareCacheVAO(VitaTexCache& cache, bool texOverride, u32 texOverrideWord) {
    if (!(vertexFormat & PDDI_V_UV) || !(vertexFormat & PDDI_V_TEXINFO) ||
        !(vertexFormat & PDDI_V_POSITION) || cpuVerts.empty()) {
        return 0;
    }
    if (!texOverride) texOverrideWord = 0;
    if (cacheGen == cache.Generation() && cacheSerial == uploadSerial &&
        cacheOverrideOn == texOverride && cacheOverrideWord == texOverrideWord) {
        return cacheOK ? cacheVAO : 0;
    }
    const int ovTpage = (int)((texOverrideWord >> 16) & 0xFFFFu);
    const int ovCba = (int)(texOverrideWord & 0xFFFFu);

    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const u32 count = (u32)(cpuVerts.size() / stride);
    cacheUV.resize((size_t)count * 2);
    bool ok = cache.MapVertices(cpuVerts.data(), count, stride, uvOff, tiOff, cacheUV.data(),
                                texOverride, ovTpage, ovCba);
    if (!ok) {
        cache.Reset("atlas full");
        ok = cache.MapVertices(cpuVerts.data(), count, stride, uvOff, tiOff, cacheUV.data(),
                               texOverride, ovTpage, ovCba);
    }
    cache.CountUvRebuild();
    g_split.uvMapUs += sceKernelGetProcessTimeWide() - t0;
    cacheGen = cache.Generation();
    cacheSerial = uploadSerial;
    cacheOverrideOn = texOverride;
    cacheOverrideWord = texOverrideWord;
    cacheOK = ok;
    if (!ok) return 0;

    if (!cacheVAO) {
        glGenVertexArrays(1, &cacheVAO);
        glGenBuffers(1, &cacheUVVBO);
        glBindVertexArray(cacheVAO);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)0);
        glEnableVertexAttribArray(0);
        if (vertexFormat & PDDI_V_COLOUR) {
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)(3 * sizeof(f32)));
            glEnableVertexAttribArray(1);
        }
        glBindBuffer(GL_ARRAY_BUFFER, cacheUVVBO);
        glBufferData(GL_ARRAY_BUFFER, (size_t)count * 2 * sizeof(f32), cacheUV.data(), GL_DYNAMIC_DRAW);
        cacheUVCapacity = count;
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(f32), (void*)(uintptr_t)0);
        glEnableVertexAttribArray(2);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBindVertexArray(0);
        return cacheVAO;
    }
    glBindBuffer(GL_ARRAY_BUFFER, cacheUVVBO);
    if (count <= cacheUVCapacity) {
        glBufferSubData(GL_ARRAY_BUFFER, 0, (size_t)count * 2 * sizeof(f32), cacheUV.data());
    } else {
        glBufferData(GL_ARRAY_BUFFER, (size_t)count * 2 * sizeof(f32), cacheUV.data(), GL_DYNAMIC_DRAW);
        cacheUVCapacity = count;
    }
    return cacheVAO;
}

void vitaPrimBuffer::SetupVertexAttribs() {
    u32 offset = 0;
    if (vertexFormat & PDDI_V_POSITION) {
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)offset);
        glEnableVertexAttribArray(0);
        offset += 3 * sizeof(f32);
    }
    if (vertexFormat & PDDI_V_COLOUR) {
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)offset);
        glEnableVertexAttribArray(1);
        offset += 3 * sizeof(f32);
    }
    if (vertexFormat & PDDI_V_UV) {
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)offset);
        glEnableVertexAttribArray(2);
        offset += 2 * sizeof(f32);
    }
    if (vertexFormat & PDDI_V_TEXINFO) {
        glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, (void*)(uintptr_t)offset);
        glEnableVertexAttribArray(3);
    }
}

// ---- render targets ---------------------------------------------------------

static bool IsDepthFormat(pddiRenderTargetFormat f) {
    return f == PDDI_RENDER_TARGET_DEPTH24 || f == PDDI_RENDER_TARGET_DEPTH32F || f == PDDI_RENDER_TARGET_DEPTH;
}

vitaRenderTarget::vitaRenderTarget(int w, int h, pddiRenderTargetFormat f) : format(f) {
    Resize(w, h);
}

vitaRenderTarget::~vitaRenderTarget() {
    if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
    if (texture) texture->Release();
}

bool vitaRenderTarget::Resize(int w, int h) {
    if (w <= 0 || h <= 0 || IsDepthFormat(format)) return false;
    if (valid && width == w && height == h) return true;
    valid = false;
    if (!texture) texture = new vitaTexture();
    if (!texture->SetColourTargetStorage(w, h)) return false;
    if (!framebuffer) glGenFramebuffers(1, &framebuffer);

    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture->GetGLHandle(), 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!complete) {
        LogVita("[gpu][VMEM-bound] colour render target incomplete (%dx%d)", w, h);
        return false;
    }
    width = w;
    height = h;
    valid = true;
    return true;
}

// ---- display ----------------------------------------------------------------

// RAM vitaGL leaves to the rest of the process after it claims its pool. The
// newlib heap (128 MiB) is already reserved by then; this covers thread stacks
// and system allocations made later (audio port, sceIo, pthreads).
static constexpr int kVitaGLRamThreshold = 16 * 1024 * 1024;

static bool FileExists(const char* path) {
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

// No vitaGL teardown call exists in this vitaGL build; the process exit
// releases the GPU memory blocks.
vitaDisplay::~vitaDisplay() = default;

bool vitaDisplay::InitDisplay(const pddiDisplayInit& init) {
    LogVita("---- vitaGL init ----");

    // SceShaccCg is the runtime Cg compiler every program here depends on.
    // vitaShaRK looks in these two places; the file is extracted from the
    // owner's own console (it is part of the PSM runtime), not shipped in the VPK.
    // Shader cache state at boot: round 2 rebuilt every program on every launch.
    {
        int entries = 0;
        const SceUID dir = sceIoDopen(kShaderCacheDir);
        if (dir >= 0) {
            SceIoDirent ent;
            while (sceIoDread(dir, &ent) > 0) ++entries;
            sceIoDclose(dir);
            LogVita("[gpu] shader cache %s: %d files", kShaderCacheDir, entries);
        } else {
            LogVita("[gpu] shader cache %s missing (0x%08X), programs will compile", kShaderCacheDir, (unsigned)dir);
        }
    }
    const bool shaccDefault = FileExists("ur0:data/libshacccg.suprx");
    const bool shaccExternal = FileExists("ur0:data/external/libshacccg.suprx");
    if (!shaccDefault && !shaccExternal) {
        LogVita("[gpu][GPU-bound] FATAL libshacccg.suprx not found in ur0:data/ or ur0:data/external/. "
                "Without it no shader compiles and nothing can be drawn.");
        return false;
    }
    LogVita("[gpu] libshacccg.suprx found in %s", shaccDefault ? "ur0:data/" : "ur0:data/external/");

    // vitaGL's garbage collector frees GPU memory once the GPU is done with it.
    // Core 2: core 0 is the game's main thread, core 1 is audio.
    vglSetupGarbageCollector(0x10000100 + 0x10, SCE_KERNEL_CPU_MASK_USER_2);

    // fastmath/fastprecision off: the mesh shader rebuilds 16-bit VRAM words
    // from texels with float maths and relies on every step being exact.
    // Turning these on is a measured experiment for later, not a default.
    vglSetupRuntimeShaderCompiler(SHARK_OPT_FAST, 0, 0, 0);

    // No MSAA for the baseline measurement. On this TBDR, 4x mostly costs tile
    // memory and resolve bandwidth; it gets its own measured step later.
    //
    // The return value is NOT success/failure. vglInitWithCustomSizes (vitaGL
    // source/vgl.c) ends with `return res_fallback;`: GL_TRUE only when the
    // requested size exceeded sceDisplayGetMaximumFrameBufResolution and vitaGL
    // shrank the framebuffer. A normal 960x544 init returns GL_FALSE. There is no
    // failure return; vitaGL's own samples ignore the value. Treating GL_FALSE as
    // an error made every launch exit here (seen in Vita3K, 2026-11-28).
    if (vglInitExtended(0, kWidth, kHeight, kVitaGLRamThreshold, SCE_GXM_MULTISAMPLE_NONE)) {
        int maxW = 0, maxH = 0;
        sceDisplayGetMaximumFrameBufResolution(&maxW, &maxH);
        LogVita("[gpu][GPU-bound] vitaGL shrank the framebuffer to %dx%d (asked %dx%d): the game's "
                "viewport still assumes %dx%d, so expect a cropped picture", maxW, maxH, kWidth, kHeight,
                kWidth, kHeight);
    }
    initialised = true;

    // Reversed-Z depth needs window depth == NDC z. The game builds a reversed-Z
    // projection (near 1, far 65535, depth cleared to 0, test GEQUAL) whose
    // precision comes from the float depth buffer (vitaGL: DF32M) keeping
    // values near 0 for distant geometry. PC gets that with
    // glClipControl(ZERO_TO_ONE); vitaGL has no clip control and maps
    // z_window = 0.5 * z_ndc + 0.5 (vgl.c z_port = z_scale = 0.5), which packs
    // the whole scene into ~0.5000-0.5007 where a float step is 6e-8: about
    // 500x coarser at character distance. Surfaces a unit or two apart (hair
    // over scalp, forearm over thigh) then z-fight: the speckle on Jackie
    // seen on hardware 2026-11-28. glDepthRangef(-1, 1) sets z_port 0 and
    // z_scale 1 (vitaGL misc.c, no clamping), i.e. z_window = z_ndc, and the
    // reversed-Z range [~0, 1] fits the depth range unchanged.
    glDepthRangef(-1.0f, 1.0f);
    LogVita("[gpu] depth range -1..1: window z = NDC z, reversed-Z keeps float depth precision");

    SetVSync(init.vsync);
    LogVita("[gpu] vitaGL up: %dx%d (game asked %dx%d), vsync %s, msaa none, triple-buffered",
            kWidth, kHeight, init.xSize, init.ySize, vsync ? "on" : "off");
    LogVita("[gpu] GL_RENDERER=%s GL_VERSION=%s",
            (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
    LogVita("[mem][VMEM-bound] vitaGL pools after init: CDRAM free %.1f MiB, RAM free %.1f MiB, PHYCONT free %.1f MiB",
            vglMemFree(VGL_MEM_VRAM) / 1048576.0, vglMemFree(VGL_MEM_RAM) / 1048576.0,
            vglMemFree(VGL_MEM_PHYCONT) / 1048576.0);
    return true;
}

// Frame report, once a second, to tell CPU-bound from GPU-bound:
//   cpu  = time from the end of the last swap to the start of this one: game
//          logic + scene build + draw submission on the main thread (core 0).
//   swap = time inside vglSwapBuffers: waiting for the GPU to finish an older
//          frame and for vblank. Triple buffering, so it only grows once the
//          GPU is two frames behind.
// At 60 FPS the frame budget is 16.7 ms; below that the larger share is the cause.
struct FrameReport {
    SceUInt64 windowStart = 0, lastSwapEnd = 0;
    SceUInt64 cpuUs = 0, swapUs = 0, cpuPeakUs = 0, swapPeakUs = 0;
    unsigned int frames = 0;
};
static FrameReport g_frameReport;

void vitaDisplay::SwapBuffers() {
    FrameReport& r = g_frameReport;
    s_dumpDisplay = this;
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    if (g_split.drawBegin) {
        g_split.drawUs += t0 - g_split.drawBegin;
        g_split.drawBegin = 0;
        // Dev build: one automatic dump after 20 s of gameplay (hub or level),
        // so the speckle data arrives without the L+R+Select presses. A later
        // L+R+Select press overwrites it.
#if defined(RC_VITA_DEV_TOOLS)
        static unsigned int s_playFrames = 0;
        if (++s_playFrames == 1200) {
            LogVita("[test] automatic dump after 20 s of gameplay");
            s_dumpRequested = true;
        }
#endif
    }
    // Re-decode the atlas entries VRAM writes dirtied this frame, once. Why
    // here: the SGX is tile-based, so every fragment of the frame is shaded
    // after the scene ends (inside vglSwapBuffers), reading whatever the atlas
    // holds then. Decoding before each draw bought nothing visible: where
    // several water surfaces swap palettes into one CLUT slot during the frame,
    // only the last decode was ever seen, and the per-draw decodes cost up to
    // ~45 ms a frame (hardware: 11k decodes/s, 15.7M texels/s, 18 fps)
    // [CPU-bound].
    g_texCache.FlushDirty();
#if defined(RC_VITA_DEV_TOOLS)
    {
        // Dev-only (Vita3K, where keys cannot be sent): ux0:data/rechan/dump_test
        // requests one dump at frame 600, to check the dump path itself.
        static unsigned int s_frameNo = 0;
        if (++s_frameNo == 600 && FileExists("ux0:data/rechan/dump_test")) s_dumpRequested = true;
    }
    if (s_dumpRequested) {
        s_dumpRequested = false;
        VitaDumpVram("ux0:data/rechan/vram_dump.bin");
    }
#endif
    vglSwapBuffers(GL_FALSE);
    const SceUInt64 t1 = sceKernelGetProcessTimeWide();

    if (r.lastSwapEnd) {
        const SceUInt64 cpu = t0 - r.lastSwapEnd, swap = t1 - t0;
        r.cpuUs += cpu;
        r.swapUs += swap;
        if (cpu > r.cpuPeakUs) r.cpuPeakUs = cpu;
        if (swap > r.swapPeakUs) r.swapPeakUs = swap;
        ++r.frames;
    } else {
        r.windowStart = t1;
    }
    r.lastSwapEnd = t1;

    if (t1 - r.windowStart >= 1000000 && r.frames) {
        const double fps = r.frames * 1e6 / (double)(t1 - r.windowStart);
        const double cpuMs = r.cpuUs / 1000.0 / r.frames, swapMs = r.swapUs / 1000.0 / r.frames;
        const unsigned int draws = g_drawCalls / r.frames;
        char cacheStats[1100];
        g_texCache.FormatStats(cacheStats, sizeof(cacheStats), r.frames);
        g_texCache.ResetStats();
        {
            // Per-frame averages. draw = scene build + draw submission (Play
            // state only), of which uvmap (texcache UV remap + decodes) and
            // upload (vertex copies + glBufferSubData) are parts. other = cpu
            // not covered by logic or draw (input, music, menus, waits).
            const double f = (double)r.frames;
            const double logicMs = g_split.logicUs / 1000.0 / f, drawMs = g_split.drawUs / 1000.0 / f;
            const size_t len = std::strlen(cacheStats);
            std::snprintf(cacheStats + len, sizeof(cacheStats) - len,
                          " | split logic %.1f ms (%.2f steps), draw %.1f ms (uvmap %.2f, upload %.2f, %u uv skips), other %.1f ms",
                          logicMs, g_split.logicSteps / f, drawMs, g_split.uvMapUs / 1000.0 / f,
                          g_split.uploadUs / 1000.0 / f, g_split.uvSkips,
                          std::max(0.0, cpuMs - logicMs - drawMs));
            const size_t len2 = std::strlen(cacheStats);
            std::snprintf(cacheStats + len2, sizeof(cacheStats) - len2,
                          " | zones blocks %.1f (build %.1f), entities %.1f, flatfix %.1f, submit %.1f ms",
                          g_split.zoneUs[kVitaZoneBlocks] / 1000.0 / f, g_split.zoneUs[kVitaZoneBlockBuild] / 1000.0 / f,
                          g_split.zoneUs[kVitaZoneEntities] / 1000.0 / f, g_split.zoneUs[kVitaZoneFlatFix] / 1000.0 / f,
                          g_split.zoneUs[kVitaZoneSubmit] / 1000.0 / f);
            const size_t len3 = std::strlen(cacheStats);
            std::snprintf(cacheStats + len3, sizeof(cacheStats) - len3,
                          " | skin %.1f ms (%.0f verts), lightfind %.2f ms, models %.1f (%.1f in radial light)"
                          " | blockcache %u blocks %.1f MiB, %u builds, %.1f dirty prims, %u fallback draws, check %u ok %u BAD",
                          g_split.zoneUs[kVitaZoneSkin] / 1000.0 / f, g_geom.skinVerts / f,
                          g_split.zoneUs[kVitaZoneLightFind] / 1000.0 / f, g_geom.models / f, g_geom.litModels / f,
                          g_geom.cacheBlocks, g_geom.cacheBytes / (1024.0 * 1024.0), g_geom.cacheBuilds,
                          g_geom.cacheDirtyPrims / f, g_geom.cacheFallbacks, g_geom.checksOk, g_geom.checksBad);
            const unsigned int liveBlocks = g_geom.cacheBlocks;
            const unsigned long long liveBytes = g_geom.cacheBytes;
            g_geom = VitaGeomCounters();
            g_geom.cacheBlocks = liveBlocks;
            g_geom.cacheBytes = liveBytes;
            const SceUInt64 pendingDraw = g_split.drawBegin;
            g_split = MainSplit();
            g_split.drawBegin = pendingDraw;
        }
        if (fps >= 58.0) {
            LogVita("[perf] ok %.1f fps | cpu %.1f ms (peak %.1f) + swap %.1f ms (peak %.1f) | %u draws/frame%s",
                    fps, cpuMs, r.cpuPeakUs / 1000.0, swapMs, r.swapPeakUs / 1000.0, draws, cacheStats);
        } else if (cpuMs >= 15.0) {
            // Not cpu >= swap: with vsync, swap also holds the idle wait for the
            // next vblank, so it is large even when the GPU is idle. If the CPU
            // alone takes ~a whole 16.7 ms frame, 60 FPS is impossible whatever
            // the GPU does.
            LogVita("[perf][CPU-bound] %.1f fps | cpu %.1f ms (peak %.1f) + swap %.1f ms (peak %.1f) | %u draws/frame "
                    "| cause: main thread (game logic + scene build + vitaGL draw submission) over the 16.7 ms budget%s",
                    fps, cpuMs, r.cpuPeakUs / 1000.0, swapMs, r.swapPeakUs / 1000.0, draws, cacheStats);
        } else {
            LogVita("[perf][GPU-bound] %.1f fps | cpu %.1f ms (peak %.1f) + swap %.1f ms (peak %.1f) | %u draws/frame "
                    "| cause: vglSwapBuffers waits for the GPU (fragment cost: mesh shader, discard, overdraw)%s",
                    fps, cpuMs, r.cpuPeakUs / 1000.0, swapMs, r.swapPeakUs / 1000.0, draws, cacheStats);
        }
        r.windowStart = t1;
        r.cpuUs = r.swapUs = r.cpuPeakUs = r.swapPeakUs = 0;
        r.frames = 0;
        g_drawCalls = 0;
    }
}

bool vitaDisplay::ReadBackBuffer(std::vector<unsigned char>& rgb, int& width, int& height) {
    width = kWidth;
    height = kHeight;
    std::vector<unsigned char> rgba((size_t)width * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    rgb.resize((size_t)width * height * 3);
    for (int y = 0; y < height; y++) {
        const unsigned char* src = rgba.data() + (size_t)(height - 1 - y) * width * 4;   // GL rows bottom-up
        unsigned char* dst = rgb.data() + (size_t)y * width * 3;
        for (int x = 0; x < width; x++) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }
    return true;
}

void VitaDumpVram(const char* path) {
    g_texCache.DumpBound(path);
    // Back buffer as raw RGB (int w, int h, then rows top-down), converted to
    // PNG on the PC. Only valid before vglSwapBuffers.
    std::vector<unsigned char> rgb;
    int w = 0, h = 0;
    if (!s_dumpDisplay) {
        LogVita("[test] screen dump skipped: no display yet");
    } else if (s_dumpDisplay->ReadBackBuffer(rgb, w, h)) {
        const std::string shot = std::string(path) + ".screen";
        if (FILE* f = std::fopen(shot.c_str(), "wb")) {
            std::fwrite(&w, sizeof(int), 1, f);
            std::fwrite(&h, sizeof(int), 1, f);
            std::fwrite(rgb.data(), 1, rgb.size(), f);
            std::fclose(f);
        } else {
            LogVita("[test] screen dump: cannot open %s (errno %d)", shot.c_str(), errno);
        }
    }
    LogVita("[test] dumped VRAM, atlas, entries and screen to %s* (view %s)", path, kTestModeNames[s_testMode]);
}

void vitaDisplay::SetVSync(bool enabled) {
    vsync = enabled;
    if (initialised) vglWaitVblankStart(enabled ? GL_TRUE : GL_FALSE);
}

// ---- context ----------------------------------------------------------------

vitaContext::vitaContext(vitaDisplay* disp) : display(disp) {
    s_primBufferPool.clear();
    GetDefaultWhiteTexture();
    s_defaultWhiteTextureUsers++;
    InitQuadMesh();
    InitGouraudMesh();
    InitBatchMesh();
    Init3DShader();
}

vitaContext::~vitaContext() {
    s_primBufferPool.clear();
    if (quadVBO) glDeleteBuffers(1, &quadVBO);
    if (quadVAO) glDeleteVertexArrays(1, &quadVAO);
    if (gouraudVBO) glDeleteBuffers(1, &gouraudVBO);
    if (gouraudVAO) glDeleteVertexArrays(1, &gouraudVAO);
    if (gouraudProgram) glDeleteProgram(gouraudProgram);
    if (batchVBO) glDeleteBuffers(1, &batchVBO);
    if (batchVAO) glDeleteVertexArrays(1, &batchVAO);
    if (batchProgram) glDeleteProgram(batchProgram);
    if (program3D) glDeleteProgram(program3D);
    if (programFlat) glDeleteProgram(programFlat);
    if (programCache) glDeleteProgram(programCache);
    if (s_defaultWhiteTextureUsers > 0 && --s_defaultWhiteTextureUsers == 0 && s_defaultWhiteTexture) {
        s_defaultWhiteTexture->Release();
        s_defaultWhiteTexture = nullptr;
    }
}

void vitaContext::BeginFrame() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, vitaDisplay::kWidth, vitaDisplay::kHeight);
    SetScissor(0, 0, vitaDisplay::kWidth, vitaDisplay::kHeight);
    glEnable(GL_SCISSOR_TEST);
    stateDirty = true;
    activeRenderTarget = nullptr;
}

void vitaContext::EndFrame() {
    // No glFlush: vglSwapBuffers ends the scene. An extra flush on a TBDR
    // would only risk splitting the frame into two scenes.
    glDisable(GL_SCISSOR_TEST);
}

void vitaContext::Clear(int flags) {
    GLbitfield mask = 0;
    if (flags & PDDI_BUFFER_COLOUR) {
        glClearColor(clearColour.r / 255.0f, clearColour.g / 255.0f,
                     clearColour.b / 255.0f, clearColour.a / 255.0f);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (flags & PDDI_BUFFER_DEPTH) {
        glClearDepthf(0.0f);          // reverse Z, depth test is GEQUAL
        glDepthMask(GL_TRUE);
        stateDirty = true;
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    if (mask) glClear(mask);
}

void vitaContext::SetCullMode(pddiCullMode mode) {
    if (!stateDirty && mode == cachedCullMode) return;
    cachedCullMode = mode;
    glFrontFace(GL_CW);   // PSX winding, as in the other backends

    pddiCullMode effective = mode;
    if (worldMirror) {
        if (mode == PDDI_CULL_NORMAL) effective = PDDI_CULL_INVERTED;
        else if (mode == PDDI_CULL_INVERTED) effective = PDDI_CULL_NORMAL;
    }
    switch (effective) {
        case PDDI_CULL_NONE:     glDisable(GL_CULL_FACE); break;
        case PDDI_CULL_NORMAL:   glEnable(GL_CULL_FACE); glCullFace(GL_BACK); break;
        case PDDI_CULL_INVERTED: glEnable(GL_CULL_FACE); glCullFace(GL_FRONT); break;
    }
}

void vitaContext::EnableZBuffer(bool enable) {
    if (!stateDirty && enable == cachedZBuffer) return;
    cachedZBuffer = enable;
    if (enable) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
    }
    else {
        glDisable(GL_DEPTH_TEST);
    }
}

void vitaContext::SetPolygonOffset(bool enable, f32 factor, f32 units) {
    polyOffsetOverride = enable;
    polyOffsetFactor = factor;
    polyOffsetUnits = units;
    if (enable) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(factor, units);
    }
    else {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    stateDirty = true;
}

// Blended draws get the GLES backend's default (1, 1) offset unless the
// caller overrides it. vitaGL truncates both values to int for sceGxm's
// depth bias, so 1.0/1.0 survives unchanged.
void vitaContext::ApplyPolygonOffsetForBlend(bool blended) {
    if (polyOffsetOverride) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(polyOffsetFactor, polyOffsetUnits);
    }
    else if (blended) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);
    }
    else {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
}

void vitaContext::SetBlendMode(pddiBlendMode mode) {
    if (!stateDirty && mode == cachedBlendMode) return;
    cachedBlendMode = mode;
    switch (mode) {
        case PDDI_BLEND_NONE:
            glDisable(GL_BLEND);
            glBlendEquation(GL_FUNC_ADD);
            glDepthMask(GL_TRUE);
            ApplyPolygonOffsetForBlend(false);
            break;
        case PDDI_BLEND_ALPHA:
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
            glDepthMask(GL_FALSE);
            ApplyPolygonOffsetForBlend(true);
            break;
        case PDDI_BLEND_ADD:
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
            glBlendEquation(GL_FUNC_ADD);
            glDepthMask(GL_FALSE);
            ApplyPolygonOffsetForBlend(true);
            break;
        case PDDI_BLEND_SUBTRACT:
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glDepthMask(GL_FALSE);
            ApplyPolygonOffsetForBlend(true);
            break;
        case PDDI_BLEND_PSX_QUARTER:
            // dst + src/4. sceGxm has no constant blend colour, so the 1/4 comes
            // from the source alpha: DrawPrimBuffer sets the mesh alpha to 0.25.
            // Only the mesh path does this; a 2D quad drawn in this mode blends
            // with its own alpha instead (no current caller does that).
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            glBlendEquation(GL_FUNC_ADD);
            glDepthMask(GL_FALSE);
            ApplyPolygonOffsetForBlend(true);
            break;
    }
    stateDirty = false;
}

void vitaContext::SetScissor(int x, int y, int w, int h) {
    scissor[0] = x; scissor[1] = y; scissor[2] = w; scissor[3] = h;
    glScissor(x, y, w, h);
}

pddiRenderTarget* vitaContext::CreateRenderTarget(int width, int height,
                                                   pddiRenderTargetFormat format, bool) {
    vitaRenderTarget* target = new vitaRenderTarget(width, height, format);
    if (!target->IsValid()) {
        LogVita("[gpu][VMEM-bound] CreateRenderTarget %dx%d format=%d refused (depth targets are shadow-only)",
                width, height, (int)format);
        target->Release();
        return nullptr;
    }
    return target;
}

bool vitaContext::SetRenderTarget(pddiRenderTarget* target) {
    vitaRenderTarget* rt = static_cast<vitaRenderTarget*>(target);
    if (rt && !rt->IsValid()) return false;

    // Each switch ends a sceGxm scene and writes the tile buffer out to memory:
    // the cost that matters on this GPU. Only the title screen does it.
    static int savedScissor[4];
    if (rt) {
        if (!activeRenderTarget) std::memcpy(savedScissor, scissor, sizeof(savedScissor));
        glBindFramebuffer(GL_FRAMEBUFFER, rt->GetFramebuffer());
        glViewport(0, 0, rt->GetWidth(), rt->GetHeight());
        SetScissor(0, 0, rt->GetWidth(), rt->GetHeight());
        activeRenderTarget = rt;
    }
    else if (activeRenderTarget) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, vitaDisplay::kWidth, vitaDisplay::kHeight);
        SetScissor(savedScissor[0], savedScissor[1], savedScissor[2], savedScissor[3]);
        activeRenderTarget = nullptr;
    }
    stateDirty = true;
    return true;
}

void vitaContext::InitQuadMesh() {
    glGenVertexArrays(1, &quadVAO);
    glGenBuffers(1, &quadVBO);
    glBindVertexArray(quadVAO);
    glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 64 * 6 * 4, nullptr, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4, (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4, (void*)(sizeof(float) * 2));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);
}

void vitaContext::InitGouraudMesh() {
    glGenVertexArrays(1, &gouraudVAO);
    glGenBuffers(1, &gouraudVBO);
    glBindVertexArray(gouraudVAO);
    glBindBuffer(GL_ARRAY_BUFFER, gouraudVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 6 * 6, nullptr, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 6, (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(float) * 6, (void*)(sizeof(float) * 2));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);

    gouraudProgram = LinkVitaProgram("gouraud");
    if (gouraudProgram) gouraudUProj = glGetUniformLocation(gouraudProgram, "uProj");
}

void vitaContext::InitBatchMesh() {
    glGenVertexArrays(1, &batchVAO);
    glGenBuffers(1, &batchVBO);
    glBindVertexArray(batchVAO);
    glBindBuffer(GL_ARRAY_BUFFER, batchVBO);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(pddiBatchVertex), (void*)offsetof(pddiBatchVertex, x));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(pddiBatchVertex), (void*)offsetof(pddiBatchVertex, u));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(pddiBatchVertex), (void*)offsetof(pddiBatchVertex, r));
    glEnableVertexAttribArray(2);
    glBindVertexArray(0);

    batchProgram = LinkVitaProgram("batch");
    if (batchProgram) {
        batchUProj = glGetUniformLocation(batchProgram, "uProj");
        batchUTex = glGetUniformLocation(batchProgram, "uTex");
    }
}

void vitaContext::Init3DShader() {
    program3D = LinkVitaProgram("mesh");
    if (!program3D) {
        LogVita("[gpu][GPU-bound] mesh program unavailable: 3D rendering disabled");
        return;
    }
    u3D.mvp = glGetUniformLocation(program3D, "uMVP");
    u3D.alphaScale = glGetUniformLocation(program3D, "uAlphaScale");
    u3D.useZeroTexelKey = glGetUniformLocation(program3D, "uUseZeroTexelKey");
    u3D.hasVRAM = glGetUniformLocation(program3D, "uHasVRAM");
    u3D.texInfoOverrideEnabled = glGetUniformLocation(program3D, "uTexInfoOverrideEnabled");
    u3D.texInfoOverride = glGetUniformLocation(program3D, "uTexInfoOverride");
    u3D.vram = glGetUniformLocation(program3D, "uVRAM");
    u3D.realTextureMode = glGetUniformLocation(program3D, "uRealTextureMode");
    u3D.realTex = glGetUniformLocation(program3D, "uRealTex");
    u3D.realTexOffset = glGetUniformLocation(program3D, "uRealTexOffset");
    u3D.realTexSize = glGetUniformLocation(program3D, "uRealTexSize");
    u3D.debugMode = glGetUniformLocation(program3D, "uDebugMode");
    // uDebugMode follows the test view (L+R+Select), written in DrawPrimBuffer.

    programCache = LinkVitaProgram("meshcache");
    if (programCache && g_texCache.Init()) {
        uCacheMVP = glGetUniformLocation(programCache, "uMVP");
        uCacheAlphaScale = glGetUniformLocation(programCache, "uAlphaScale");
        uCacheZeroKey = glGetUniformLocation(programCache, "uUseZeroTexelKey");
        uCacheAtlas = glGetUniformLocation(programCache, "uAtlas");
    } else {
        LogVita("[gpu][GPU-bound] texcache unavailable: meshes use the per-pixel decode shader");
    }
    LogVita("[gpu] mesh uniforms: mvp=%d vram=%d hasVRAM=%d (-1 = eliminated by the compiler)",
            u3D.mvp, u3D.vram, u3D.hasVRAM);
}

// Streams 2D vertices into the shared quad buffer and draws them.
static void DrawQuadVerts(unsigned int vao, unsigned int vbo, const float* verts, int floatCount, int vertexCount) {
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(floatCount * sizeof(float)), verts);
    glDrawArrays(GL_TRIANGLES, 0, vertexCount);
    ++g_drawCalls;
}

void vitaContext::DrawFilledCircle(pddiBaseShader* shader, float cx, float cy, float rx, float ry,
                                   float u0, float v0, float u1, float v1, int segments) {
    if (!shader) return;
    segments = std::clamp(segments, 3, 64);
    shader->SetMatrix("uProj", projection.Data());
    shader->PreRender();

    constexpr float PI2 = 6.28318530718f;
    float verts[64 * 3 * 4];
    int out = 0;
    const float ucx = (u0 + u1) * 0.5f, vcy = (v0 + v1) * 0.5f;
    const float urx = (u1 - u0) * 0.5f, vry = (v1 - v0) * 0.5f;
    for (int i = 0; i < segments; ++i) {
        const float a0 = ((float)i / (float)segments) * PI2;
        const float a1 = ((float)(i + 1) / (float)segments) * PI2;
        const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
        const float v[12] = {
            cx, cy, ucx, vcy,
            cx + c0 * rx, cy + s0 * ry, ucx + c0 * urx, vcy + s0 * vry,
            cx + c1 * rx, cy + s1 * ry, ucx + c1 * urx, vcy + s1 * vry,
        };
        std::memcpy(&verts[out], v, sizeof(v));
        out += 12;
    }
    DrawQuadVerts(quadVAO, quadVBO, verts, out, segments * 3);
    shader->PostRender();
}

void vitaContext::DrawCircle(pddiBaseShader* shader, float cx, float cy, float rx, float ry,
                             float thickness, float u0, float v0, float u1, float v1, int segments) {
    if (!shader || thickness <= 0.0f) return;
    segments = std::clamp(segments, 3, 64);
    shader->SetMatrix("uProj", projection.Data());
    shader->PreRender();

    constexpr float PI2 = 6.28318530718f;
    const float irx = std::max(0.0f, rx - thickness), iry = std::max(0.0f, ry - thickness);
    const float ucx = (u0 + u1) * 0.5f, vcy = (v0 + v1) * 0.5f;
    const float urx = (u1 - u0) * 0.5f, vry = (v1 - v0) * 0.5f;
    const float iux = urx * (irx / std::max(rx, 0.0001f)), ivy = vry * (iry / std::max(ry, 0.0001f));
    float verts[64 * 6 * 4];
    int out = 0;
    for (int i = 0; i < segments; ++i) {
        const float a0 = ((float)i / (float)segments) * PI2;
        const float a1 = ((float)(i + 1) / (float)segments) * PI2;
        const float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
        const float ox0 = cx + c0 * rx, oy0 = cy + s0 * ry, ox1 = cx + c1 * rx, oy1 = cy + s1 * ry;
        const float ix0 = cx + c0 * irx, iy0 = cy + s0 * iry, ix1 = cx + c1 * irx, iy1 = cy + s1 * iry;
        const float ou0 = ucx + c0 * urx, ov0 = vcy + s0 * vry, ou1 = ucx + c1 * urx, ov1 = vcy + s1 * vry;
        const float iu0 = ucx + c0 * iux, iv0 = vcy + s0 * ivy, iu1 = ucx + c1 * iux, iv1 = vcy + s1 * ivy;
        const float v[24] = {
            ox0, oy0, ou0, ov0,  ox1, oy1, ou1, ov1,  ix1, iy1, iu1, iv1,
            ox0, oy0, ou0, ov0,  ix1, iy1, iu1, iv1,  ix0, iy0, iu0, iv0,
        };
        std::memcpy(&verts[out], v, sizeof(v));
        out += 24;
    }
    DrawQuadVerts(quadVAO, quadVBO, verts, out, segments * 6);
    shader->PostRender();
}

void vitaContext::DrawQuad(pddiBaseShader* shader, float x, float y, float w, float h,
                           float u0, float v0, float u1, float v1) {
    if (!shader) return;
    shader->SetMatrix("uProj", projection.Data());
    shader->PreRender();
    const float yb = y + h;
    const float verts[] = {
        x,     yb, u0, v1,
        x + w, yb, u1, v1,
        x + w, y,  u1, v0,
        x,     yb, u0, v1,
        x + w, y,  u1, v0,
        x,     y,  u0, v0,
    };
    DrawQuadVerts(quadVAO, quadVBO, verts, 24, 6);
    shader->PostRender();
}

void vitaContext::DrawQuadBatch(pddiTexture* tex, pddiBlendMode blend,
                                const pddiBatchVertex* verts, s32 vertCount) {
    if (!batchProgram || !verts || vertCount <= 0) return;

    SetBlendMode(blend);
    glUseProgram(batchProgram);
    if (HasLoc(batchUProj)) glUniformMatrix4fv(batchUProj, 1, GL_FALSE, projection.Data());
    (tex ? tex : GetDefaultWhiteTexture())->Bind(0);
    if (HasLoc(batchUTex)) glUniform1i(batchUTex, 0);

    glBindVertexArray(batchVAO);
    glBindBuffer(GL_ARRAY_BUFFER, batchVBO);
    // A fresh glBufferData per batch: vitaGL allocates new storage either way
    // for a buffer the GPU touched this frame, so sizing it exactly is cheapest.
    const size_t bytes = sizeof(pddiBatchVertex) * (size_t)vertCount;
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, verts, GL_STREAM_DRAW);
    batchVBOCapacityBytes = bytes;
    glDrawArrays(GL_TRIANGLES, 0, vertCount);
    ++g_drawCalls;
    glUseProgram(0);
}

void vitaContext::DrawGouraudQuad(float x0, float y0, float r0, float g0, float b0, float a0,
                                  float x1, float y1, float r1, float g1, float b1, float a1,
                                  float x2, float y2, float r2, float g2, float b2, float a2,
                                  float x3, float y3, float r3, float g3, float b3, float a3) {
    if (!gouraudProgram) return;
    const float verts[] = {
        x0, y0, r0, g0, b0, a0,
        x1, y1, r1, g1, b1, a1,
        x2, y2, r2, g2, b2, a2,
        x1, y1, r1, g1, b1, a1,
        x3, y3, r3, g3, b3, a3,
        x2, y2, r2, g2, b2, a2,
    };
    glUseProgram(gouraudProgram);
    if (HasLoc(gouraudUProj)) glUniformMatrix4fv(gouraudUProj, 1, GL_FALSE, projection.Data());
    glBindVertexArray(gouraudVAO);
    glBindBuffer(GL_ARRAY_BUFFER, gouraudVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    ++g_drawCalls;
}

// ---- PSX VRAM ---------------------------------------------------------------

// RG8 (sceGxm U8U8_GR): each 16-bit VRAM word is uploaded as its two bytes,
// R = low and G = high, and rebuilt in the Cg shader. Same layout as GLES.
u32 vitaContext::CreateVRAMTexture(int w, int h, const u16* data) {
    unsigned int tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, w, h, 0, GL_RG, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_texCache.OnCreate(tex, w, h, data);
    LogVita("[mem][VMEM-bound] VRAM atlas %dx%d RG8 created (%.1f KiB), CDRAM free %.1f MiB",
            w, h, w * h * 2 / 1024.0, vglMemFree(VGL_MEM_VRAM) / 1048576.0);
    return tex;
}

void vitaContext::DestroyVRAMTexture(u32 handle) {
    if (handle) {
        g_texCache.OnDestroy(handle);
        unsigned int h = handle;
        glDeleteTextures(1, &h);
    }
}

void vitaContext::UpdateVRAMTexture(u32 handle, int w, int h, const u16* data) {
    // Called every frame while a VRAM flipbook animates. vitaGL makes a new
    // copy when the GPU used the texture recently (copy-on-write), so this is
    // a CPU memcpy of the whole atlas, not a GPU stall.
    if (!handle || !data || w <= 0 || h <= 0) return;
    g_texCache.OnUpdateFull(handle, w, h, data);
    glBindTexture(GL_TEXTURE_2D, handle);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RG, GL_UNSIGNED_BYTE, data);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void vitaContext::UpdateVRAMTextureRect(u32 handle, int x, int y, int w, int h,
                                        int srcPitchTexels, const u16* data) {
    if (!handle || !data || w <= 0 || h <= 0) return;
    // Unchanged re-uploads (most per-frame palette writes) skip the GL upload
    // too: vitaGL copies the whole 1 MiB VRAM texture when the GPU still uses it.
    if (!g_texCache.OnUpdateRect(handle, x, y, w, h, srcPitchTexels, data)) return;
    glBindTexture(GL_TEXTURE_2D, handle);
    static unsigned int s_rectLogs = 0;
    if (s_rectLogs < 24) {
        ++s_rectLogs;
        LogVita("[gpu] VRAM dirty rect x=%d y=%d w=%d h=%d (uploaded as full rows %d..%d)",
                x, y, w, h, y, y + h - 1);
    }
    if (srcPitchTexels == 1024) {
        // Whole rows of the 1024-wide atlas instead of an x/width sub-rect:
        // vitaGL's single-memcpy path (no GL_UNPACK_ROW_LENGTH, no x offset).
        // Hypothesis under test (2026-11-28): Jackie's skin shows garbage
        // patterns on hardware while other textures are fine, and the sub-rect
        // upload is the one path that differs. The log above shows whether
        // dirty rects happen at all and where. Cost: h rows x 2 KiB.
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, 1024, h, GL_RG, GL_UNSIGNED_BYTE, data - x);
    } else {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, srcPitchTexels);
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RG, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

// ---- 3D draw ----------------------------------------------------------------

void vitaContext::DrawPrimBuffer(pddiPrimBuffer* buffer, u32 indexOffset, u32 indexCount) {
    VitaPerfScope perf(kVitaZoneSubmit);
    if (!buffer || !program3D) return;
    // Shadow casting is off on Vita; a caster pass draws nothing.
    if (shadowCasterPassActive) return;

    const Mat4 mvp = projection * (viewMatrix * worldMatrix);
    const float alphaScale = (cachedBlendMode == PDDI_BLEND_ALPHA) ? 0.5f
                           : (cachedBlendMode == PDDI_BLEND_PSX_QUARTER) ? 0.25f : 1.0f;
    GLenum mode = GL_TRIANGLES;
    switch (buffer->GetPrimType()) {
        case PDDI_PRIM_TRIANGLES: mode = GL_TRIANGLES; break;
        case PDDI_PRIM_TRISTRIP:  mode = GL_TRIANGLE_STRIP; break;
        case PDDI_PRIM_LINES:     mode = GL_LINES; break;
        case PDDI_PRIM_LINESTRIP: mode = GL_LINE_STRIP; break;   // vitaGL expands to line pairs
        case PDDI_PRIM_POINTS:    mode = GL_POINTS; break;
    }
    const u32 count = indexCount ? indexCount : buffer->GetIndexCount();
    const void* indexPtr = reinterpret_cast<const void*>(static_cast<uintptr_t>(indexOffset) * sizeof(u16));

    // Default view: texture cache. Buffers the cache cannot map fall through to
    // the decode shader below.
    //
    // Texinfo-override draws (weffect CLUT animation: sewer water, ripples)
    // used to fall through too. The decode shader costs ~13x the cache shader
    // per pixel (hub: 57 ms vs 4.5 ms GPU), so a water surface covering the
    // screen dropped the frame rate wherever it was visible [GPU-bound]. They
    // now map to the override's (tpage, cba); each palette step is one more
    // atlas entry, decoded once and reused for the rest of the cycle.
    if (s_testMode == kViewCache && programCache && vramHandle &&
        g_texCache.Ready() && g_texCache.Bind(vramHandle)) {
        const unsigned int cvao = static_cast<vitaPrimBuffer*>(buffer)->PrepareCacheVAO(
            g_texCache, texInfoOverrideEnabled, texInfoOverrideWord);
        if (cvao) {
            // Dirty entries are re-decoded once, just before the swap (see
            // there), not before every draw.
            glUseProgram(programCache);
            if (HasLoc(uCacheMVP)) glUniformMatrix4fv(uCacheMVP, 1, GL_FALSE, mvp.Data());
            if (HasLoc(uCacheAlphaScale)) glUniform1f(uCacheAlphaScale, alphaScale);
            if (HasLoc(uCacheZeroKey))
                glUniform1f(uCacheZeroKey, (cachedBlendMode != PDDI_BLEND_NONE) ? 1.0f : 0.0f);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, g_texCache.AtlasTexture());
            if (HasLoc(uCacheAtlas)) glUniform1i(uCacheAtlas, 0);
            glBindVertexArray(cvao);
            glDrawElements(mode, count, GL_UNSIGNED_SHORT, indexPtr);
            ++g_drawCalls;
            g_texCache.CountCachedDraw();
            return;
        }
    }
    if (s_testMode == kViewCache) g_texCache.CountFallback();

    // Test view "notex": same vertices, vertex-colour-only program.
    if (s_testMode == kViewNoTex) {
        if (!programFlatTried) {
            programFlatTried = true;
            programFlat = LinkVitaProgram("meshflat");
            if (programFlat) {
                uFlatMVP = glGetUniformLocation(programFlat, "uMVP");
                uFlatAlphaScale = glGetUniformLocation(programFlat, "uAlphaScale");
            }
        }
        if (programFlat) {
            glUseProgram(programFlat);
            if (HasLoc(uFlatMVP)) glUniformMatrix4fv(uFlatMVP, 1, GL_FALSE, mvp.Data());
            if (HasLoc(uFlatAlphaScale)) glUniform1f(uFlatAlphaScale, alphaScale);
            glBindVertexArray(static_cast<vitaPrimBuffer*>(buffer)->GetVAO());
            glDrawElements(mode, count, GL_UNSIGNED_SHORT, indexPtr);
            ++g_drawCalls;
            return;
        }
    }

    glUseProgram(program3D);

    const float debugMode = (s_testMode == kViewDbgBpp) ? 1.0f : (s_testMode == kViewDbgKeyed) ? 2.0f : 0.0f;
    if (prog3DCache.debugMode != debugMode && HasLoc(u3D.debugMode)) {
        glUniform1f(u3D.debugMode, debugMode);
        prog3DCache.debugMode = debugMode;
    }

    if (prog3DCache.alphaScale != alphaScale && HasLoc(u3D.alphaScale)) {
        glUniform1f(u3D.alphaScale, alphaScale);
        prog3DCache.alphaScale = alphaScale;
    }
    const float useZeroTexelKey = (cachedBlendMode != PDDI_BLEND_NONE) ? 1.0f : 0.0f;
    if (prog3DCache.useZeroTexelKey != useZeroTexelKey && HasLoc(u3D.useZeroTexelKey)) {
        glUniform1f(u3D.useZeroTexelKey, useZeroTexelKey);
        prog3DCache.useZeroTexelKey = useZeroTexelKey;
    }

    if (HasLoc(u3D.mvp)) glUniformMatrix4fv(u3D.mvp, 1, GL_FALSE, mvp.Data());

    const float overrideOn = texInfoOverrideEnabled ? 1.0f : 0.0f;
    if (prog3DCache.texInfoOverrideEnabled != overrideOn && HasLoc(u3D.texInfoOverrideEnabled)) {
        glUniform1f(u3D.texInfoOverrideEnabled, overrideOn);
        prog3DCache.texInfoOverrideEnabled = overrideOn;
    }
    const float tpage = texInfoOverrideEnabled ? (float)((texInfoOverrideWord >> 16) & 0xFFFFu) : -1.0f;
    const float cba = texInfoOverrideEnabled ? (float)(texInfoOverrideWord & 0xFFFFu) : 0.0f;
    if ((prog3DCache.tpage != tpage || prog3DCache.cba != cba) && HasLoc(u3D.texInfoOverride)) {
        glUniform2f(u3D.texInfoOverride, tpage, cba);
        prog3DCache.tpage = tpage;
        prog3DCache.cba = cba;
    }

    const float hasVRAM = vramHandle ? 1.0f : 0.0f;
    if (prog3DCache.hasVRAM != hasVRAM && HasLoc(u3D.hasVRAM)) {
        glUniform1f(u3D.hasVRAM, hasVRAM);
        prog3DCache.hasVRAM = hasVRAM;
    }
    if (vramHandle) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, vramHandle);
        if (HasLoc(u3D.vram)) glUniform1i(u3D.vram, 0);
    }

    glBindVertexArray(static_cast<vitaPrimBuffer*>(buffer)->GetVAO());
    glDrawElements(mode, count, GL_UNSIGNED_SHORT, indexPtr);
    ++g_drawCalls;
}

// ---- device -----------------------------------------------------------------

pddiDisplay* vitaDevice::NewDisplay() { return new vitaDisplay(); }
pddiRenderContext* vitaDevice::NewRenderContext(pddiDisplay* d) { return new vitaContext(static_cast<vitaDisplay*>(d)); }
pddiGamepad* vitaDevice::NewGamepad() { return new vitaGamepad(); }
pddiTexture* vitaDevice::NewTexture() { return new vitaTexture(); }
pddiPrimBuffer* vitaDevice::NewPrimBuffer(const pddiPrimBufferDesc& desc) { return new vitaPrimBuffer(desc); }
pddiBaseShader* vitaDevice::NewShader(const char* type) {
    vitaShader* shader = new vitaShader(type);
    if (!shader->IsValid()) {
        shader->Release();
        return nullptr;
    }
    return shader;
}

pddiDevice* pddiCreate() {
    return new vitaDevice();
}

#endif // RC_PLATFORM_VITA
