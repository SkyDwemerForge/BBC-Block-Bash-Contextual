#include "PCH.h"

#include "ActionRegistry.h"
#include "BashMark.h"
#include "InputListener.h"
#include "Hooks.h"
#include "Settings.h"

void InitializeLogger()
{
    if (auto path = SKSE::log::log_directory())
    {
        *path /= "BlockBashContextual.log";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
        auto logger = std::make_shared<spdlog::logger>("global", sink);

        spdlog::set_default_logger(logger);
        spdlog::set_level(spdlog::level::info);
        spdlog::flush_on(spdlog::level::info);

        spdlog::info("BlockBashContextual started.");
    }
}

void GlobalMessageHandler(SKSE::MessagingInterface::Message *msg)
{
    if (!msg)
        return;

    switch (msg->type)
    {
    case SKSE::MessagingInterface::kNewGame:
    case SKSE::MessagingInterface::kPostLoadGame:
    {
        static bool s_apiInitialized = false;
        if (!s_apiInitialized)
        {
            spdlog::info("[MSG] Registering the Input Manager actions");
            ActionRegistry::Setup();
            s_apiInitialized = true;
        }
        break;
    }
    case SKSE::MessagingInterface::kDataLoaded:
    {
        Settings::Load();
        spdlog::info("[MSG] kDataLoaded");
        BashMark::Init();
        Hooks::Install_Hooks();
        spdlog::info("[MSG] Hooks installed.");
        InputListener::InputListener::Register();
        spdlog::info("[MSG] Listener registered.");
        break;
    }
    default:
        break;
    }
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface *skse)
{
    SKSE::Init(skse);
    InitializeLogger();
    if (const auto mi = SKSE::GetMessagingInterface())
    {
        mi->RegisterListener(GlobalMessageHandler);
    }

    return true;
}