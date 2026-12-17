#include "BashExecutor.h"

#include "Settings.h"

// Bash flow, as the behavior graph (bashbehavior) defines it:
//   bashStart      -> BlockBashIntro_State: the shield wind-up, which holds its last frame
//   bashRelease    -> Bash_State: the normal bash swing
//   bashPowerStart -> BashPower_State: the power bash, reachable from the wind-up or directly
// Without bashRelease the intro clip fires it itself at its end, about a second later.
//
// A Bash that fires on key down (Down or Press) starts the wind-up and waits for the Input
// Manager to decide: the release of the key swings the normal bash, and a Power Bash recognized
// while the key is still held (e.g. the sequence [Tap, Hold] on the same key) turns the wind-up
// into the power bash. Any other Bash swings right away. BBC keeps no timing of its own.
//
// The graph flags the whole bash with the IsBashing variable, which frees the executor when it
// clears; bashExit/bashStop free it too, and a strike the graph never starts is dropped after
// kAcceptWindowPolls input polls, so the state never stays stuck.
namespace
{
    using BashExecutor::Kind;
    using BashExecutor::Phase;

    using BashExecutor::ResolveKind;
    static_assert(ResolveKind(Kind::PowerBash, true, false) == Kind::Bash);
    static_assert(ResolveKind(Kind::PowerBash, true, true) == Kind::PowerBash);
    static_assert(ResolveKind(Kind::PowerBash, false, false) == Kind::PowerBash);
    static_assert(ResolveKind(Kind::Bash, true, false) == Kind::Bash);

    // Request, OnBashReleased and Tick run on the main thread (input poll and the Input Manager
    // events it dispatches); animation events may not, so the phase is atomic.
    std::atomic<Phase> g_phase{Phase::Idle};
    std::atomic_bool g_sendingOwnEvent{false};

    Kind g_kind{Kind::Bash};
    std::uint64_t g_pollCount = 0;
    std::uint64_t g_startPoll = 0;    // poll of the strike events (bashStart/bashPowerStart)
    std::uint64_t g_decisionPoll = 0; // poll of the last decision (request, release or power bash)
    bool g_awaitingDecision = false;  // wind-up held until the key is released or Power Bash comes
    bool g_releasePending = false;    // bashRelease still to be sent
    bool g_sawIsBashing = false;

    const char *ToString(Kind kind)
    {
        return kind == Kind::Bash ? "Bash" : "Power Bash";
    }

    void SendOwnEvent(RE::PlayerCharacter *player, const char *eventName)
    {
        g_sendingOwnEvent = true;
        [[maybe_unused]] const bool accepted = player->NotifyAnimationGraph(eventName);
        g_sendingOwnEvent = false;

        BBC_DEBUG_LOG("[Bash] Sent {} (accepted={})", eventName, accepted);
    }

    bool HasPowerBashPerk(RE::PlayerCharacter *player)
    {
        auto *perk = RE::TESForm::LookupByID<RE::BGSPerk>(Settings::g_powerBashPerkID);
        if (!perk)
        {
            BBC_DEBUG_LOG("[Bash] Power Bash perk {:08X} not found", Settings::g_powerBashPerkID);
            return false;
        }
        return player->HasPerk(perk);
    }

    Kind Resolve(RE::PlayerCharacter *player, Kind requested)
    {
        const bool hasPerk = requested == Kind::PowerBash && Settings::g_requirePowerBashPerk
                                 ? HasPowerBashPerk(player)
                                 : true;
        const Kind kind = ResolveKind(requested, Settings::g_requirePowerBashPerk, hasPerk);
        if (kind != requested)
            BBC_DEBUG_LOG("[Bash] No Power Bash perk: normal bash instead");
        return kind;
    }

    // Cheap checks that rule out a bash before any graph event is sent (FR-008). Whatever these
    // miss, the graph refuses, and the accept window frees the state.
    bool CanBash(RE::PlayerCharacter *player, std::string_view &reason)
    {
        if (auto *ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused())
        {
            reason = "game paused";
            return false;
        }

        if (player->IsOnMount())
        {
            reason = "mounted";
            return false;
        }

        const auto *state = player->AsActorState();
        if (!state->IsWeaponDrawn())
        {
            reason = "weapon not drawn";
            return false;
        }

        if (state->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal)
        {
            reason = "sitting or sleeping";
            return false;
        }

        if (auto *right = player->GetEquippedObject(false))
        {
            if (const auto *weapon = right->As<RE::TESObjectWEAP>(); weapon && weapon->IsStaff())
            {
                reason = "staff in right hand";
                return false;
            }
        }

        return true;
    }

    // With a spell in the right hand and a shield or torch in the left, the graph only accepts
    // bashStart from Magic_Block_State, so the strike waits for block first (research R1).
    bool NeedsBlockFirst(RE::PlayerCharacter *player)
    {
        auto *right = player->GetEquippedObject(false);
        if (!right || !right->As<RE::SpellItem>())
            return false;

        auto *left = player->GetEquippedObject(true);
        if (!left)
            return false;

        const auto *armor = left->As<RE::TESObjectARMO>();
        if (!(armor && armor->IsShield()) && !left->As<RE::TESObjectLIGH>())
            return false;

        return !player->IsBlocking();
    }

