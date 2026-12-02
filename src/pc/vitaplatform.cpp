#include "pc/vitaplatform.h"

#if !defined(RC_PLATFORM_VITA)

namespace vitaplatform {
bool Init() { return true; }
void LogStartup() {}
void ServicePerfLog() {}
}

#else

#include "pc/log.h"
#include "extra/version.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/io/dirent.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <vitaGL.h>
#include <malloc.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <thread>

// ---- Values the kernel / newlib read before main() ---------------------------
// vita-elf-create exports these by name, so each needs external C linkage.
// In C++ a namespace-scope const has internal linkage, and being inside an
// extern "C" { } block does not change that, so every one carries its own
// extern "C". `used` stops --gc-sections from dropping them, since nothing
// in the program references them.
#define VITA_EXPORT extern "C" __attribute__((used))
// Main thread (game logic + draw submission) on core 0 only, so it never
// migrates and the audio thread keeps core 1 to itself.
VITA_EXPORT const unsigned int sceUserMainThreadCpuAffinityMask = SCE_KERNEL_CPU_MASK_USER_0;
// 1 MiB main stack. The code is a PC port (8 MB default stacks there) of PSX
// logic, and a stack overflow on Vita is a silent memory corruption, not a
// clean crash. 1 MiB of RAM is cheap insurance.
VITA_EXPORT const unsigned int sceUserMainThreadStackSize = 1 * 1024 * 1024;
// newlib heap: one fixed block reserved at startup. 128 MiB is the newlib
// default, stated explicitly so it shows up in the budget. Revisit once the
// memory report shows real peak usage and vitaGL's pools are sized.
// (Non-const, so it already has external linkage: plain extern "C" block.)
extern "C" { unsigned int _newlib_heap_size_user = 128 * 1024 * 1024; }
extern "C" unsigned int _get_vita_heap_size(void);
// Default stack for every pthread / std::thread (VitaSDK libpthread reads this
// weak symbol in pthread_create; without it the default is 32 KiB). The only
// std::thread on Vita is the disc extractor (file I/O, vectors, exception
// unwinding on a bad image). The 16 KiB audio stack already overflowed once;
// 256 KiB for a single short-lived thread is 0.07% of the budget.
extern "C" { __attribute__((used)) unsigned int _pthread_stack_default_user = 256 * 1024; }

namespace {

constexpr const char* kDataRoot = "ux0:data/rechan";
constexpr const char* kPcSrc = "app0:pc";
constexpr const char* kPcDst = "ux0:data/rechan/pc";
constexpr const char* kPcStamp = "ux0:data/rechan/pc/.vpk_build";
// The VPK ships pc/.vpk_build: a hash of every pc/ file (vita/pcstamp.cmake).
// pc/ is re-installed when the installed copy's stamp differs. The compile-time
// id is only the fallback for a VPK without that file.
constexpr const char* kPcStampSrc = "app0:pc/.vpk_build";
constexpr const char* kBuildId = GAME_VERSION " " __DATE__ " " __TIME__;

constexpr int kRequestCpuMhz = 444;   // Sony's maximum; 500 needs the user's OC plugin
constexpr int kRequestBusMhz = 222;
constexpr int kRequestGpuMhz = 222;
constexpr int kRequestXbarMhz = 166;

struct StartupReport {
    bool dataDirOk = false;
    bool pcInstalled = false;     // copied this launch
    bool pcCopyFailed = false;
    int pcFiles = 0;
    unsigned long pcBytes = 0;
    int cpuMhz = 0, busMhz = 0, gpuMhz = 0, xbarMhz = 0;
} g_report;

bool MakeDir(const char* path) {
    const int r = sceIoMkdir(path, 0777);
    // 0x80010011 = SCE_ERROR_ERRNO_EEXIST
    return r >= 0 || (unsigned)r == 0x80010011u;
}

bool ReadStamp(std::string& out, const char* path = kPcStamp) {
    const SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) return false;
    char buf[128] = {};
    const int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return false;
    out.assign(buf, (size_t)n);
    return true;
}

