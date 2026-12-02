// Vita only. The PC premake build globs every .cpp under libp3d, so the whole
// file is guarded to keep Windows/Linux builds unaffected.
#if defined(RC_PLATFORM_VITA)

#include "pddi/vita/vitagamepad.h"

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/sysmem.h>

// vitaglrender.cpp: advances normal -> notex -> dbg_bpp -> dbg_keyed.
void VitaCycleTestMode();

// Handheld Vita layout (decided with the project owner):
//   L -> L1 (counter)      R -> R1 (dive roll)      Select -> L2 (status display)
//   rear touch, right half, held -> R2 (strafe); left half -> L2 axis (unbound)
// These are defaults: Options > Controller Settings > Vita Buttons remaps them.
// The Select -> status display part is a binding (inputaction.cpp). Here Select
// is just reported as Back, so it stays rebindable.
//
// PS TV with a DualShock: every PSX button exists, so it maps 1:1 and the rear
// panel is not read.
//
// sceCtrl bit meaning differs by device: on the handheld the shoulder buttons
// report SCE_CTRL_LTRIGGER/RTRIGGER (0x100/0x200). On a PS TV those same bits
// are L2/R2 and the shoulders arrive as SCE_CTRL_L1/R1 (0x400/0x800).

namespace {
struct ButtonMapEntry {
    int pddiButton;
    unsigned int handheld;   // 0 = not on the handheld
    unsigned int tv;         // 0 = not on the PS TV
};

constexpr ButtonMapEntry kButtonMap[] = {
    { GamepadButton::A,           SCE_CTRL_CROSS,    SCE_CTRL_CROSS },
    { GamepadButton::B,           SCE_CTRL_CIRCLE,   SCE_CTRL_CIRCLE },
    { GamepadButton::X,           SCE_CTRL_SQUARE,   SCE_CTRL_SQUARE },
    { GamepadButton::Y,           SCE_CTRL_TRIANGLE, SCE_CTRL_TRIANGLE },
    { GamepadButton::LeftBumper,  SCE_CTRL_LTRIGGER, SCE_CTRL_L1 },
    { GamepadButton::RightBumper, SCE_CTRL_RTRIGGER, SCE_CTRL_R1 },
    { GamepadButton::Back,        SCE_CTRL_SELECT,   SCE_CTRL_SELECT },
    { GamepadButton::Start,       SCE_CTRL_START,    SCE_CTRL_START },
    { GamepadButton::LeftThumb,   0,                 SCE_CTRL_L3 },
    { GamepadButton::RightThumb,  0,                 SCE_CTRL_R3 },
    { GamepadButton::DpadUp,      SCE_CTRL_UP,       SCE_CTRL_UP },
    { GamepadButton::DpadRight,   SCE_CTRL_RIGHT,    SCE_CTRL_RIGHT },
    { GamepadButton::DpadDown,    SCE_CTRL_DOWN,     SCE_CTRL_DOWN },
    { GamepadButton::DpadLeft,    SCE_CTRL_LEFT,     SCE_CTRL_LEFT },
};

// sceCtrl sticks are 0..255 with 128 at rest; 0 is up/left. pddi wants
// -1..+1 with +Y = down (same as SDL and the Switch backend after its flip),
// so no Y inversion is needed here. PlatformInput applies the deadzone.
inline float StickToAxis(unsigned char v) {
    float f = ((float)v - 128.0f) / 127.0f;
    return f < -1.0f ? -1.0f : (f > 1.0f ? 1.0f : f);
}

// PlatformInput::GetLeftTrigger() maps raw -1..+1 to 0..1 (SDL convention),
// and bindings compare the raw value against +0.5. So released has to be -1.
inline float DigitalTrigger(bool down) { return down ? 1.0f : -1.0f; }
} // namespace

