#pragma once

// PS Vita pddiGamepad: sceCtrl buttons and sticks, rear touch for the
// missing R2 on a handheld Vita. Renderer-independent, so the null device
// and the vitaGL device can both hand it out from NewGamepad().

#include "pddi/pddidev.h"

class vitaGamepad : public pddiGamepad {
public:
    vitaGamepad();

    void Poll() override;
    bool IsConnected() const override { return true; } // built-in pad
    bool IsButtonDown(int button) const override;
    float GetAxis(int axis) const override;
    // The handheld has no rumble motor. A DualShock 4 on a PS TV does, but
    // the PSX game never asked for rumble, so it is not worth wiring up.
    bool SupportsVibration() const override { return false; }
    bool SetVibration(float, float) override { return false; }

private:
    bool isTV = false;            // PS TV: real L1/L2/R1/R2/L3/R3 from a DualShock
    bool testComboSelectHeld = false; // edge detect for the L+R+Select test-view combo
    unsigned int buttons = 0;     // GamepadButton bits, indexed by pddi button id
    float axes[GamepadAxis::COUNT] = {};

    // Rear panel active area, read once from sceTouchGetPanelInfo.
    short rearMinX = 0, rearMaxX = 1919;
};
