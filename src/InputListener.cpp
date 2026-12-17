#include "InputListener.h"

#include "ActionRegistry.h"
#include "BashExecutor.h"
#include "InputHandler.h"

// The Input Manager recognizes the gestures; BBC only reacts to the recognized actions and keeps
// no timing of its own (FR-003). The release of a Bash that fired on key down (Down or Press)
// decides between the normal bash and a Power Bash still being recognized on the same key.
RE::BSEventNotifyControl InputListener::InputListener::ProcessEvent(
    const SKSE::ModCallbackEvent *a_event,
    RE::BSTEventSource<SKSE::ModCallbackEvent> *)
{
    if (!a_event)
        return RE::BSEventNotifyControl::kContinue;

    const std::string_view eventName{a_event->eventName.c_str()};
    const auto actionID = static_cast<int>(a_event->numArg);
    const auto &ids = ActionRegistry::Ids();

    if (eventName == "InputManager_ActionTriggered")
    {
        if (actionID == ids.bash)
        {
            const bool awaitRelease = ActionRegistry::FiresOnKeyDown(ids.bash, InputHandler::LastPressWasGamepad());
            BBC_DEBUG_LOG("[Input] Action 'Bash' received (awaitRelease={})", awaitRelease);
            [[maybe_unused]] const bool started = BashExecutor::Request(BashExecutor::Kind::Bash, awaitRelease);
            BBC_DEBUG_LOG("[Input] Action 'Bash' {}", started ? "accepted" : "ignored");
        }
        else if (actionID == ids.powerBash)
        {
            BBC_DEBUG_LOG("[Input] Action 'Power Bash' received");
            [[maybe_unused]] const bool started = BashExecutor::Request(BashExecutor::Kind::PowerBash);
            BBC_DEBUG_LOG("[Input] Action 'Power Bash' {}", started ? "accepted" : "ignored");
        }
    }
    else if (eventName == "InputManager_ActionReleased" && actionID == ids.bash && ids.bash >= 0)
    {
        BBC_DEBUG_LOG("[Input] Action 'Bash' released");
        BashExecutor::OnBashReleased();
    }

    return RE::BSEventNotifyControl::kContinue;
}