bool WriteStamp(const std::string& id) {
    const SceUID fd = sceIoOpen(kPcStamp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return false;
    const int len = (int)id.size();
    const bool ok = sceIoWrite(fd, id.data(), len) == len;
    sceIoClose(fd);
    return ok;
}

// Plain sceIo recursive copy. Not std::filesystem::copy: on this libstdc++
// it falls back to paths the Vita has not been tested with, and this runs
// before the log exists, so a failure there would be invisible.
alignas(64) char g_copyBuf[128 * 1024];

bool CopyFile(const std::string& src, const std::string& dst) {
    const SceUID in = sceIoOpen(src.c_str(), SCE_O_RDONLY, 0);
    if (in < 0) return false;
    const SceUID out = sceIoOpen(dst.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (out < 0) { sceIoClose(in); return false; }
    bool ok = true;
    for (;;) {
        const int n = sceIoRead(in, g_copyBuf, sizeof(g_copyBuf));
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        if (sceIoWrite(out, g_copyBuf, n) != n) { ok = false; break; }
        g_report.pcBytes += (unsigned long)n;
    }
    sceIoClose(out);
    sceIoClose(in);
    if (ok) g_report.pcFiles++;
    return ok;
}

bool CopyTree(const std::string& src, const std::string& dst) {
    if (!MakeDir(dst.c_str())) return false;
    const SceUID d = sceIoDopen(src.c_str());
    if (d < 0) return false;
    bool ok = true;
    SceIoDirent e;
    while (ok) {
        std::memset(&e, 0, sizeof(e));
        if (sceIoDread(d, &e) <= 0) break;
        if (!std::strcmp(e.d_name, ".") || !std::strcmp(e.d_name, "..")) continue;
        const std::string s = src + "/" + e.d_name;
        const std::string t = dst + "/" + e.d_name;
        ok = SCE_S_ISDIR(e.d_stat.st_mode) ? CopyTree(s, t) : CopyFile(s, t);
    }
    sceIoDclose(d);
    return ok;
}

// Memory sampling (main thread only).
unsigned int g_frame = 0;
size_t g_heapPeak = 0;
double vglVramPeakLow = 1e30;

struct MemSample {
    size_t heapUsed = 0, heapReserved = 0;
    int freeUser = 0, freeCdram = 0, freePhycont = 0;
};

MemSample SampleMemory() {
    MemSample m;
    const struct mallinfo mi = mallinfo();
    m.heapUsed = (size_t)mi.uordblks;   // bytes handed out by malloc
    m.heapReserved = (size_t)mi.arena;  // bytes taken from the 128 MiB block via sbrk
    SceKernelFreeMemorySizeInfo info;
    std::memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) >= 0) {
        m.freeUser = info.size_user;
        m.freeCdram = info.size_cdram;
        m.freePhycont = info.size_phycont;
    }
    if (m.heapUsed > g_heapPeak) g_heapPeak = m.heapUsed;
    return m;
}

constexpr double MiB(double bytes) { return bytes / (1024.0 * 1024.0); }

} // namespace

