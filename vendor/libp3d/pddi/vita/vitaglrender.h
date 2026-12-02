// vitaglrender.h: PS Vita (vitaGL over sceGxm) implementation of the pddi interfaces.
//
// Ported from pddi/gles. What differs, and why:
//  - Shaders are Cg, not GLSL. vitaGL compiles them at runtime with SceShaccCg
//    (libshacccg.suprx on the console). shadersrc.cpp supplies Cg bodies under
//    RC_PLATFORM_VITA. vitaGL's GLSL->Cg translator was not used: it is a
//    macro rewriter, and the mesh shader's exact-integer VRAM decode is the
//    one place where a silent translation slip would corrupt every texture.
//  - Cascade shadows are compiled out (ShadowCSM is forced off on Vita, as on
//    Switch). Shadow entry points are no-ops and the shadow_depth program is
//    never built, which saves its compile time at boot.
//  - sceGxm has no constant blend colour, so PDDI_BLEND_PSX_QUARTER (dst + src/4)
//    is done as SRC_ALPHA, ONE with the mesh shader's alpha forced to 0.25.
//  - Uniform locations are checked against -1, never with >= 0: vitaGL hands
//    out locations derived from pointers, which are negative as GLint on Vita.
#pragma once

#if defined(RC_PLATFORM_VITA)

#include "pddi/pddi.h"
#include "pddi/pdditex.h"
#include "pddi/pddishad.h"
#include "pddi/pddidev.h"
#include "pddi/pddishadersrc.h"
#include "pddi/vita/vitatexcache.h"
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

class vitaTexture : public pddiTexture {
public:
    vitaTexture() = default;
    ~vitaTexture() override;

    int GetWidth() override { return width; }
    int GetHeight() override { return height; }
    int GetBpp() override { return bpp; }
    int GetAlphaDepth() override { return alphaDepth; }

    void SetData(int w, int h, int bpp, int alphaDepth, const void* rgba) override;
    void SetFilterMode(pddiFilterMode mode) override;
    void Bind(int unit) override;

    unsigned int GetGLHandle() const { return handle; }
    unsigned int GetNativeHandle() const override { return handle; }

    // RGBA8 colour storage for an FBO attachment.
    bool SetColourTargetStorage(int w, int h);

private:
    unsigned int handle = 0;
    int width = 0;
    int height = 0;
    int bpp = 0;
    int alphaDepth = 0;
    pddiFilterMode filterMode = PDDI_FILTER_NONE;
};

class vitaShader : public pddiBaseShader {
public:
    explicit vitaShader(const char* shaderType);
    ~vitaShader() override;

    const char* GetType() override { return type.c_str(); }

    void SetTexture(u32 param, pddiTexture* tex) override;
    void SetInt(u32, int) override {}
    void SetFloat(u32, float) override {}
    void SetColour(u32, pddiColour c) override { diffuse = c; }
    void SetInt(const char* param, int value) override;
    void SetFloat(const char* param, float value) override;
    void SetVector(const char* param, float x, float y, float z, float w) override;
    void SetMatrix(const char* param, const float* matrix4x4) override;

    void PreRender() override;
    void PostRender() override;

    bool IsValid() const { return program != 0; }

private:
    static constexpr s32 kMaxTextureSlots = 4;
    unsigned int program = 0;
    std::string type;
    pddiTexture* texSlots[kMaxTextureSlots] = {};
    pddiColour diffuse = pddiColour(255, 255, 255);

    std::unordered_map<std::string, float> floatParams;   // SetInt lands here too
    std::unordered_map<std::string, std::array<float, 4>> vectorParams;
    std::unordered_map<std::string, std::array<float, 16>> matrixParams;
    std::unordered_map<std::string, int> uniformLocations;

    int FindUniform(const std::string& name);
};

// Retained mesh storage. Attribute locations are fixed by the pddi shader
// contract (0 position, 1 colour, 2 uv, 3 texinfo) whatever the vertex format
// holds; an attribute the buffer lacks reads vitaGL's constant (0,0,0,1).
class vitaPrimBuffer : public pddiPrimBuffer {
public:
    explicit vitaPrimBuffer(const pddiPrimBufferDesc& desc);
    ~vitaPrimBuffer() override;

    void SetVertexData(const void* data, u32 count) override;
    void SetIndices(const u16* indices, u32 count) override;
    bool UpdateVertexRange(u32 first, const void* data, u32 count) override;
    u32 GetIndexCount() const override { return indexCount; }
    u32 GetVertexCount() const override { return vertexCount; }
    pddiPrimType GetPrimType() const override { return primType; }

    unsigned int GetVAO() const { return vao; }
    u32 GetVertexFormat() const { return vertexFormat; }

