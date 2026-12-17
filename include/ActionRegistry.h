#pragma once

#include "PCH.h"

#include "InputManagerAPI.h"

// Registers the "Bash" and "Power Bash" actions in the Input Manager and applies the default
// mappings. Gesture recognition belongs to the Input Manager; BBC only reacts to the actions.
namespace ActionRegistry
{
    enum class Capability
    {
        None,   // Input Manager missing: no action registered
        Legacy, // API V1/V2: Bash = Tap x2, Power Bash without default
        V3      // API V3: Bash = Down x2, Power Bash = sequence [Tap, Hold]
    };

    struct ActionIds
    {
        int bash = -1;
        int powerBash = -1;
    };

    void Setup();
    const ActionIds &Ids();
    Capability GetCapability();

    // True when the current mapping of the action fires on key down (Press or Down) on that
    // device, so the Input Manager sends InputManager_ActionReleased when the key is let go.
    bool FiresOnKeyDown(int actionID, bool gamepad);

    inline bool IsUnmapped(const InputManagerAPI::ActionInfo &m)
    {
        return m.pcMainKey == 0 && m.gamepadMainKey == 0;
    }

    inline bool IsSequenceActive(const InputManagerAPI::SequenceInfo &s)
    {
        return s.enabled != 0 && s.stepCount > 0;
    }

    inline bool IsUnmapped(const InputManagerAPI::ActionInfoV3 &m)
    {
        return IsUnmapped(m.mapping) && !IsSequenceActive(m.pcSequence) && !IsSequenceActive(m.gamepadSequence);
    }

    // The single "Bash" mapping older BBC versions applied: Press on the block button.
    inline bool IsLegacyDefault(const InputManagerAPI::ActionInfo &m)
    {
        return m.pcMainKey == 257 && m.pcMainAction == 4 && m.pcModifierKey == 0 && m.pcModAction == 0 &&
               m.gamepadMainKey == 275 && m.gamepadMainAction == 4 && m.gamepadModifierKey == 0 &&
               m.gamepadModAction == 0;
    }

    // The Bash default of the Legacy capability: Tap x2 on the block button.
    inline bool IsLegacyTapDefault(const InputManagerAPI::ActionInfo &m)
    {
        return m.pcMainKey == 257 && m.pcMainAction == 1 && m.pcMainTapCount == 2 && m.pcModifierKey == 0 &&
               m.pcModAction == 0 && m.gamepadMainKey == 275 && m.gamepadMainAction == 1 &&
               m.gamepadMainTapCount == 2 && m.gamepadModifierKey == 0 && m.gamepadModAction == 0;
    }
}
