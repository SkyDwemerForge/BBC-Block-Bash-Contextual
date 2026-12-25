#include "Hooks.h"

#include "PCH.h"
#include "HookUtil.hpp"
#include "InputHandler.h"
#include "BashExecutor.h"
#include "AnimListener.h"
#include "Settings.h"

namespace Hooks
{
    namespace
    {
        struct PollInputDevicesHook
        {
            using Fn = void(RE::BSTEventSource<RE::InputEvent *> *, RE::InputEvent *const *);
            static inline std::uintptr_t func{0};

            static void thunk(RE::BSTEventSource<RE::InputEvent *> *a_dispatcher, RE::InputEvent *const *a_events)
            {
                InputHandler::OnInputPoll(a_events);

                if (func == 0)
                    return;

                reinterpret_cast<Fn *>(func)(a_dispatcher, a_events);
            }

            static void Install()
            {
                Hook::stl::write_call<PollInputDevicesHook>(REL::RelocationID(67315, 68617, 0xC519E0),
                                                            REL::VariantOffset(0x7B, 0x7B, 0x81));
            }
        };

        struct PlayerAnimGraphProcessEventHook
        {
            using Fn = RE::BSEventNotifyControl (*)(RE::BSTEventSink<RE::BSAnimationGraphEvent> *,
                                                    const RE::BSAnimationGraphEvent *,
                                                    RE::BSTEventSource<RE::BSAnimationGraphEvent> *);
            static inline Fn _orig{nullptr};

            static RE::BSEventNotifyControl thunk(RE::BSTEventSink<RE::BSAnimationGraphEvent> *a_this,
                                                  const RE::BSAnimationGraphEvent *a_ev,
                                                  RE::BSTEventSource<RE::BSAnimationGraphEvent> *a_src)
            {
                const auto ret = _orig ? _orig(a_this, a_ev, a_src) : RE::BSEventNotifyControl::kContinue;
                if (a_ev)
                {
                    AnimListener::HandleAnimEvent(a_ev);
                }
                return ret;
            }

            static void Install()
            {
                REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_PlayerCharacter[2]};
                const std::uintptr_t orig = vtbl.write_vfunc(1, thunk);
                _orig = reinterpret_cast<Fn>(orig);
            }
        };

        struct PlayerNotifyAnimationGraphHook
        {
            using Fn = bool (*)(RE::IAnimationGraphManagerHolder *, const RE::BSFixedString &);
            static inline Fn _orig{nullptr};

            static bool thunk(RE::IAnimationGraphManagerHolder *a_this, const RE::BSFixedString &a_eventName)
            {
                if (a_this == static_cast<RE::IAnimationGraphManagerHolder *>(RE::PlayerCharacter::GetSingleton()))
                {
                    const char *s = a_eventName.c_str();
                    const std::string_view tag = s ? s : "";

                    if(tag != "Collision_RecoilStop" && tag != "TDM_Turn_180" && tag != "turnStop")
                    BBC_DEBUG_LOG("[GraphNotify] event={}", tag);
                    if (tag == "bashStart" || tag == "bashPowerStart")
                    {
                        const bool own = BashExecutor::IsSendingOwnEvent();

                        BBC_DEBUG_LOG("[GraphNotify] event={} own={}", tag, own);

                        if (!own)
                        {
#ifdef BBC_DIAGNOSTICS
                            if (Settings::g_vanillaReference)
                            {
                                BBC_DEBUG_LOG("[GraphNotify] External bash allowed (vanilla reference)");
                                return _orig ? _orig(a_this, a_eventName) : false;
                            }
#endif
                            BBC_DEBUG_LOG("[GraphNotify] External bashStart detected");
                            return false;
                        }
                    }
                }

                return _orig ? _orig(a_this, a_eventName) : false;
            }

            static void Install()
            {
                REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_PlayerCharacter[3]};
                const std::uintptr_t orig = vtbl.write_vfunc(1, thunk);
                _orig = reinterpret_cast<Fn>(orig);
            }
        };
