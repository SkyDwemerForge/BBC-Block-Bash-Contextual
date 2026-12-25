#pragma once

#include "PCH.h"

// The game's bash mark on the player: the current attack (bashStart/bashPowerStart) and the
// kBash attack state. The game's own bash records both through its action system; BBC sends the
// strike events straight to the graph, so this module records them after an accepted strike and
// clears them once the strike ends, if they are still BBC's.
namespace BashMark
{
    // Resolves what recording needs, only on a runtime where it was confirmed. Call on kDataLoaded.
    void Init();

    // Records the mark for an accepted bashStart/bashPowerStart. Other events are ignored.
    void Record(RE::PlayerCharacter *player, std::string_view event);

    // Clears the mark BBC recorded, unless the game has taken it over. Main thread only.
    void ClearIfOwned(RE::PlayerCharacter *player);

    // False when recording is not available on this runtime: BBC then works as in 1.2.
    bool IsAvailable();

    // "state={n} attack={event|none} stamina={v}", for the logs.
    std::string Describe(RE::PlayerCharacter *player);

    // Only the strike events carry a bash mark.
    constexpr bool IsBashEvent(std::string_view event)
    {
        return event == "bashStart" || event == "bashPowerStart";
    }

    // The mark is cleared only while it is still the one BBC recorded (data model, rule R-3).
    constexpr bool ShouldClear(bool owned, bool stateIsBash, bool attackIsRecorded)
    {
        return owned && stateIsBash && attackIsRecorded;
    }
}
