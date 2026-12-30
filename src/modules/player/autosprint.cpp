#include "autosprint.hpp"
#include <bedrocktools/events/AttackEvent.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/GameModeActionEvent.hpp>
#include <bedrocktools/events/LocalPlayerPreTickEvent.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/Functions.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>

namespace {
    constexpr int kMouseLeft = 1;
    std::atomic<bool> g_mouseLmbHeld{false};
    std::atomic<bool> g_actionHeld{false};

    std::chrono::steady_clock::time_point g_nextClickTime{};
    std::mt19937 g_rng{std::random_device{}()};
    std::uniform_int_distribution<int> g_delayDist{75, 88}; // ~12–13 CPS
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "Holds sprint and auto-clicks (12-13 CPS) when holding attack.") {}

bool AutoSprintModule::onMouseEvent(int button, bool isDown) {
    if (button == kMouseLeft) {
        if (!enabled) {
            g_mouseLmbHeld.store(false, std::memory_order_relaxed);
            g_actionHeld.store(false, std::memory_order_relaxed);
            return false;
        }
        g_mouseLmbHeld.store(isDown, std::memory_order_relaxed);
        if (isDown) {
            g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
        } else {
            g_actionHeld.store(false, std::memory_order_relaxed);
        }
    }
    return false;
}

void AutoSprintModule::onInit() {
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([this](auto&) {
        if (!enabled) return;
        g_actionHeld.store(true, std::memory_order_relaxed);
        g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::GameModeActionEvent>([this](auto& event) {
        if (!enabled) {
            g_actionHeld.store(false, std::memory_order_relaxed);
            return;
        }

        if (event.action == bedrocktools::events::GameModeAction::StartDestroyBlock) {
            g_actionHeld.store(true, std::memory_order_relaxed);
            g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
        } else if (event.action == bedrocktools::events::GameModeAction::StopDestroyBlock ||
                   event.action == bedrocktools::events::GameModeAction::StartBuildBlock ||
                   event.action == bedrocktools::events::GameModeAction::UseItem) {
            g_actionHeld.store(false, std::memory_order_relaxed);
        }
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        bool holding = g_mouseLmbHeld.load(std::memory_order_relaxed) ||
                       g_actionHeld.load(std::memory_order_relaxed);
        if (!holding) return;

        auto now = std::chrono::steady_clock::now();
        if (now < g_nextClickTime) return;
        g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

        using PlayerSwingFn = bool (*)(void*, std::uint8_t);
        static auto swingFn = bedrocktools::sdk::function<PlayerSwingFn>(
            bedrocktools::memory::SignatureId::LocalPlayerSwing
        );
        if (swingFn) {
            swingFn(event.player, 0);
        }
    }, bedrocktools::events::EventPriority::First);
}
