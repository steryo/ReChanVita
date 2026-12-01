#pragma once
// Main-thread CPU split for the once-a-second [perf] line (vitaglrender.cpp).
//
// Why: in levels the main thread takes 20-24 ms per frame (hub 15-16 ms) while
// the GPU waits ~0.2 ms (2026-11-28 hardware logs) [CPU-bound]. The total alone
// does not say whether game logic, scene build/draw submission, or the texture
// cache's per-upload UV remap is the cost.

#if defined(RC_PLATFORM_VITA)

unsigned long long VitaPerfNowUs();
// One frame's fixed-step game logic: its duration and how many steps ran.
void VitaPerfLogic(unsigned long long us, int steps);
// Start of scene build + draw submission; the span ends when SwapBuffers starts.
void VitaPerfDrawBegin();

// Zones inside "draw", per frame. They nest (blockbuild and flatfix run inside
// blocks, submit inside everything), so they do not add up.
enum VitaPerfZone {
    kVitaZoneBlocks = 0,   // world block draws (Block::Draw)
    kVitaZoneBlockBuild,   // CPU rebuild of a block's triangles from PSX packets
    kVitaZoneEntities,     // characters, pickups, movers (DrawEntityList)
    kVitaZoneFlatFix,      // vitaGL flat-texinfo vertex split (BuildFlatRemap/UploadRemapped)
    kVitaZoneSubmit,       // vitaContext::DrawPrimBuffer
    kVitaZoneSkin,         // CPU skinning + per-vertex lighting of characters (model.cpp)
    kVitaZoneLightFind,    // light volume / radial light search per model (DoModelLighting)
    kVitaZoneCount
};
void VitaPerfZoneAdd(int zone, unsigned long long us);
struct VitaPerfScope {
    int zone;
    unsigned long long t0;
    explicit VitaPerfScope(int z) : zone(z), t0(VitaPerfNowUs()) {}
    ~VitaPerfScope() { VitaPerfZoneAdd(zone, VitaPerfNowUs() - t0); }
};

// Counters game code fills for the [perf] line. The cache* totals describe the
// live block caches and are not reset per window; the rest are per window.
struct VitaGeomCounters {
    unsigned int cacheBlocks = 0;          // live block geometry caches
    unsigned long long cacheBytes = 0;     // CPU + GPU bytes they hold (estimate)
    unsigned int cacheBuilds = 0;          // full cache (re)builds
    unsigned int cacheDirtyPrims = 0;      // primitives re-decoded for UV/colour animation
    unsigned int cacheFallbacks = 0;       // block draws that used the old per-frame path
    unsigned int checksOk = 0, checksBad = 0;   // cache vs old path, triangle by triangle
    unsigned int models = 0;               // DoModelLighting calls (models drawn)
    unsigned int litModels = 0;            // of those, inside a radial light's range
    unsigned long long skinVerts = 0;      // character vertices skinned on the CPU
};
VitaGeomCounters& VitaGeom();

// Dev-only: dump the PSX VRAM shadow, texcache atlas, its entry list and the
// back buffer. Autotest end (Vita3K) and every L+R+Select press (console).
void VitaDumpVram(const char* path);

#endif // RC_PLATFORM_VITA