vitaGamepad::vitaGamepad() {
    isTV = sceKernelIsPSVitaTV() != 0;

    // ANALOG_WIDE: full 0..255 stick range. Plain ANALOG clips the corners.
    // The Ext read functions (used on PS TV) have their own "extend" mode; the
    // plain setter does not cover them, and without it Ext2 never samples the
    // sticks (left stick dead on hardware, 2026-11-28).
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceCtrlSetSamplingModeExt(SCE_CTRL_MODE_ANALOG_WIDE);

    if (!isTV) {
        // Rear panel only. Front touch is off because nothing uses it, and an
        // unused sampler is wasted kernel work every frame.
        sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);
        SceTouchPanelInfo info;
        if (sceTouchGetPanelInfo(SCE_TOUCH_PORT_BACK, &info) >= 0 && info.maxAaX > info.minAaX) {
            rearMinX = info.minAaX;
            rearMaxX = info.maxAaX;
        }
    }

    for (float& a : axes) a = 0.0f;
    axes[GamepadAxis::LeftTrigger] = DigitalTrigger(false);
    axes[GamepadAxis::RightTrigger] = DigitalTrigger(false);
}

void vitaGamepad::Poll() {
    // Peek, not Read: Read blocks until the next controller sample, which
    // would stall the main thread mid-frame. Peek returns the latest sample
    // straight away.
    // Handheld: the plain call. Ext2 is NOT equivalent there: it reports L/R as
    // L1/R1 instead of LTRIGGER/RTRIGGER and samples sticks only in the extend
    // mode. PS TV: Ext2, for the DualShock's L2/R2/L3/R3.
    SceCtrlData pad{};
    const int got = isTV ? sceCtrlPeekBufferPositiveExt2(0, &pad, 1)
                         : sceCtrlPeekBufferPositive(0, &pad, 1);
    if (got < 0) {
        buttons = 0;
        return;
    }

    // Test-build view switch: Select pressed while L and R are held cycles the
    // renderer's test view (vitaglrender.cpp). A button combo, not a file in
    // ux0:data: round 2's flag files were never found on the tester's console.
    // Release builds leave it out: a player hitting it by accident would see
    // the debug views (broken-looking textures).
#if defined(RC_VITA_DEV_TOOLS)
    {
        const unsigned int lMask = SCE_CTRL_LTRIGGER | SCE_CTRL_L1;
        const unsigned int rMask = SCE_CTRL_RTRIGGER | SCE_CTRL_R1;
        const bool select = (pad.buttons & SCE_CTRL_SELECT) != 0;
        if (select && !testComboSelectHeld && (pad.buttons & lMask) && (pad.buttons & rMask))
            VitaCycleTestMode();
        testComboSelectHeld = select;
    }
#endif

    unsigned int held = 0;
    for (const auto& e : kButtonMap) {
        const unsigned int bit = isTV ? e.tv : e.handheld;
        if (bit && (pad.buttons & bit)) held |= 1u << e.pddiButton;
    }
    buttons = held;

    axes[GamepadAxis::LeftX]  = StickToAxis(pad.lx);
    axes[GamepadAxis::LeftY]  = StickToAxis(pad.ly);
    axes[GamepadAxis::RightX] = StickToAxis(pad.rx);
    axes[GamepadAxis::RightY] = StickToAxis(pad.ry);

    if (isTV) {
        axes[GamepadAxis::LeftTrigger]  = DigitalTrigger(pad.buttons & SCE_CTRL_L2);
        axes[GamepadAxis::RightTrigger] = DigitalTrigger(pad.buttons & SCE_CTRL_R2);
        return;
    }

    // Handheld: no L2/R2. The rear panel halves stand in for them: right half
    // = R2 (strafe by default), left half = L2 (unbound by default; the Vita
    // Buttons menu can assign it). Which action they trigger is the binding
    // table's business (inputaction.cpp).
    SceTouchData touch{};
    bool l2 = false, r2 = false;
    if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &touch, 1) > 0) {
        const int mid = (rearMinX + rearMaxX) / 2;
        for (unsigned int i = 0; i < touch.reportNum; ++i) {
            if (touch.report[i].x >= mid) r2 = true;
            else l2 = true;
        }
    }
    axes[GamepadAxis::LeftTrigger] = DigitalTrigger(l2);
    axes[GamepadAxis::RightTrigger] = DigitalTrigger(r2);
}

bool vitaGamepad::IsButtonDown(int button) const {
    if (button < 0 || button >= GamepadButton::COUNT) return false;
    return (buttons >> button) & 1u;
}

float vitaGamepad::GetAxis(int axis) const {
    if (axis < 0 || axis >= GamepadAxis::COUNT) return 0.0f;
    return axes[axis];
}

#endif // RC_PLATFORM_VITA
