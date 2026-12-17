#pragma once

#include "PCH.h"

// Runs the bash strikes that BBC starts. Input recognition belongs to the Input Manager: this
// module only turns a recognized action into graph events and tracks the strike until it ends.
namespace BashExecutor
{
    enum class Kind
    {
        Bash,
        PowerBash
    };

    enum class Phase
    {
        Idle,     // no strike of the mod in progress
        Starting, // waiting for the graph to enter block before the strike (magic + shield/torch)
        Pending,  // strike events sent, waiting for IsBashing
        Active    // IsBashing is true
    };

    // bashRelease sent earlier than this is lost: the graph has not entered the wind-up yet.
    inline constexpr std::uint64_t kMinPollsBeforeRelease = 2;
    // Input polls a strike may wait for the graph (block or IsBashing) before it is dropped.
    inline constexpr std::uint64_t kAcceptWindowPolls = 10;

    // Power bash falls back to a normal bash when the perk is required and missing (FR-006).
    constexpr Kind ResolveKind(Kind requested, bool requirePerk, bool hasPerk)
    {
        if (requested == Kind::PowerBash && requirePerk && !hasPerk)
            return Kind::Bash;
        return requested;
    }

    // Starts a strike. Returns false when the action is ignored (strike in progress, or the
    // player cannot bash right now). With awaitRelease, a Bash holds the wind-up until
    // OnBashReleased (normal bash) or a Power Bash request (power bash); a Power Bash request
    // during that wait is the only one accepted while a strike is in progress.
    bool Request(Kind requested, bool awaitRelease = false);

    // The key of a Bash that fired on key down was released.
    void OnBashReleased();

    // Called once per input poll.
    void Tick();

    void OnAnimEvent(std::string_view tag);

    // True while the mod itself is sending a graph event, so the external-bash block lets it pass.
    bool IsSendingOwnEvent();

    Phase GetPhase();
}
