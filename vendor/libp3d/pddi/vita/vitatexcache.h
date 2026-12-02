#pragma once
// PSX texture cache for the Vita mesh path.
//
// Why: the "mesh" Cg shader decodes PSX VRAM per pixel (page/CLUT address
// maths in emulated integer arithmetic, then two dependent texture reads).
// Hardware A/B on 2026-11-28 (hub, 36 draws/frame): 14 fps with the decode,
// 60 fps with vertex colour only (GPU 57 ms -> 4.5 ms per frame). [GPU-bound]
//
// What: each (texture page, CLUT, UV rectangle) a mesh uses is decoded once on
// the CPU from a shadow copy of PSX VRAM into an RGBA8 atlas. Mesh UVs are
// rewritten to atlas coordinates when the vertices are uploaded, so the
// fragment shader does one texture read straight from a varying (a read the
// SGX can issue before the shader runs) and no address maths.
//
// Invalidation: VRAM writes (UpdateVRAMTextureRect) mark the entries whose page
// texels or CLUT row they overlap; those are re-decoded in place before the
// next cached draw, so UVs already uploaded stay valid. When the atlas is full
// it is reset (generation++), and every buffer re-maps its UVs on next draw.

#if defined(RC_PLATFORM_VITA)

#include "pddi/pddi.h"
#include <unordered_map>
#include <vector>

class VitaTexCache {
public:
    static constexpr int kAtlasW = 1024;
    static constexpr int kAtlasH = 1024;

    bool Init();
    bool Ready() const { return atlasTex != 0; }
    unsigned int AtlasTexture() const { return atlasTex; }
    unsigned int Generation() const { return generation; }

    // Shadow copies of the game's PSX VRAM textures (1024x512, 16-bit words).
    void OnCreate(u32 handle, int w, int h, const u16* data);
    void OnDestroy(u32 handle);
    void OnUpdateFull(u32 handle, int w, int h, const u16* data);
    // False when the rect matched the shadow byte for byte (nothing to upload).
    bool OnUpdateRect(u32 handle, int x, int y, int w, int h, int srcPitchTexels, const u16* data);

    // Selects the VRAM texture the following draws decode from. False when no
    // shadow exists for it (the caller then draws with the decode shader).
    bool Bind(u32 handle);

    // Writes 2 floats per vertex (atlas UV) into outUV. False when the atlas
    // has no room for this buffer's rectangles. With useOverride, every vertex
    // samples (overrideTpage, overrideCba) instead of its own texinfo, the way
    // the decode shader treats uTexInfoOverride (weffect CLUT animation).
    bool MapVertices(const u8* verts, u32 count, u32 stride, u32 uvOff, u32 tiOff, float* outUV,
                     bool useOverride = false, int overrideTpage = -1, int overrideCba = 0);

    void Reset(const char* why);
    // Dev-only (autotest): raw dump of the bound VRAM shadow (int w, int h,
    // then w*h little-endian u16) to path, and the atlas (1024x1024 RGBA8) to
    // path + ".atlas".
    void DumpBound(const char* path) const;
    void FlushDirty();

    // Per-second counters for the [perf] line.
    void CountUvRebuild() { ++uvRebuilds; }
    void CountFallback() { ++fallbackDraws; }
    void CountCachedDraw() { ++cachedDraws; }
    void FormatStats(char* out, size_t size, unsigned int frames);
    void ResetStats();

private:
    struct Shadow {
        int w = 0, h = 0;
        std::vector<u16> words;
    };
    struct Entry {
        int tpage = 0, cba = 0;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // inclusive texel rect inside the page
        int ax = 0, ay = 0;                     // atlas position
        bool dirty = false;
        int dirtyR0 = 0, dirtyR1 = 0;          // rows to re-decode, relative to y0
    };
    struct Shelf {
        int y = 0, h = 0, x = 0;
    };

    bool Allocate(int w, int h, int& ax, int& ay);
    // Rows r0..r1 of the entry (relative to y0); r1 < 0 means through the last row.
    void Decode(const Entry& e, int r0 = 0, int r1 = -1);
    void MarkRows(Entry& e, int r0, int r1);
    void MarkIfOverlaps(Entry& e, int x, int y, int w, int h);
    bool ApplyRow(u32 handle, int dy, int x0, u16* dst, const u16* src, int n);

    unsigned int atlasTex = 0;
    unsigned int generation = 1;
    u32 boundHandle = 0;
    Shadow* bound = nullptr;
    // The VRAM texture the atlas entries were decoded from. GL reuses texture
    // names, so a destroyed-then-created VRAM texture can come back under the
    // same handle with other contents; any change of source must reset.
    u32 entriesHandle = 0;
    std::unordered_map<u32, Shadow> shadows;

    std::vector<Entry> entries;
    std::unordered_map<unsigned long long, int> entryOf;
    std::vector<Shelf> shelves;
    int nextShelfY = 0;
    int usedTexels = 0;
    unsigned int dirtyCount = 0;
    float whiteU = 0.0f, whiteV = 0.0f;
    u32* pixels = nullptr;   // atlas texture memory (vglGetTexDataPointer)

    unsigned int decodes = 0, decodedTexels = 0, resets = 0, uvRebuilds = 0;
    unsigned int fallbackDraws = 0, cachedDraws = 0;
};

#endif // RC_PLATFORM_VITA
