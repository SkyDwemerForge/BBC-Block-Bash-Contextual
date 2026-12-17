#include "ActionRegistry.h"

namespace
{
    using ActionRegistry::Capability;
    using InputManagerAPI::ActionInfo;
    using InputManagerAPI::ActionInfoV3;
    using InputManagerAPI::ActionUpdateResultV2;
    using InputManagerAPI::SequenceInfo;

    constexpr const char *kModName = "BlockBashContextual";
    constexpr const char *kBashName = "Bash";
    constexpr const char *kBashPurpose = "Shield/weapon bash";
    constexpr const char *kPowerBashName = "Power Bash";
    constexpr const char *kPowerBashPurpose = "Power bash (normal bash without the Power Bash perk when required)";

    // Block button: right mouse button on PC, left trigger on the gamepad (266 + 9).
    constexpr std::uint32_t kPcBlockKey = 257;
    constexpr std::uint32_t kGamepadBlockKey = 275;

    constexpr int kActionTap = 1;
    constexpr int kActionHold = 2;
    constexpr int kActionPress = 4;
    constexpr int kActionDown = InputManagerAPI::kActionStateDown;

    // Most time allowed between the tap and the hold of the Power Bash sequence.
    constexpr float kPowerBashStepGap = 0.30f;
    // Power Bash timings: a shorter hold than the Input Manager default (0.30 s), so the power
    // bash comes sooner. Custom timings always carry both values; the tap window keeps the
    // Input Manager default.
    constexpr float kPowerBashHoldDuration = 0.20f;
    constexpr float kPowerBashTapWindow = 0.35f;

    ActionRegistry::ActionIds g_ids;
    Capability g_capability = Capability::None;
    InputManagerAPI::IInputManager *g_api = nullptr;
    InputManagerAPI::IInputManagerV2 *g_apiV2 = nullptr;
    InputManagerAPI::IInputManagerV3 *g_apiV3 = nullptr;

    const char *ToString(Capability capability)
    {
        switch (capability)
        {
        case Capability::Legacy:
            return "Legacy";
        case Capability::V3:
            return "V3";
        default:
            return "None";
        }
    }

    // Action IDs are their index in the Input Manager list.
    int FindAction(const char *name)
    {
        const size_t count = g_api->GetInputCount(0);
        for (size_t i = 0; i < count; ++i)
        {
            const char *existing = g_api->GetInputName(0, static_cast<int>(i));
            if (existing && std::strcmp(existing, name) == 0)
                return static_cast<int>(i);
        }
        return -1;
    }

    // Finds the action by its exact name, creating it when missing, and registers BBC as its
    // listener. No gesture restriction is sent, so any gesture can be mapped (FR-002).
    int RegisterAction(const char *name, const char *purpose)
    {
        int id = FindAction(name);
        const bool created = id < 0;
        if (created)
            id = g_api->CreateInput(0, name);

        if (id < 0)
        {
            spdlog::error("[API] Could not create the '{}' action.", name);
            return -1;
        }

        g_api->UpdateListener(0, id, kModName, purpose, true);
        spdlog::info("[API] Action '{}' {} with ID {}.", name, created ? "created" : "found", id);
        return id;
    }

    bool CheckResult(const char *name, const ActionUpdateResultV2 &result)
    {
        if (!result.success)
        {
            spdlog::error("[API] Failed to apply the mapping of '{}': code {} ({}).", name,
                          static_cast<std::uint32_t>(result.code), result.message);
            return false;
        }
        return true;
    }

    bool ApplyMapping(int id, const char *name, ActionInfo mapping)
    {
        mapping.id = id;
        mapping.name = name;
        mapping.isValid = true;

        if (g_apiV2)
            return CheckResult(name, g_apiV2->UpdateActionMappingV2(id, mapping));

        if (!g_api->UpdateActionMapping(id, mapping))
        {
            spdlog::error("[API] Failed to apply the mapping of '{}'.", name);
            return false;
        }
        return true;
    }

    bool ApplyMappingV3(int id, const char *name, ActionInfoV3 info)
    {
        info.structSize = sizeof(ActionInfoV3);
        info.mapping.id = id;
        info.mapping.name = name;
        info.mapping.isValid = true;
        return CheckResult(name, g_apiV3->UpdateActionMappingV3(id, info));
    }

    bool ReadActionV3(int id, ActionInfoV3 &out)
    {
        out = {};
        out.structSize = sizeof(ActionInfoV3);
        return g_apiV3->GetActionInfoV3(id, out);
    }