namespace vitaplatform {

bool Init() {
    // 1) Clocks first: everything after this, including the pc/ copy, runs
    // at full speed. Request Sony's max and read back what was granted. An
    // overclock plugin (500 MHz) overrides the request, and the readback shows it.
    scePowerSetArmClockFrequency(kRequestCpuMhz);
    scePowerSetBusClockFrequency(kRequestBusMhz);
    scePowerSetGpuClockFrequency(kRequestGpuMhz);
    scePowerSetGpuXbarClockFrequency(kRequestXbarMhz);
    g_report.cpuMhz = scePowerGetArmClockFrequency();
    g_report.busMhz = scePowerGetBusClockFrequency();
    g_report.gpuMhz = scePowerGetGpuClockFrequency();
    g_report.xbarMhz = scePowerGetGpuXbarClockFrequency();

    // 2) Data folder + working directory. newlib resolves every relative path
    // against its own cwd, which starts as the read-only app0:. The game opens
    // everything relative (userfiles/, discimage/, ~mods/, rechan.log), so one
    // chdir fixes all of it, std::filesystem included.
    if (!MakeDir("ux0:data") || !MakeDir(kDataRoot)) return false;
    if (chdir(kDataRoot) != 0) return false;
    MakeDir("ux0:data/rechan/discimage");
    MakeDir("ux0:data/rechan/userfiles");
    g_report.dataDirOk = true;

    // 3) pc/ (ReChan's own fonts/text/textures, shipped in the VPK). Copied
    // when missing or from an older build. 5 MB, once per install.
    std::string want;
    if (!ReadStamp(want, kPcStampSrc)) want = kBuildId;
    std::string stamp;
    if (!ReadStamp(stamp) || stamp != want) {
        if (CopyTree(kPcSrc, kPcDst) && WriteStamp(want)) g_report.pcInstalled = true;
        else g_report.pcCopyFailed = true;
    }
    return true;
}

void LogStartup() {
    const auto& r = g_report;
    LOG_ALWAYS("[platform] data folder %s (cwd %s)", r.dataDirOk ? "ok" : "FAILED", kDataRoot);

    // std::thread self-test. If libpthread's pthread_cancel/pthread_once are not
    // linked in, libstdc++ treats the program as single-threaded and every
    // std::thread throws; the disc extractor then aborts the game. One short
    // thread here turns that into a log line at boot.
    {
        bool ran = false;
        const char* err = nullptr;
        try {
            std::thread t([&ran] { ran = true; });
            t.join();
        } catch (const std::system_error& e) {
            err = e.what();
        }
        if (err || !ran)
            LOG_ALWAYS("[platform] std::thread FAILED: %s (pthread link flags in vita/CMakeLists.txt)",
                       err ? err : "thread did not run");
        else
            LOG_ALWAYS("[platform] std::thread ok (default pthread stack %u KiB)",
                       _pthread_stack_default_user / 1024);
    }
    if (r.pcInstalled)
        LOG_ALWAYS("[platform] installed pc/ from VPK: %d files, %.1f MiB (build %s)",
                   r.pcFiles, MiB((double)r.pcBytes), kBuildId);
    if (r.pcCopyFailed)
        LOG_ALWAYS("[platform] pc/ install from %s FAILED after %d files", kPcSrc, r.pcFiles);

    LOG_ALWAYS("[platform] clocks granted: CPU %d MHz, bus %d, GPU %d, GPU xbar %d (requested %d/%d/%d/%d)",
               r.cpuMhz, r.busMhz, r.gpuMhz, r.xbarMhz,
               kRequestCpuMhz, kRequestBusMhz, kRequestGpuMhz, kRequestXbarMhz);
    if (r.cpuMhz < 500)
        LOG_ALWAYS("[platform] CPU below the 500 MHz target: that needs the overclock plugin set on the console");
    if (r.gpuMhz < kRequestGpuMhz)
        LOG_ALWAYS("[platform][GPU-bound] GPU granted %d MHz < %d requested: fill rate drops in proportion",
                   r.gpuMhz, kRequestGpuMhz);

    // Proof that the process-param variables reached the kernel: read back
    // what the main thread was actually created with.
    SceKernelThreadInfo ti;
    std::memset(&ti, 0, sizeof(ti));
    ti.size = sizeof(ti);
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti) >= 0) {
        const bool ok = ti.stackSize == (SceInt32)sceUserMainThreadStackSize &&
                        ti.currentCpuAffinityMask == (SceInt32)sceUserMainThreadCpuAffinityMask;
        LOG_ALWAYS("[platform] main thread: stack %d KiB, affinity 0x%05X, running on core %d%s",
                   ti.stackSize / 1024, (unsigned)ti.currentCpuAffinityMask, ti.currentCpuId,
                   ok ? "" : " | MISMATCH: sceUserMainThread* not applied, check the SELF build");
    }

    const MemSample m = SampleMemory();
    LOG_ALWAYS("[platform] memory at start: newlib heap %.0f MiB reserved block, %.1f MiB used | free user %.1f MiB, "
               "CDRAM %.1f MiB, phycont %.1f MiB | targets: RAM 381 MiB (needs DMR), VMEM 112 MiB",
               MiB(_get_vita_heap_size()), MiB((double)m.heapUsed), MiB(m.freeUser), MiB(m.freeCdram),
               MiB(m.freePhycont));
}

void ServicePerfLog() {
    ++g_frame;
    if (g_frame % 30 != 0) return;          // sample twice a second at 60 FPS
    const MemSample m = SampleMemory();
    if (g_frame % 120 != 0) return;         // report every ~2 s

    const double heapSize = (double)_get_vita_heap_size();
    const double usedPct = 100.0 * (double)m.heapUsed / heapSize;
    const bool heapHigh = usedPct > 90.0;
    LOG_ALWAYS("[mem][RAM-bound] %s newlib heap %.1f / %.0f MiB (%.0f%%), peak %.1f | free user mem %.1f MiB%s",
               heapHigh ? "WARNING" : "ok", MiB((double)m.heapUsed), MiB(heapSize), usedPct,
               MiB((double)g_heapPeak), MiB(m.freeUser),
               heapHigh ? " | cause: heap close to exhaustion, next big load may fail" : "");

    // vitaGL claims all CDRAM as its own pool at init, so the kernel's free
    // CDRAM figure reads ~0 from then on. What matters is the pool's free space.
    const double vglVramFree = (double)vglMemFree(VGL_MEM_VRAM);
    const double vglVramTotal = (double)vglMemTotal(VGL_MEM_VRAM);
    const double vglRamFree = (double)vglMemFree(VGL_MEM_RAM);
    if (vglVramFree < vglVramPeakLow) vglVramPeakLow = vglVramFree;
    const bool vmemLow = vglVramFree < 8.0 * 1024 * 1024;
    LOG_ALWAYS("[mem][VMEM-bound] %s vitaGL CDRAM pool free %.1f / %.1f MiB (low-water %.1f) | vitaGL RAM pool free %.1f MiB%s",
               vmemLow ? "WARNING" : "ok", MiB(vglVramFree), MiB(vglVramTotal), MiB(vglVramPeakLow),
               MiB(vglRamFree),
               vmemLow ? " | cause: CDRAM pool nearly full, new textures/buffers fall back to slower main RAM" : "");
}

} // namespace vitaplatform

#endif // RC_PLATFORM_VITA