    void Finish(std::string_view why)
    {
        g_phase = Phase::Idle;
        g_releasePending = false;
        g_awaitingDecision = false;
        BBC_DEBUG_LOG("[Bash] {} finished: {} (sawIsBashing={})", ToString(g_kind), why, g_sawIsBashing);
    }

    // Sends the strike events for g_kind and waits for IsBashing. The return of
    // NotifyAnimationGraph only gets logged: a strike the graph refuses is dropped by the
    // accept window.
    void SendStrike(RE::PlayerCharacter *player)
    {
        g_startPoll = g_pollCount;
        g_phase = Phase::Pending;

        if (g_kind == Kind::Bash)
        {
            SendOwnEvent(player, "bashStart");
            g_releasePending = !g_awaitingDecision;
            if (g_awaitingDecision)
                BBC_DEBUG_LOG("[Bash] Wind-up held until release or Power Bash");
        }
        else
        {
            SendOwnEvent(player, "bashPowerStart");
        }
    }

    // A Power Bash recognized while a Bash wind-up waits for its decision.
    void UpgradeWindup(RE::PlayerCharacter *player)
    {
        g_awaitingDecision = false;
        g_decisionPoll = g_pollCount;

        if (Resolve(player, Kind::PowerBash) == Kind::Bash)
        {
            // No perk: the held wind-up swings the normal bash now.
            g_releasePending = g_phase != Phase::Starting;
            return;
        }

        g_kind = Kind::PowerBash;
        if (g_phase == Phase::Starting)
            return; // SendStrike sends bashPowerStart once blocking

        BBC_DEBUG_LOG("[Bash] Wind-up -> Power Bash");
        SendOwnEvent(player, "bashPowerStart");
    }
}

bool BashExecutor::Request(Kind requested, bool awaitRelease)
{
    auto *player = RE::PlayerCharacter::GetSingleton();
    if (!player)
        return false;

    if (g_phase != Phase::Idle)
    {
        if (requested == Kind::PowerBash && g_awaitingDecision)
        {
            UpgradeWindup(player);
            return true;
        }

        BBC_DEBUG_LOG("[Bash] {} ignored: bash in progress", ToString(requested));
        return false;
    }

    if (std::string_view reason; !CanBash(player, reason))
    {
        BBC_DEBUG_LOG("[Bash] {} ignored: {}", ToString(requested), reason);
        return false;
    }

    g_kind = Resolve(player, requested);
    g_awaitingDecision = requested == Kind::Bash && awaitRelease;
    g_releasePending = false;
    g_sawIsBashing = false;
    g_decisionPoll = g_pollCount;

    if (NeedsBlockFirst(player))
    {
        g_startPoll = g_pollCount;
        g_phase = Phase::Starting;
        SendOwnEvent(player, "blockStart");
        return true;
    }

    SendStrike(player);
    return true;
}

void BashExecutor::OnBashReleased()
{
    if (g_phase == Phase::Idle || !g_awaitingDecision)
        return;

    g_awaitingDecision = false;
    g_decisionPoll = g_pollCount;
    // While waiting for block, SendStrike queues bashRelease itself.
    g_releasePending = g_phase != Phase::Starting;
    BBC_DEBUG_LOG("[Bash] Key released -> normal bash");
}

void BashExecutor::Tick()
{
    ++g_pollCount;

    const Phase phase = g_phase;
    if (phase == Phase::Idle)
        return;

    auto *player = RE::PlayerCharacter::GetSingleton();
    if (!player)
        return;

    if (phase == Phase::Starting)
    {
        const std::uint64_t waited = g_pollCount - g_startPoll;
        if (player->IsBlocking())
        {
            BBC_DEBUG_LOG("[Bash] Blocking after {} polls", waited);
            SendStrike(player);
        }
        else if (waited > kAcceptWindowPolls)
        {
            Finish("block not entered (accept window expired)");
        }
        return;
    }

    // bashRelease sent too soon after bashStart is lost: the graph is not in the wind-up yet.
    if (g_releasePending && g_pollCount - g_startPoll >= kMinPollsBeforeRelease)
    {
        g_releasePending = false;
        SendOwnEvent(player, "bashRelease");
    }

    bool isBashing = false;
    player->GetGraphVariableBool("IsBashing", isBashing);

    if (phase == Phase::Pending)
    {
        const std::uint64_t sinceDecision = g_pollCount - std::max(g_startPoll, g_decisionPoll);
        if (isBashing)
        {
            g_sawIsBashing = true;
            g_phase = Phase::Active;
            BBC_DEBUG_LOG("[Bash] {} active after {} polls", ToString(g_kind), g_pollCount - g_startPoll);
        }
        else if (!g_awaitingDecision && sinceDecision > kAcceptWindowPolls)
        {
            Finish("refused by graph (accept window expired)");
        }
    }
    else if (phase == Phase::Active && !isBashing)
    {
        Finish("IsBashing cleared");
    }
}

void BashExecutor::OnAnimEvent(std::string_view tag)
{
    if (tag != "bashExit" && tag != "bashStop")
        return;

    // Only the atomic phase is touched here: Tick stops at Idle, and Request resets the rest.
    if (g_phase.exchange(Phase::Idle) != Phase::Idle)
        BBC_DEBUG_LOG("[Bash] Strike finished: {}", tag);
}

bool BashExecutor::IsSendingOwnEvent()
{
    return g_sendingOwnEvent;
}

BashExecutor::Phase BashExecutor::GetPhase()
{
    return g_phase;
}
