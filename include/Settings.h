#pragma once

#include "PCH.h"

namespace Settings
{
    inline bool g_requirePowerBashPerk = true;
    inline RE::FormID g_powerBashPerkID = 0x0058F67;

#ifdef BBC_DIAGNOSTICS
    // [Debug] bVanillaReference: lets the game's own bash through and ignores BBC's actions, so
    // the vanilla bash can be measured with the same logs. Debug builds only.
    inline bool g_vanillaReference = false;
#endif

    void Load();
}
