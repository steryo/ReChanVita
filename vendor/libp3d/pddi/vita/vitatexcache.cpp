// Vita only. See vitatexcache.h for the why.
#if defined(RC_PLATFORM_VITA)

#include "pddi/vita/vitatexcache.h"

#include <vitaGL.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <cstring>

__attribute__((format(printf, 1, 2)))
static void LogCache(const char* fmt, ...) {
    FILE* f = std::fopen("pddi_vita.log", "a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fclose(f);
}

// PSX texture page / CLUT fields, decoded exactly as the "mesh" shader does
// (VramTexel in shadersrc_vita.cpp), so cached and uncached draws match.
static inline int PageX(int tpage)  { return (tpage & 15) * 64; }
static inline int PageY(int tpage)  { return ((tpage >> 4) & 1) * 256; }
static inline int Depth(int tpage)  { return (tpage >> 7) & 3; }      // 0 4bpp, 1 8bpp, 2/3 16bpp
static inline int ClutX(int cba)    { return (cba & 63) * 16; }
static inline int ClutY(int cba)    { return (cba >> 6) & 511; }

// Key flags in the atlas alpha (read by the "meshcache" fragment shader):
// 255 none, 191 magenta, 128 zero texel, 64 both.
static inline u32 PackTexel(u16 colour, bool zeroTexel) {
    const u32 r = colour & 31, g = (colour >> 5) & 31, b = (colour >> 10) & 31;
    const bool magenta = (colour & 0x7FFF) == 0x7C1F;
    const u32 a = magenta ? (zeroTexel ? 64u : 191u) : (zeroTexel ? 128u : 255u);
    // 5 -> 8 bit by bit replication: within 1/255 of the shader's c / 31.
    return ((r << 3) | (r >> 2)) | (((g << 3) | (g >> 2)) << 8) |
           (((b << 3) | (b >> 2)) << 16) | (a << 24);
}

bool VitaTexCache::Init() {
    if (atlasTex) return true;
    const float before = vglMemFree(VGL_MEM_VRAM) / 1048576.0f;
    glGenTextures(1, &atlasTex);
    glBindTexture(GL_TEXTURE_2D, atlasTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasW, kAtlasH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Decoded texels are written straight into the texture's memory, never
    // with glTexSubImage2D: vitaGL copies the WHOLE texture to a new block
    // when a sub-image update hits a texture the GPU used in the last frames
    // (textures.c, copy-on-write), i.e. 4 MiB per decode here. Direct writes
    // may let a frame still in flight see a texel one frame early: harmless.
    // Linear layout, stride ALIGN(1024, 8) * 4 bytes, bytes R,G,B,A.
    pixels = static_cast<u32*>(vglGetTexDataPointer(GL_TEXTURE_2D));
    glBindTexture(GL_TEXTURE_2D, 0);
    if (!pixels) {
        LogCache("[gpu] texcache: vglGetTexDataPointer returned NULL, cache disabled");
        glDeleteTextures(1, &atlasTex);
        atlasTex = 0;
        return false;
    }
    const float after = vglMemFree(VGL_MEM_VRAM) / 1048576.0f;
    // 4 MiB. If CDRAM had no room vitaGL placed it in main RAM: slower GPU
    // reads, still one read per pixel instead of the decode.
    LogCache("[mem][VMEM-bound] texcache atlas %dx%d RGBA8 (%.1f MiB) in %s, CDRAM free %.1f -> %.1f MiB",
             kAtlasW, kAtlasH, kAtlasW * kAtlasH * 4 / 1048576.0f,
             (before - after) > 3.0f ? "CDRAM" : "main RAM (CDRAM full)", before, after);
    Reset("init");
    return true;
}

void VitaTexCache::Reset(const char* why) {
    entries.clear();
    entryOf.clear();
    shelves.clear();
    nextShelfY = 0;
    usedTexels = 0;
    dirtyCount = 0;
    ++generation;
    if (std::strcmp(why, "init") != 0) ++resets;

    // A white texel with no key flags at (0,0): untextured vertices (tpage < 0)
    // sample it, so the shader needs no branch for them.
    int ax = 0, ay = 0;
    Allocate(2, 2, ax, ay);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) pixels[(size_t)(ay + y) * kAtlasW + ax + x] = 0xFFFFFFFFu;
    whiteU = (ax + 0.5f) / kAtlasW;
    whiteV = (ay + 0.5f) / kAtlasH;

    static unsigned int s_resetLogs = 0;
    if (std::strcmp(why, "init") != 0 && s_resetLogs < 32) {
        ++s_resetLogs;
        LogCache("[gpu] texcache reset (%s), generation %u", why, generation);
    }
}

// Shelf packer: rows of similar height, filled left to right.
bool VitaTexCache::Allocate(int w, int h, int& ax, int& ay) {
    for (Shelf& s : shelves) {
        if (h <= s.h && h * 2 > s.h && s.x + w <= kAtlasW) {
            ax = s.x;
            ay = s.y;
            s.x += w;
            usedTexels += w * h;
            return true;
        }
    }
    if (nextShelfY + h > kAtlasH || w > kAtlasW) return false;
    Shelf s;
    s.y = nextShelfY;
    s.h = h;
    s.x = w;
    shelves.push_back(s);
    nextShelfY += h;
    ax = 0;
    ay = s.y;
    usedTexels += w * h;
    return true;
}

void VitaTexCache::OnCreate(u32 handle, int w, int h, const u16* data) {
    Shadow& s = shadows[handle];
    s.w = w;
    s.h = h;
    s.words.assign((size_t)w * h, 0);
    if (data) std::memcpy(s.words.data(), data, (size_t)w * h * sizeof(u16));
    if (handle == boundHandle) bound = &s;
    // New contents under a handle the atlas was decoded from: every entry is
    // stale. (Seen as wrong textures after scene changes: GL hands the next
    // VRAM texture the name of the one just deleted.)
    if (handle == entriesHandle && !entries.empty()) {
        Reset("VRAM texture re-created");
    }
}

void VitaTexCache::OnDestroy(u32 handle) {
    shadows.erase(handle);
    if (handle == boundHandle) {
        boundHandle = 0;
        bound = nullptr;
    }
    if (handle == entriesHandle) {
        if (!entries.empty()) Reset("VRAM texture destroyed");
        entriesHandle = 0;
    }
}

// The game re-sends the whole 1 MiB VRAM every frame while a flipbook
// animates. Marking every entry dirty would re-decode the atlas each frame, so
// compare row by row against the shadow and invalidate only what changed.
// Copies one VRAM row span (n words at x0 on row dy) into the shadow and
// dirties the entries that read words which changed. Compared in 16-word
// blocks aligned to VRAM x, i.e. one 4bpp CLUT each: a palette write whose
// first and last changed colours are far apart no longer dirties every CLUT
// in between. False when nothing changed.
bool VitaTexCache::ApplyRow(u32 handle, int dy, int x0, u16* dst, const u16* src, int n) {
    if (std::memcmp(dst, src, (size_t)n * sizeof(u16)) == 0) return false;
    const bool mark = (handle == boundHandle);
    const int xEnd = x0 + n;
    int runStart = -1;
    auto flush = [&](int runEnd) {
        if (mark) {
            for (Entry& e : entries) MarkIfOverlaps(e, runStart, dy, runEnd - runStart, 1);
        }
        runStart = -1;
    };
    for (int x = x0; x < xEnd;) {
        const int blockEnd = std::min(xEnd, (x & ~15) + 16);
        const size_t off = (size_t)(x - x0), len = (size_t)(blockEnd - x);
        if (std::memcmp(dst + off, src + off, len * sizeof(u16)) != 0) {
            std::memcpy(dst + off, src + off, len * sizeof(u16));
            if (runStart < 0) runStart = x;
        } else if (runStart >= 0) {
            flush(x);
        }
        x = blockEnd;
    }
    if (runStart >= 0) flush(xEnd);
    return true;
}

void VitaTexCache::OnUpdateFull(u32 handle, int w, int h, const u16* data) {
    auto it = shadows.find(handle);
    if (it == shadows.end() || it->second.w != w || it->second.h != h || !data) {
        OnCreate(handle, w, h, data);
        if (handle == boundHandle) {
            for (Entry& e : entries) MarkRows(e, 0, e.y1 - e.y0);
        }
        return;
    }
    Shadow& s = it->second;
    for (int y = 0; y < h; ++y) {
        ApplyRow(handle, y, 0, &s.words[(size_t)y * w], data + (size_t)y * w, w);
    }
}

// Row-granular invalidation. Why: palette rows and animated texels often sit
// inside a texture page next to the texels a mesh uses, and an entry's rect is
// the bounding box of its UVs, so it covers them too. Re-decoding the whole
// entry for a one-row write re-decoded almost the whole atlas every logic tick
// where several water surfaces animate (hardware: ~330 decodes, 450k texels
// per tick, submit 31 ms, 22 fps) [CPU-bound]. A write into the entry's texels
// now re-decodes only the rows it touched; a write to its CLUT still changes
// every texel, so that re-decodes all rows.
void VitaTexCache::MarkRows(Entry& e, int r0, int r1) {
    if (!e.dirty) {
        e.dirty = true;
        e.dirtyR0 = r0;
        e.dirtyR1 = r1;
        ++dirtyCount;
        return;
    }
    e.dirtyR0 = std::min(e.dirtyR0, r0);
    e.dirtyR1 = std::max(e.dirtyR1, r1);
}

void VitaTexCache::MarkIfOverlaps(Entry& e, int x, int y, int w, int h) {
    auto hit = [&](int rx0, int ry0, int rx1, int ry1) {
        return rx0 < x + w && x <= rx1 && ry0 < y + h && y <= ry1;
    };
    const int depth = Depth(e.tpage);
    if (depth < 2) {
        const int cx = ClutX(e.cba), cy = ClutY(e.cba);
        if (hit(cx, cy, cx + (depth == 0 ? 15 : 255), cy)) {
            MarkRows(e, 0, e.y1 - e.y0);
            return;
        }
    }
    const int shift = depth == 0 ? 2 : (depth == 1 ? 1 : 0);
    const int px = PageX(e.tpage), py = PageY(e.tpage);
    const int top = py + e.y0, bottom = py + e.y1;
    if (!hit(px + (e.x0 >> shift), top, px + (e.x1 >> shift), bottom)) return;
    MarkRows(e, std::max(y, top) - top, std::min(y + h - 1, bottom) - top);
}

bool VitaTexCache::OnUpdateRect(u32 handle, int x, int y, int w, int h, int srcPitchTexels, const u16* data) {
    auto it = shadows.find(handle);
    if (it == shadows.end() || !data) return true;
    Shadow& s = it->second;
    // Diff against the shadow and dirty only the entries whose texels really
    // changed. Why: every water/ripple effect in the sewers re-uploads its
    // 256-entry palette row (PaletteData::TransferVram) right before it draws,
    // several times a frame, mostly with the same bytes. Marking every entry
    // whose CLUT sits on that row re-decoded the whole atlas ~9 times a frame
    // (hardware: ~2700 decodes, 3.5M texels per frame, submit 260 ms, 3 fps)
    // [CPU-bound].
    bool changed = false;
    for (int row = 0; row < h; ++row) {
        const int dy = y + row;
        if (dy < 0 || dy >= s.h) continue;
        const int x0 = std::max(x, 0), x1 = std::min(x + w, s.w);
        if (x1 <= x0) continue;
        if (ApplyRow(handle, dy, x0, &s.words[(size_t)dy * s.w + x0],
                     data + (size_t)row * srcPitchTexels + (x0 - x), x1 - x0)) {
            changed = true;
        }
    }
    return changed;
}

bool VitaTexCache::Bind(u32 handle) {
    if (handle == boundHandle && bound) return true;
    auto it = shadows.find(handle);
    if (it == shadows.end() || it->second.w < 1024 || it->second.h < 512) return false;
    boundHandle = handle;
    bound = &it->second;
    // Entries decoded from another VRAM texture (or from a deleted one whose
    // handle GL has since reused) must not be served for this one.
    if (handle != entriesHandle) {
        if (!entries.empty()) Reset("VRAM texture changed");
        entriesHandle = handle;
    }
    return true;
}

void VitaTexCache::Decode(const Entry& e, int r0, int r1) {
    const int w = e.x1 - e.x0 + 1;
    if (r1 < 0) r1 = e.y1 - e.y0;
    const int rows = r1 - r0 + 1;
    const u16* vram = bound->words.data();
    auto word = [vram](int x, int y) { return vram[(size_t)(y & 511) * 1024 + (x & 1023)]; };
    const int depth = Depth(e.tpage);
    const int px = PageX(e.tpage), py = PageY(e.tpage);
    const int cx = ClutX(e.cba), cy = ClutY(e.cba);

    // Palette-indexed pages: pack the 16/256 CLUT colours once, then each
    // texel is one table read. Why: palette-animated surfaces (sewer water)
    // re-decode ~150k texels per logic tick; the per-texel PackTexel and
    // wrapped VRAM reads made those frames 6-9 ms heavier [CPU-bound]. Same
    // texels as before: pal[i] is exactly what the old loop computed for idx i.
    if (depth == 0 || (depth == 1 && w * rows >= 256)) {
        const int n = depth == 0 ? 16 : 256;
        u32 pal[256];
        for (int i = 0; i < n; ++i) pal[i] = PackTexel(word(cx + i, cy), i == 0);
        for (int v = r0; v <= r1; ++v) {
            const u16* row = vram + (size_t)((py + e.y0 + v) & 511) * 1024;
            u32* out = pixels + (size_t)(e.ay + v) * kAtlasW + e.ax;
            if (depth == 0) {
                for (int u = 0; u < w; ++u) {
                    const int tx = e.x0 + u;
                    out[u] = pal[(row[(px + (tx >> 2)) & 1023] >> ((tx & 3) * 4)) & 15];
                }
            } else {
                for (int u = 0; u < w; ++u) {
                    const int tx = e.x0 + u;
                    const u16 wd = row[(px + (tx >> 1)) & 1023];
                    out[u] = pal[(tx & 1) ? (wd >> 8) : (wd & 255)];
                }
            }
        }
        ++decodes;
        decodedTexels += (unsigned int)(w * rows);
        return;
    }

    for (int v = r0; v <= r1; ++v) {
        const int ty = py + e.y0 + v;
        u32* out = pixels + (size_t)(e.ay + v) * kAtlasW + e.ax;
        for (int u = 0; u < w; ++u) {
            const int tx = e.x0 + u;
            if (depth == 1) {
                const u16 wd = word(px + (tx >> 1), ty);
                const int idx = (tx & 1) ? (wd >> 8) : (wd & 255);
                out[u] = PackTexel(word(cx + idx, cy), idx == 0);
            } else {
                const u16 wd = word(px + tx, ty);
                out[u] = PackTexel(wd, wd == 0);
            }
        }
    }
    ++decodes;
    decodedTexels += (unsigned int)(w * rows);
}

void VitaTexCache::FlushDirty() {
    if (!dirtyCount || !bound) return;
    for (Entry& e : entries) {
        if (!e.dirty) continue;
        e.dirty = false;
        Decode(e, e.dirtyR0, e.dirtyR1);
    }
    dirtyCount = 0;
}

bool VitaTexCache::MapVertices(const u8* verts, u32 count, u32 stride, u32 uvOff, u32 tiOff, float* outUV,
                               bool useOverride, int overrideTpage, int overrideCba) {
    if (!bound) return false;

    // Pass 1: one rectangle per (tpage, cba) this buffer uses.
    struct Group { int tpage, cba, x0, y0, x1, y1, entry; };
    Group groups[64];
    int groupCount = 0, last = -1;
    std::vector<signed char> groupOf(count, -1);
    for (u32 i = 0; i < count; ++i) {
        float ti[2], uv[2];
        std::memcpy(ti, verts + (size_t)i * stride + tiOff, sizeof(ti));
        std::memcpy(uv, verts + (size_t)i * stride + uvOff, sizeof(uv));
        const int tpage = useOverride ? overrideTpage : (int)std::floor(ti[0] + 0.5f);
        if (tpage < 0) continue;                       // untextured: white texel
        const int cba = useOverride ? overrideCba : (int)std::floor(ti[1] + 0.5f);
        const int u = std::min(std::max((int)std::floor(uv[0]), 0), 255);
        const int v = std::min(std::max((int)std::floor(uv[1]), 0), 255);
        int g = (last >= 0 && groups[last].tpage == tpage && groups[last].cba == cba) ? last : -1;
        for (int k = 0; g < 0 && k < groupCount; ++k) {
            if (groups[k].tpage == tpage && groups[k].cba == cba) g = k;
        }
        if (g < 0) {
            if (groupCount == 64) return false;        // pathological buffer: let it use the decode shader
            g = groupCount++;
            groups[g] = { tpage, cba, u, v, u, v, -1 };
        } else {
            Group& gr = groups[g];
            gr.x0 = std::min(gr.x0, u); gr.x1 = std::max(gr.x1, u);
            gr.y0 = std::min(gr.y0, v); gr.y1 = std::max(gr.y1, v);
        }
        groupOf[i] = (signed char)g;
        last = g;
    }

    // Pass 2: find or decode an atlas entry per group.
    for (int k = 0; k < groupCount; ++k) {
        Group& g = groups[k];
        const unsigned long long key =
            ((unsigned long long)(g.tpage & 0xFFFF) << 48) | ((unsigned long long)(g.cba & 0xFFFF) << 32) |
            ((unsigned long long)g.x0 << 24) | ((unsigned long long)g.y0 << 16) |
            ((unsigned long long)g.x1 << 8) | (unsigned long long)g.y1;
        auto it = entryOf.find(key);
        if (it != entryOf.end()) {
            g.entry = it->second;
            continue;
        }
        Entry e;
        e.tpage = g.tpage; e.cba = g.cba;
        e.x0 = g.x0; e.y0 = g.y0; e.x1 = g.x1; e.y1 = g.y1;
        if (!Allocate(g.x1 - g.x0 + 1, g.y1 - g.y0 + 1, e.ax, e.ay)) return false;
        Decode(e);
        g.entry = (int)entries.size();
        entries.push_back(e);
        entryOf.emplace(key, g.entry);
    }

    // Pass 3: atlas UVs. Entry origin minus rect origin is an integer, so
    // floor(atlas texel) == entry origin + floor(PSX uv): same texel as the
    // decode shader's floor(uv).
    //
    // kEdgeBias: along a triangle edge where the PSX UV is constant (the left
    // or top edge of a UV island, u == x0), the GPU's interpolation lands a
    // hair either side of x0, and floor() then reads texel x0-1 for about
    // half the edge pixels: a neighbouring island's texel or another atlas
    // entry's (the shelf packer leaves no gap). PSX hardware reads x0 there.
    // 1/64 texel lifts those values back to x0; inside a triangle it moves a
    // texel boundary by 1/64 of a texel. The decode shader adds the same bias.
    static constexpr float kEdgeBias = 1.0f / 64.0f;
    for (u32 i = 0; i < count; ++i) {
        const int g = groupOf[i];
        if (g < 0) {
            outUV[i * 2] = whiteU;
            outUV[i * 2 + 1] = whiteV;
            continue;
        }
        float uv[2];
        std::memcpy(uv, verts + (size_t)i * stride + uvOff, sizeof(uv));
        const Entry& e = entries[groups[g].entry];
        const float u = std::min(std::max(uv[0], 0.0f), 255.999f - kEdgeBias) + kEdgeBias;
        const float v = std::min(std::max(uv[1], 0.0f), 255.999f - kEdgeBias) + kEdgeBias;
        outUV[i * 2] = (e.ax - e.x0 + u) / (float)kAtlasW;
        outUV[i * 2 + 1] = (e.ay - e.y0 + v) / (float)kAtlasH;
    }
    return true;
}

void VitaTexCache::FormatStats(char* out, size_t size, unsigned int frames) {
    const unsigned int f = frames ? frames : 1;
    std::snprintf(out, size,
                  " | texcache %u entries, atlas %d%%, %u decodes (%u texels), %u resets, %u uv rebuilds, %u/%u draws/frame cached/fallback",
                  (unsigned)entries.size(), (int)(usedTexels * 100.0 / (kAtlasW * kAtlasH)),
                  decodes, decodedTexels, resets, uvRebuilds, cachedDraws / f, fallbackDraws / f);
}

void VitaTexCache::DumpBound(const char* path) const {
    if (!bound) {
        LogCache("[texcache] dump: no VRAM texture bound");
        return;
    }
    if (FILE* f = std::fopen(path, "wb")) {
        std::fwrite(&bound->w, sizeof(int), 1, f);
        std::fwrite(&bound->h, sizeof(int), 1, f);
        std::fwrite(bound->words.data(), sizeof(u16), bound->words.size(), f);
        std::fclose(f);
    }
    std::string atlasPath = std::string(path) + ".atlas";
    if (pixels) {
        if (FILE* f = std::fopen(atlasPath.c_str(), "wb")) {
            std::fwrite(pixels, sizeof(u32), (size_t)kAtlasW * kAtlasH, f);
            std::fclose(f);
        }
    }
    const std::string listPath = std::string(path) + ".entries.txt";
    if (FILE* f = std::fopen(listPath.c_str(), "w")) {
        std::fprintf(f, "# tpage cba x0 y0 x1 y1 ax ay (page texel rect inclusive, atlas pos)\n");
        for (const Entry& e : entries) {
            std::fprintf(f, "%d %d %d %d %d %d %d %d\n", e.tpage, e.cba, e.x0, e.y0, e.x1, e.y1, e.ax, e.ay);
        }
        std::fclose(f);
    }
    LogCache("[texcache] dumped VRAM %dx%d to %s, %u entries", bound->w, bound->h, path, (unsigned)entries.size());
}

void VitaTexCache::ResetStats() {
    decodes = decodedTexels = resets = uvRebuilds = fallbackDraws = cachedDraws = 0;
}

#endif // RC_PLATFORM_VITA