    // Texture-cache path: a second VAO whose UV attribute comes from a VBO of
    // atlas UVs, rebuilt when the vertices or the cache generation change.
    // 0 when this buffer cannot use the cache (no UV/texinfo, atlas full).
    // texOverride: map every vertex to the (tpage << 16 | cba) word instead of
    // its own texinfo; a change of word re-maps like a vertex upload does.
    unsigned int PrepareCacheVAO(VitaTexCache& cache, bool texOverride = false, u32 texOverrideWord = 0);

private:
    pddiPrimType primType;
    u32 vertexFormat;
    u32 vertexCount = 0;
    u32 indexCount = 0;
    u32 vertexCapacity = 0;
    u32 indexCapacity = 0;
    u32 stride = 0;
    unsigned int vao = 0;
    unsigned int vbo = 0;
    unsigned int ebo = 0;

    void SetupVertexAttribs();
    void UploadVertexBytes(const void* data, u32 count);

    // Flat texinfo emulation. The GLSL mesh shader declares tpage/CBA `flat`
    // (one value per triangle, from its last vertex); Cg on sceGxm has no flat,
    // so a vertex shared by triangles with different texture pages blends them
    // and decodes garbage texels (patterned, partly see-through skin on
    // hardware). For indexed triangle lists with texinfo, each triangle's three
    // vertices are given its last vertex's texinfo, duplicating shared vertices
    // where triangles disagree. Index positions do not move, so draw ranges stay
    // valid. The remap is kept so per-frame vertex updates (skinning) reuse it.
    bool NeedsFlatFix() const;
    void BuildFlatRemap(const u8* verts, u32 vcount, const u16* indices, u32 icount);
    void UploadRemapped(const u8* verts, u32 vcount);
    std::vector<u8> pendingVerts;   // vertex bytes waiting for SetIndices
    std::vector<u16> remapIndices;  // indices as uploaded (after the split)
    std::vector<u16> dupSource;     // appended vertex i -> source vertex
    std::vector<u8> remapScratch;   // UploadRemapped output, reused (skinned meshes upload every frame)
    std::vector<f32> outTexInfo;    // 2 floats per output vertex
    u32 remapSourceCount = 0;       // source vertex count the remap was built for
    bool remapValid = false;

    // Texture cache: CPU copy of the vertex bytes last uploaded (after the
    // flat-texinfo remap), and the atlas-UV VBO built from them.
    std::vector<u8> cpuVerts;
    u32 uploadSerial = 0;
    u32 uvOff = 0, tiOff = 0;
    unsigned int cacheVAO = 0, cacheUVVBO = 0;
    u32 cacheUVCapacity = 0;
    unsigned int cacheGen = 0;
    u32 cacheSerial = 0xFFFFFFFFu;
    bool cacheOK = false;
    bool cacheOverrideOn = false;
    u32 cacheOverrideWord = 0;
    std::vector<f32> cacheUV;
};

// Colour-only FBO (the title screen's glow / god-ray buffers). Depth targets
// exist only for shadow cascades, which are off on Vita, so they are refused.
class vitaRenderTarget : public pddiRenderTarget {
public:
    vitaRenderTarget(int width, int height, pddiRenderTargetFormat format);
    ~vitaRenderTarget() override;

    bool Resize(int width, int height) override;
    int GetWidth() const override { return width; }
    int GetHeight() const override { return height; }
    pddiTexture* GetTexture() const override { return texture; }
    pddiTexture* GetIdTexture() const override { return nullptr; }
    bool IsValid() const override { return valid; }
    unsigned int GetFramebuffer() const { return framebuffer; }

private:
    vitaTexture* texture = nullptr;
    unsigned int framebuffer = 0;
    int width = 0;
    int height = 0;
    pddiRenderTargetFormat format;
    bool valid = false;
};

// Fixed 960x544 display. The game asks for 1280x720; the Vita LCD is 960x544
// and every 2D/3D path reads the size back from GetWidth/GetHeight.
class vitaDisplay : public pddiDisplay {
public:
    vitaDisplay() = default;
    ~vitaDisplay() override;

    bool InitDisplay(const pddiDisplayInit& init) override;
    void SwapBuffers() override;
    int  GetWidth() override { return kWidth; }
    int  GetHeight() override { return kHeight; }
    bool ShouldClose() override { return false; }
    void PollEvents() override {}

    bool IsKeyDown(int) override { return false; }
    bool IsMouseButtonDown(int) override { return false; }
    void GetMousePosition(double& x, double& y) override { x = 0.0; y = 0.0; }

    void SetIcon(int, int, const unsigned char*) override {}

