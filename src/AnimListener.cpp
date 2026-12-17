#include "AnimListener.h"
#include "BashExecutor.h"

void AnimListener::HandleAnimEvent(const RE::BSAnimationGraphEvent *ev)
{
    if (!ev || !ev->holder)
        return;

    if (auto *actor = ev->holder->As<RE::Actor>();
        actor != RE::PlayerCharacter::GetSingleton())
    {
        return;
    }

    BashExecutor::OnAnimEvent({ev->tag.c_str(), ev->tag.size()});
}
