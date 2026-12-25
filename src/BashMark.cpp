#include "BashMark.h"

namespace
{
    using BashMark::IsBashEvent;
    static_assert(IsBashEvent("bashStart"));
    static_assert(IsBashEvent("bashPowerStart"));
    static_assert(!IsBashEvent("bashRelease"));
    static_assert(!IsBashEvent("blockStart"));
    static_assert(!IsBashEvent(""));

    using BashMark::ShouldClear;
    static_assert(!ShouldClear(false, false, false));
    static_assert(!ShouldClear(false, false, true));
    static_assert(!ShouldClear(false, true, false));
    static_assert(!ShouldClear(false, true, true));
    static_assert(!ShouldClear(true, false, false));
    static_assert(!ShouldClear(true, false, true));
    static_assert(!ShouldClear(true, true, false));
    static_assert(ShouldClear(true, true, true));

    // At the end of its own bash the game leaves the attack empty as well as the state
    // (research, diagnostic results: "[Ref] IsBashing 1->0: state=0 attack=none").
    constexpr bool kClearResetsAttack = true;

    // Main thread only: Record runs from the executor's requests, ClearIfOwned from its Tick.
    bool g_available = false;
    bool g_owned = false;
    const RE::BGSAttackData *g_attack = nullptr; // compared only, never dereferenced

    RE::HighProcessData *High(RE::PlayerCharacter *player)
    {
        auto *process = player->GetActorRuntimeData().currentProcess;
        return process ? process->high : nullptr;
    }

    RE::BGSAttackData *CurrentAttack(RE::PlayerCharacter *player)
    {
        auto *high = High(player);
        return high ? high->attackData.get() : nullptr;
    }

    // The attack the game uses for this event: the race's attack data, looked up by event name.
    RE::BGSAttackData *FindRaceAttack(RE::PlayerCharacter *player, std::string_view event)
    {
        auto *race = player->GetRace();
        if (!race || !race->attackDataMap)
            return nullptr;

        const RE::BSFixedString key{std::string(event)};
        const auto &map = race->attackDataMap->attackDataMap;
        const auto it = map.find(key);
        return it != map.end() ? it->second.get() : nullptr;
    }
}

void BashMark::Init()
{
    // Variant (b2): built only from CommonLib members, so no new Address Library id is resolved
    // and it is available on every runtime (research R2, R3).
    g_available = true;
    g_owned = false;
    g_attack = nullptr;

    BBC_DEBUG_LOG("[BashMark] Init: recorder={} (runtime {})", g_available ? "ok" : "missing",
                  REL::Module::get().version().string("."));
}

void BashMark::Record(RE::PlayerCharacter *player, std::string_view event)
{
    if (!g_available)
    {
        BBC_DEBUG_LOG("[BashMark] Not recorded {}: recorder missing", event);
        return;
    }

    if (!player || !IsBashEvent(event))
    {
        BBC_DEBUG_LOG("[BashMark] Not recorded {}: not a bash event", event);
        return;
    }

    auto *high = High(player);
    if (!high)
    {
        BBC_DEBUG_LOG("[BashMark] Not recorded {}: no high process", event);
        return;
    }

    auto *attack = FindRaceAttack(player, event);
    if (!attack)
    {
        BBC_DEBUG_LOG("[BashMark] Not recorded {}: race has no attack data", event);
        return;
    }

    // What the game's own bash leaves on the actor: the attack of the event and kBash. A second
    // Record in the same strike (wind-up turned into a power bash) replaces the first (rule R-2).
    high->attackData.reset(attack);
    auto *state = player->AsActorState();
    state->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kBash;

    if (state->GetAttackState() != RE::ATTACK_STATE_ENUM::kBash || CurrentAttack(player) != attack)
    {
        g_owned = false;
        g_attack = nullptr;
        BBC_DEBUG_LOG("[BashMark] Not recorded {}: state not kBash after record", event);
        return;
    }

    g_owned = true;
    g_attack = attack;
    BBC_DEBUG_LOG("[BashMark] Recorded {}: {}", event, Describe(player));
}

void BashMark::ClearIfOwned(RE::PlayerCharacter *player)
{
    if (!g_owned || !player)
        return;

    auto *state = player->AsActorState();
    const bool stateIsBash = state->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash;
    const bool attackIsRecorded = CurrentAttack(player) == g_attack;

    if (ShouldClear(g_owned, stateIsBash, attackIsRecorded))
    {
        state->actorState1.meleeAttackState = RE::ATTACK_STATE_ENUM::kNone;
        if constexpr (kClearResetsAttack)
        {
            if (auto *high = High(player))
                high->attackData.reset();
        }
        BBC_DEBUG_LOG("[BashMark] Cleared: state 6->0 attack={}", kClearResetsAttack ? "reset" : "kept");
    }
    else
    {
        BBC_DEBUG_LOG("[BashMark] Released: game took over ({})", Describe(player));
    }

    g_owned = false;
    g_attack = nullptr;
}

bool BashMark::IsAvailable()
{
    return g_available;
}

std::string BashMark::Describe(RE::PlayerCharacter *player)
{
    if (!player)
        return "no player";

    const auto state = static_cast<std::uint32_t>(player->AsActorState()->GetAttackState());

    std::string_view attack = "none";
    if (const auto *data = CurrentAttack(player); data && data->event.c_str())
        attack = data->event.c_str();

    const float stamina = player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina);

    return std::format("state={} attack={} stamina={:.1f}", state, attack, stamina);
}