    int  GetVideoModeCount() override { return 0; }
    void GetVideoMode(int, pddiVideoMode&) override {}
    void SetFullscreen(bool) override {}
    bool IsFullscreen() override { return true; }
    void SetBorderless(bool) override {}
    bool IsBorderless() override { return false; }
    void SetResolution(int, int) override {}
    void SetVSync(bool enabled) override;
    bool IsVSyncEnabled() const { return vsync; }
    void SetMSAA(int) override {}
    int  GetMSAA() override { return 0; }
    void SetWindowPos(int, int) override {}
    void SetTitle(const char*) override {}
    void ShowCursor(bool) override {}
    void ClipCursor(bool) override {}
    void SetWndProc(pddiWndProc proc) override { wndProc = proc; }
    // Used by the autotest (pc/autotest.cpp) screenshot, a dev-only path.
    void AddOverlayCallback(OverlayCallback cb) override { overlays.push_back(cb); }
    void RenderOverlay() override { for (OverlayCallback cb : overlays) cb(); }
    bool ReadBackBuffer(std::vector<unsigned char>& rgb, int& width, int& height) override;

    static constexpr int kWidth = 960;
    static constexpr int kHeight = 544;

private:
    bool initialised = false;
    bool vsync = true;
    pddiWndProc wndProc;
    std::vector<OverlayCallback> overlays;
};

class vitaContext : public pddiRenderContext {
public:
    explicit vitaContext(vitaDisplay* disp);
    ~vitaContext() override;

    void BeginFrame() override;
    void EndFrame() override;

    void SetCameraAspect(float aspect) override { cameraAspect = aspect; }
    float GetCameraAspect() const override { return cameraAspect; }

    void SetClearColour(pddiColour c) override { clearColour = c; }
    void Clear(int flags) override;

    void SetProjectionMatrix(const Mat4& m) override { projection = m; }
    void SetViewMatrix(const Mat4& m) override { viewMatrix = m; }
    void SetWorldMatrix(const Mat4& m) override { worldMatrix = m; }
    const Mat4& GetWorldMatrix() const override { return worldMatrix; }
    const Mat4& GetViewMatrix() const override { return viewMatrix; }
    const Mat4& GetProjectionMatrix() const override { return projection; }

    void SetWorldMirror(bool enable) override {
        if (worldMirror == enable) return;
        worldMirror = enable;
        stateDirty = true;
    }
    bool GetWorldMirror() const override { return worldMirror; }

    void SetCullMode(pddiCullMode mode) override;
    void EnableZBuffer(bool enable) override;
    void SetBlendMode(pddiBlendMode mode) override;
    void SetDepthClamp(bool) override {}        // no depth clamp in sceGxm
    void SetPolygonOffset(bool enable, f32 factor = 0.0f, f32 units = 0.0f) override;
    void SetScissor(int x, int y, int w, int h) override;
    void SetMultisampleEnabled(bool) override {}
    void ResolveForOverlayPass() override {}

    pddiRenderTarget* CreateRenderTarget(int width, int height,
                                          pddiRenderTargetFormat format,
                                          bool withInstanceId = false) override;
    bool SetRenderTarget(pddiRenderTarget* target) override;

    void DrawFilledCircle(pddiBaseShader* shader, float centerX, float centerY,
                          float radiusX, float radiusY,
                          float u0, float v0, float u1, float v1, int segments) override;
    void DrawCircle(pddiBaseShader* shader, float centerX, float centerY,
                    float radiusX, float radiusY, float thickness,
                    float u0, float v0, float u1, float v1, int segments) override;
    void DrawQuad(pddiBaseShader* shader, float x, float y, float w, float h,
                  float u0, float v0, float u1, float v1) override;
    void DrawQuadBatch(pddiTexture* tex, pddiBlendMode blend,
                       const pddiBatchVertex* verts, s32 vertCount) override;
    void DrawPrimBuffer(pddiPrimBuffer* buffer, u32 indexOffset = 0, u32 indexCount = 0) override;
    void DrawGouraudQuad(float x0, float y0, float r0, float g0, float b0, float a0,
                         float x1, float y1, float r1, float g1, float b1, float a1,
                         float x2, float y2, float r2, float g2, float b2, float a2,
                         float x3, float y3, float r3, float g3, float b3, float a3) override;

    void SetTexture(pddiTexture* tex) override { currentTexture = tex; }
    void SetVRAMHandle(u32 handle) override { vramHandle = handle; }
    void SetTexInfoOverride(bool enabled, u32 texInfoWord) override {
        texInfoOverrideEnabled = enabled;
        texInfoOverrideWord = texInfoWord;
    }

    u32  CreateVRAMTexture(int w, int h, const u16* data) override;
    void DestroyVRAMTexture(u32 handle) override;
    void UpdateVRAMTexture(u32 handle, int w, int h, const u16* data) override;
    void UpdateVRAMTextureRect(u32 handle, int x, int y, int w, int h,
                               int srcPitchTexels, const u16* data) override;