    // Main key only, no modifier.
    ActionInfo WithMainTrigger(ActionInfo m, int action, int count)
    {
        m.pcMainKey = kPcBlockKey;
        m.pcMainAction = action;
        m.pcMainTapCount = count;
        m.pcModifierKey = 0;
        m.pcModAction = 0;
        m.pcModTapCount = 0;
        m.gamepadMainKey = kGamepadBlockKey;
        m.gamepadMainAction = action;
        m.gamepadMainTapCount = count;
        m.gamepadModifierKey = 0;
        m.gamepadModAction = 0;
        m.gamepadModTapCount = 0;
        return m;
    }

    // Tap on the key, then hold the same key, at most kPowerBashStepGap apart.
    SequenceInfo TapThenHold(std::uint32_t key)
    {
        SequenceInfo s{};
        s.enabled = 1;
        s.stepCount = 2;
        s.stepGap = kPowerBashStepGap;
        s.steps[0] = {key, kActionTap, 1};
        s.steps[1] = {key, kActionHold, 1};
        return s;
    }

    bool IsTapThenHold(const SequenceInfo &s, std::uint32_t key)
    {
        return s.enabled != 0 && s.stepCount == 2 && s.steps[0].key == key && s.steps[0].state == kActionTap &&
               s.steps[0].count == 1 && s.steps[1].key == key && s.steps[1].state == kActionHold &&
               std::abs(s.stepGap - kPowerBashStepGap) < 0.001f;
    }

    void WithPowerBashTimings(ActionInfo &m)
    {
        m.useCustomTimings = true;
        m.holdDuration = kPowerBashHoldDuration;
        m.tapWindow = kPowerBashTapWindow;
    }

    bool IsPowerBashUnmapped()
    {
        if (g_ids.powerBash < 0)
            return false;

        if (ActionInfoV3 info; g_apiV3 && ReadActionV3(g_ids.powerBash, info))
            return ActionRegistry::IsUnmapped(info);
        return ActionRegistry::IsUnmapped(g_api->GetActionInfo(g_ids.powerBash));
    }

    // V3: Bash = Down x2 on block, so the wind-up starts on the second press.
    void SetupBashMappingV3(bool powerBashExistedBeforeLoad)
    {
        ActionInfoV3 info;
        if (!ReadActionV3(g_ids.bash, info))
        {
            spdlog::error("[API] Could not read the mapping of 'Bash'.");
            return;
        }

        const bool noSequence = !ActionRegistry::IsSequenceActive(info.pcSequence) &&
                                !ActionRegistry::IsSequenceActive(info.gamepadSequence);
        const char *reason = nullptr;

        if (ActionRegistry::IsUnmapped(info))
            reason = "Applied the default Bash mapping (Down x2 on block).";
        // Older BBC versions only had "Bash", mapped to Press on block. Migrate it once, when
        // "Power Bash" did not exist yet (FR-010).
        else if (noSequence && !powerBashExistedBeforeLoad && ActionRegistry::IsLegacyDefault(info.mapping))
            reason = "Migrated legacy Bash mapping (Press on block) to the new defaults.";
        // A load with an older Input Manager left Tap x2 on Bash and Power Bash unmapped: the
        // player configured neither, so both get the V3 defaults.
        else if (noSequence && ActionRegistry::IsLegacyTapDefault(info.mapping) && IsPowerBashUnmapped())
            reason = "Upgraded the Bash default (Tap x2 on block) to Down x2 on block.";

        if (!reason)
        {
            spdlog::info("[API] Kept the existing Bash mapping.");
            return;
        }

        info.mapping = WithMainTrigger(info.mapping, kActionDown, 2);
        info.pcSequence.enabled = 0;
        info.gamepadSequence.enabled = 0;
        if (ApplyMappingV3(g_ids.bash, kBashName, info))
            spdlog::info("[API] {}", reason);
    }

    // Legacy: Bash = Tap x2 on block.
    void SetupBashMappingLegacy(bool powerBashExistedBeforeLoad)
    {
        const ActionInfo current = g_api->GetActionInfo(g_ids.bash);
        const char *reason = nullptr;

        if (ActionRegistry::IsUnmapped(current))
            reason = "Applied the default Bash mapping (Tap x2 on block).";
        else if (!powerBashExistedBeforeLoad && ActionRegistry::IsLegacyDefault(current))
            reason = "Migrated legacy Bash mapping (Press on block) to the new defaults.";

        if (!reason)
        {
            spdlog::info("[API] Kept the existing Bash mapping.");
            return;
        }

        if (ApplyMapping(g_ids.bash, kBashName, WithMainTrigger(current, kActionTap, 2)))
            spdlog::info("[API] {}", reason);
    }