#ifdef BBC_DIAGNOSTICS
        // Diagnostics only: logs how every hit of the player reaches the damage calculation,
        // with BBC active or in the vanilla reference mode. It reads, never writes.
        struct HitDataPopulateHook
        {
            static void thunk(RE::HitData *a_this, RE::Actor *a_aggressor, RE::Actor *a_target,
                              RE::InventoryEntryData *a_weapon, bool a_leftHand)
            {
                func(a_this, a_aggressor, a_target, a_weapon, a_leftHand);

                auto *player = RE::PlayerCharacter::GetSingleton();
                if (!a_this || !player || a_aggressor != player)
                    return;

                std::string_view attack = "none";
                if (a_this->attackData && a_this->attackData->event.c_str())
                    attack = a_this->attackData->event.c_str();

                const char *target = a_target ? a_target->GetName() : nullptr;
                const auto &flags = a_this->flags;

                // The attack type keyword is what Disarming Bash checks (IsAttackType PowerAttackBash).
                const auto *attackType = a_this->attackData ? a_this->attackData->data.attackType : nullptr;

                // What the bash perks would apply to this target now. Only evaluates the conditions.
                RE::SpellItem *bashSpell = nullptr;
                if (a_target)
                    RE::BGSEntryPoint::HandleEntryPoint(RE::BGSEntryPoint::ENTRY_POINT::kApplyBashingSpell, a_aggressor,
                                                        a_target, &bashSpell);

                constexpr RE::FormID kDisarmingBash = 0x58F66;
                auto *disarmingBash = RE::TESForm::LookupByID<RE::BGSPerk>(kDisarmingBash);
                const bool hasDisarmingBash = disarmingBash && player->HasPerk(disarmingBash);

                // Raw words to compare the game's own bash with BBC's, field by field.
                const auto *actorState = player->AsActorState();
                std::uint32_t state1 = 0;
                std::uint32_t state2 = 0;
                std::memcpy(&state1, &actorState->actorState1, sizeof(state1));
                std::memcpy(&state2, &actorState->actorState2, sizeof(state2));
                const char *item = a_weapon && a_weapon->object ? a_weapon->object->GetName() : "none";
                // Disarm can only act on a target holding a weapon.
                bool targetDrawn = false;
                const char *targetWeapon = "none";
                if (a_target)
                {
                    targetDrawn = a_target->AsActorState()->IsWeaponDrawn();
                    if (auto *right = a_target->GetEquippedObject(false); right && right->As<RE::TESObjectWEAP>())
                        targetWeapon = right->GetName();
                }
                spdlog::info("[HitRaw] flags={:08X} leftHand={:d} item={} actorState1={:08X} actorState2={:08X} targetDrawn={:d} targetWeapon={}",
                             flags.underlying(), a_leftHand, item ? item : "?", state1, state2, targetDrawn,
                             targetWeapon ? targetWeapon : "?");

                spdlog::info("[Hit] player -> {}: attack={} state={} bash={:d} power={:d} disarm={:d} damage={:.2f} stagger={:.2f} type={:08X} bashSpell={:08X} disarmPerk={:d}",
                             target ? target : "?", attack,
                             static_cast<std::uint32_t>(player->AsActorState()->GetAttackState()),
                             flags.any(RE::HitData::Flag::kBash), flags.any(RE::HitData::Flag::kPowerAttack),
                             flags.any(RE::HitData::Flag::kDisarm), a_this->totalDamage, a_this->stagger,
                             attackType ? attackType->GetFormID() : 0, bashSpell ? bashSpell->GetFormID() : 0,
                             hasDisarmingBash);
            }

            static inline void (*func)(RE::HitData *, RE::Actor *, RE::Actor *, RE::InventoryEntryData *, bool){nullptr};

            static void Install()
            {
                // HitData::Populate (SE 42832 / AE 44001, as in CommonLib).
                Hook::stl::write_detour<HitDataPopulateHook>(REL::RelocationID(42832, 44001));
            }
        };
#endif
    }

    void Install_Hooks()
    {
        PollInputDevicesHook::Install();
        PlayerAnimGraphProcessEventHook::Install();
        PlayerNotifyAnimationGraphHook::Install();
#ifdef BBC_DIAGNOSTICS
        HitDataPopulateHook::Install();
        spdlog::info("[Hooks] Diagnostics: HitData::Populate detour installed");
#endif
    }
}