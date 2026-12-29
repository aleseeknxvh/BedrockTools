#include "autosprint.hpp"
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/MouseInputEvent.hpp>
#include <bedrocktools/events/LocalPlayerPreTickEvent.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/Functions.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <atomic>
#include <chrono>
#include <random>

namespace {
    std::atomic<bool> g_lmbHeld{false};
    std::chrono::steady_clock::time_point g_nextClickTime{};
    std::mt19937 g_rng{std::random_device{}()};
    std::uniform_int_distribution<int> g_delayDist{71, 83}; // 71–83 мс = 12–14 CPS
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "Holds sprint and auto-clicks (12-14 CPS) when holding LMB.") {}

void AutoSprintModule::onInit() {
    bedrocktools::events::bus().subscribe<bedrocktools::events::MouseInputEvent>([this](auto& event) {
        if (!enabled) {
            g_lmbHeld.store(false, std::memory_order_relaxed);
            return;
        }
        if (event.button == 1 || event.button == 0) {
            g_lmbHeld.store(event.down, std::memory_order_relaxed);
            if (event.down) {
                g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
            }
        }
    }, bedrocktools::events::EventPriority::First);

    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        if (g_lmbHeld.load(std::memory_order_relaxed)) {
            auto now = std::chrono::steady_clock::now();
            if (now >= g_nextClickTime) {
                g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

                using SwingFn = void (*)(void*);
                static auto swingFn = bedrocktools::sdk::function<SwingFn>(
                    bedrocktools::memory::SignatureId::LocalPlayerSwing
                );
                if (swingFn) {
                    swingFn(event.player);
                }
            }
        }
    }, bedrocktools::events::EventPriority::First);
}
