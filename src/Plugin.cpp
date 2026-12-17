#include "PCH.h"

#include "InputListener.h"
#include "InputManagerAPI.h"
#include "Hooks.h"
#include "Settings.h"

int g_BlockActionID = -1;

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

int FindOrCreateAction(InputManagerAPI::IInputManager *api, const char *name)
{
    const size_t count = api->GetInputCount(0);

    BBC_DEBUG_LOG("[API] Searching for existing action '{}' among {} actions.", name, count);
    for (size_t i = 0; i < count; ++i)
    {
        const char *existing = api->GetInputName(0, static_cast<int>(i));
        if (existing && std::strcmp(existing, name) == 0)
        {
            BBC_DEBUG_LOG("[API] Found existing action '{}' with ID {}", name, i);
            return static_cast<int>(i);
        }
    }

    return api->CreateInput(0, name);
}

void SetupInputManagerAPI()
{
    using namespace InputManagerAPI;
    auto *api = RequestAPIDirect();
    if (!api)
    {
        spdlog::error("[API] Failed to obtain InputManager API!");
        return;
    }
    spdlog::info("[API] InputManager API obtained successfully!");

    g_BlockActionID = FindOrCreateAction(api, "Bash");

    api->UpdateListener(
        0,
        g_BlockActionID,
        "BlockBashContextual",
        "Double Tap to Bash | Hold second tap to Power Bash",
        true);

    if (auto tapInfo = api->GetActionInfo(g_BlockActionID); tapInfo.pcMainKey == 0 && tapInfo.gamepadMainKey == 0)
    {
        tapInfo.id = g_BlockActionID;
        tapInfo.name = "Bash";
        tapInfo.pcMainKey = 257;
        tapInfo.pcMainAction = 4;
        tapInfo.gamepadMainKey = 275;
        tapInfo.gamepadMainAction = 4;
        tapInfo.isValid = true;
        api->UpdateActionMapping(g_BlockActionID, tapInfo);
        spdlog::info("[API] Actions configured.");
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
            spdlog::info("[MSG] Getting the API");
            SetupInputManagerAPI();
            s_apiInitialized = true;
        }
        break;
    }
    case SKSE::MessagingInterface::kDataLoaded:
    {
        Settings::Load();
        spdlog::info("[MSG] kDataLoaded");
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