    void SetRealTextureMode(bool enabled) override { realTextureModeEnabled = enabled; }
    bool IsRealTextureModeEnabled() const override { return realTextureModeEnabled; }
    void SetRealTextureRect(float offsetX, float offsetY, float sizeX, float sizeY) override {
        realTexOffsetX = offsetX; realTexOffsetY = offsetY;
        realTexSizeX = sizeX; realTexSizeY = sizeY;
    }

    // Shadows: compiled out on Vita (see the file comment).
    void SetShadowCasterPass(bool enable, const Mat4&) override { shadowCasterPassActive = enable; }
    void SetReceiveShadows(bool) override {}
    void SetShadowCascades(pddiTexture* const*, const Mat4*, const float*, const float*,
                           pddiTexture* const*, int) override {}
    void SetCameraWorldPos(float, float, float) override {}
    void SetShadowLightDirection(float, float, float) override {}
    void SetShadowDebugMode(int) override {}
    void SetShadowCasterInstanceId(u32) override {}
    void SetShadowReceiverInstanceId(u32) override {}
    void ClearShadowCasterIdTarget() override {}

private:
    vitaDisplay* display;
    float cameraAspect = 0.0f;
    pddiColour clearColour;
    Mat4 projection;
    Mat4 viewMatrix;
    Mat4 worldMatrix;
    pddiTexture* currentTexture = nullptr;
    u32 vramHandle = 0;
    bool texInfoOverrideEnabled = false;
    u32 texInfoOverrideWord = 0;
    bool realTextureModeEnabled = false;
    float realTexOffsetX = 0.0f, realTexOffsetY = 0.0f, realTexSizeX = 1.0f, realTexSizeY = 1.0f;
    bool shadowCasterPassActive = false;

    unsigned int quadVAO = 0, quadVBO = 0;
    unsigned int gouraudVAO = 0, gouraudVBO = 0, gouraudProgram = 0;
    int gouraudUProj = -1;
    unsigned int batchVAO = 0, batchVBO = 0, batchProgram = 0;
    int batchUProj = -1, batchUTex = -1;
    size_t batchVBOCapacityBytes = 0;

    unsigned int program3D = 0;
    struct Prog3DUniforms {
        int mvp = -1, alphaScale = -1, useZeroTexelKey = -1, hasVRAM = -1,
            texInfoOverrideEnabled = -1, texInfoOverride = -1, vram = -1,
            realTextureMode = -1, realTex = -1, realTexOffset = -1, realTexSize = -1, debugMode = -1;
    } u3D;
    // Last values written to program3D. vitaGL keeps uniform values in the
    // program's CPU-side buffer and copies the whole buffer per draw, so a
    // skipped glUniform saves the call overhead on core 0, not GPU time.
    struct Prog3DCache {
        float alphaScale = -1.0f;
        float useZeroTexelKey = -1.0f;
        float texInfoOverrideEnabled = -1.0f;
        float tpage = -2.0f;
        float cba = -2.0f;
        float hasVRAM = -1.0f;
        float realTextureMode = -1.0f;
        float debugMode = -1.0f;
    } prog3DCache;
    // Test view "notex": mesh vertex shader + vertex-colour-only fragment
    // shader. Linked on first use, so normal play never pays its compile.
    unsigned int programFlat = 0;
    // Texture-cache mesh program (vitatexcache.h): one atlas read per pixel.
    unsigned int programCache = 0;
    int uCacheMVP = -1, uCacheAlphaScale = -1, uCacheZeroKey = -1, uCacheAtlas = -1;
    bool programFlatTried = false;
    int uFlatMVP = -1, uFlatAlphaScale = -1;

    vitaRenderTarget* activeRenderTarget = nullptr;
    int scissor[4] = { 0, 0, vitaDisplay::kWidth, vitaDisplay::kHeight };

    bool worldMirror = false;
    pddiCullMode cachedCullMode = PDDI_CULL_NONE;
    bool cachedZBuffer = false;
    pddiBlendMode cachedBlendMode = PDDI_BLEND_NONE;
    bool stateDirty = true;
    bool polyOffsetOverride = false;
    f32 polyOffsetFactor = 0.0f;
    f32 polyOffsetUnits = 0.0f;

    void InitQuadMesh();
    void InitGouraudMesh();
    void InitBatchMesh();
    void Init3DShader();
    void ApplyPolygonOffsetForBlend(bool blended);
};

class vitaDevice : public pddiDevice {
public:
    pddiDisplay* NewDisplay() override;
    pddiRenderContext* NewRenderContext(pddiDisplay* display) override;
    pddiGamepad* NewGamepad() override;
    pddiTexture* NewTexture() override;
    pddiPrimBuffer* NewPrimBuffer(const pddiPrimBufferDesc& desc) override;
    pddiBaseShader* NewShader(const char* type) override;
};

#endif // RC_PLATFORM_VITA
