#include "BashExecutor.h"

#include "BashMark.h"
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
//
// The game only counts a hit as a bash when the actor's current attack and attack state say so,
// and its action system writes them, not the graph. So every bashStart/bashPowerStart the graph
// accepts records that mark (BashMark), and once the executor is idle again the mark is cleared
// if the game has not replaced it.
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

    const char *ToString(Phase phase)
    {
        switch (phase)
        {
        case Phase::Idle:
            return "Idle";
        case Phase::Starting:
            return "Starting";
        case Phase::Pending:
            return "Pending";
        case Phase::Active:
            return "Active";
        }
        return "?";
    }

    // Main thread only: also logs the player's bash mark at the change.
    void SetPhase(RE::PlayerCharacter *player, Phase to)
    {
        const Phase from = g_phase.exchange(to);
        if (from != to)
            BBC_DEBUG_LOG("[BashMark] Phase {}->{}: {}", ToString(from), ToString(to), BashMark::Describe(player));
    }

    bool SendOwnEvent(RE::PlayerCharacter *player, const char *eventName)
    {
        g_sendingOwnEvent = true;
        const bool accepted = player->NotifyAnimationGraph(eventName);
        g_sendingOwnEvent = false;

        BBC_DEBUG_LOG("[Bash] Sent {} (accepted={})", eventName, accepted);

        if (accepted && BashMark::IsBashEvent(eventName))
            BashMark::Record(player, eventName);
        return accepted;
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

    void Finish(RE::PlayerCharacter *player, std::string_view why)
    {
        SetPhase(player, Phase::Idle);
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
        SetPhase(player, Phase::Pending);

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

#ifdef BBC_DIAGNOSTICS
    if (Settings::g_vanillaReference)
    {
        BBC_DEBUG_LOG("[Bash] {} ignored: vanilla reference mode", ToString(requested));
        return false;
    }
#endif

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
        SetPhase(player, Phase::Starting);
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

    auto *player = RE::PlayerCharacter::GetSingleton();
    if (!player)
        return;

#ifdef BBC_DIAGNOSTICS
    // Every change of the player's attack state or current attack, in both modes, to see when the
    // game itself clears the bash mark relative to the hit.
    {
        static RE::ATTACK_STATE_ENUM s_lastState = RE::ATTACK_STATE_ENUM::kNone;
        static const RE::BGSAttackData *s_lastAttack = nullptr;
        const auto state = player->AsActorState()->GetAttackState();
        auto *process = player->GetActorRuntimeData().currentProcess;
        const RE::BGSAttackData *attack = process && process->high ? process->high->attackData.get() : nullptr;
        if (state != s_lastState || attack != s_lastAttack)
        {
            spdlog::info("[State] {}->{}: {}", static_cast<std::uint32_t>(s_lastState),
                         static_cast<std::uint32_t>(state), BashMark::Describe(player));
            s_lastState = state;
            s_lastAttack = attack;
        }
    }

    // In the vanilla reference mode BBC runs no strike, so there are no Phase lines: this logs
    // the game's own bash at the same points instead (research R10).
    if (Settings::g_vanillaReference)
    {
        static bool s_wasBashing = false;
        bool bashing = false;
        player->GetGraphVariableBool("IsBashing", bashing);
        if (bashing != s_wasBashing)
        {
            spdlog::info("[Ref] IsBashing {}: {}", bashing ? "0->1" : "1->0", BashMark::Describe(player));
            s_wasBashing = bashing;
        }
    }
#endif

    const Phase phase = g_phase;
    if (phase == Phase::Idle)
    {
        // Returns at once when there is no mark of BBC (rule R-4: main thread only).
        BashMark::ClearIfOwned(player);
        return;
    }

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
            Finish(player, "block not entered (accept window expired)");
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
            SetPhase(player, Phase::Active);
            BBC_DEBUG_LOG("[Bash] {} active after {} polls", ToString(g_kind), g_pollCount - g_startPoll);
        }
        else if (!g_awaitingDecision && sinceDecision > kAcceptWindowPolls)
        {
            Finish(player, "refused by graph (accept window expired)");
        }
    }
    else if (phase == Phase::Active && !isBashing)
    {
        Finish(player, "IsBashing cleared");
    }
}

void BashExecutor::OnAnimEvent(std::string_view tag)
{
    if (tag != "bashExit" && tag != "bashStop")
        return;

    // Only the atomic phase is touched here: Tick stops at Idle, and Request resets the rest.
    // This may run off the main thread, so the bash mark is neither read nor cleared here.
    if (const Phase from = g_phase.exchange(Phase::Idle); from != Phase::Idle)
    {
        BBC_DEBUG_LOG("[Bash] Strike finished: {}", tag);
        BBC_DEBUG_LOG("[BashMark] Phase {}->Idle", ToString(from));
    }
}

bool BashExecutor::IsSendingOwnEvent()
{
    return g_sendingOwnEvent;
}

BashExecutor::Phase BashExecutor::GetPhase()
{
    return g_phase;
}
