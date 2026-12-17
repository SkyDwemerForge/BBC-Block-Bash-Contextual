#pragma once
#include "PCH.h"

namespace InputHandler
{
    // Called once per input poll, before the game dispatches the input events.
    void OnInputPoll(RE::InputEvent *const *events);

    // Whether the last key pressed came from the gamepad.
    bool LastPressWasGamepad();
}
