#include "InputHandler.h"
#include "BashExecutor.h"

namespace
{
    bool g_lastPressWasGamepad = false;
}

void InputHandler::OnInputPoll(RE::InputEvent *const *events)
{
    for (auto *event = events ? *events : nullptr; event; event = event->next)
    {
        if (const auto *button = event->AsButtonEvent(); button && button->IsDown())
            g_lastPressWasGamepad = button->GetDevice() == RE::INPUT_DEVICE::kGamepad;
    }

    BashExecutor::Tick();
}

bool InputHandler::LastPressWasGamepad()
{
    return g_lastPressWasGamepad;
}