    // V3: Power Bash = sequence [Tap, Hold] on block.
    void SetupPowerBashMappingV3()
    {
        ActionInfoV3 info;
        if (!ReadActionV3(g_ids.powerBash, info))
        {
            spdlog::error("[API] Could not read the mapping of 'Power Bash'.");
            return;
        }

        if (ActionRegistry::IsUnmapped(info))
        {
            info.pcSequence = TapThenHold(kPcBlockKey);
            info.gamepadSequence = TapThenHold(kGamepadBlockKey);
            WithPowerBashTimings(info.mapping);
            if (ApplyMappingV3(g_ids.powerBash, kPowerBashName, info))
                spdlog::info("[API] Applied the default Power Bash mapping (tap then hold on block, {:.2f} s apart, "
                             "hold {:.2f} s).",
                             kPowerBashStepGap, kPowerBashHoldDuration);
            return;
        }

        // An earlier BBC build applied the same sequence without custom timings: add them.
        if (IsTapThenHold(info.pcSequence, kPcBlockKey) && IsTapThenHold(info.gamepadSequence, kGamepadBlockKey) &&
            !info.mapping.useCustomTimings)
        {
            WithPowerBashTimings(info.mapping);
            if (ApplyMappingV3(g_ids.powerBash, kPowerBashName, info))
                spdlog::info("[API] Applied the default Power Bash timings (hold {:.2f} s).", kPowerBashHoldDuration);
            return;
        }

        spdlog::info("[API] Kept the existing Power Bash mapping.");
    }

    void SetupPowerBashMappingLegacy()
    {
        if (!ActionRegistry::IsUnmapped(g_api->GetActionInfo(g_ids.powerBash)))
        {
            spdlog::info("[API] Kept the existing Power Bash mapping.");
            return;
        }

        // Tap-then-hold on the same key needs the V3 API (FR-012).
        spdlog::warn("[API] Power Bash has no default mapping because the installed Input Manager does not "
                     "support tap-then-hold. Map 'Power Bash' in the Input Manager menu, or update the Input "
                     "Manager.");
    }
}

void ActionRegistry::Setup()
{
    g_apiV3 = InputManagerAPI::RequestAPIDirectV3();
    if (g_apiV3 && g_apiV3->GetAPIVersion() < InputManagerAPI::kAPIVersion3)
        g_apiV3 = nullptr;
    g_apiV2 = g_apiV3 ? g_apiV3 : InputManagerAPI::RequestAPIDirectV2();
    g_api = g_apiV2 ? g_apiV2 : InputManagerAPI::RequestAPIDirect();

    if (!g_api)
    {
        g_capability = Capability::None;
        spdlog::error("[API] Input Manager not found: the Bash and Power Bash actions are not registered.");
        return;
    }

    g_capability = g_apiV3 ? Capability::V3 : Capability::Legacy;
    spdlog::info("[API] Input Manager capability: {} (API {}).", ToString(g_capability),
                 g_apiV2 ? g_apiV2->GetAPIVersion() : InputManagerAPI::kAPIVersion1);

    g_ids.bash = RegisterAction(kBashName, kBashPurpose);

    // Checked before "Power Bash" is created: a missing action means an install from an older
    // BBC version, whose Bash mapping may be the legacy default.
    const bool powerBashExistedBeforeLoad = FindAction(kPowerBashName) >= 0;
    g_ids.powerBash = RegisterAction(kPowerBashName, kPowerBashPurpose);

    // Bash first: its upgrade checks whether Power Bash is still unmapped.
    if (g_ids.bash >= 0)
    {
        if (g_capability == Capability::V3)
            SetupBashMappingV3(powerBashExistedBeforeLoad);
        else
            SetupBashMappingLegacy(powerBashExistedBeforeLoad);
    }

    if (g_ids.powerBash >= 0)
    {
        if (g_capability == Capability::V3)
            SetupPowerBashMappingV3();
        else
            SetupPowerBashMappingLegacy();
    }
}

const ActionRegistry::ActionIds &ActionRegistry::Ids()
{
    return g_ids;
}

ActionRegistry::Capability ActionRegistry::GetCapability()
{
    return g_capability;
}

bool ActionRegistry::FiresOnKeyDown(int actionID, bool gamepad)
{
    if (!g_api || actionID < 0)
        return false;

    int mainAction = 0;
    if (ActionInfoV3 info; g_apiV3 && ReadActionV3(actionID, info))
    {
        // A sequence fires on its last step; treat it as an instant trigger.
        if (IsSequenceActive(gamepad ? info.gamepadSequence : info.pcSequence))
            return false;
        mainAction = gamepad ? info.mapping.gamepadMainAction : info.mapping.pcMainAction;
    }
    else
    {
        const ActionInfo legacy = g_api->GetActionInfo(actionID);
        mainAction = gamepad ? legacy.gamepadMainAction : legacy.pcMainAction;
    }

    return mainAction == kActionPress || mainAction == kActionDown;
}
