#include "autosprint.hpp"
#include <bedrocktools/events/AttackEvent.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/LocalPlayerPreTickEvent.hpp>
#include <bedrocktools/sdk/Offsets.hpp>
#include <bedrocktools/sdk/Types.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace {
    std::atomic<bool> g_sprintResetActive{false};
    std::chrono::steady_clock::time_point g_sprintResumeTime{};
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "AutoSprint + Legit W-Tap & Trade Auto-Crit (releases sprint when falling/trading).") {}

bool AutoSprintModule::onMouseEvent(int /*button*/, bool /*isDown*/) {
    return false;
}

void AutoSprintModule::onInit() {
    // 1. При каждом ударе по врагу запускаем сброс спринта (W-Tap / Crit window на 65 мс)
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([this](auto& event) {
        if (!enabled || !event.target) return;
        g_sprintResetActive.store(true, std::memory_order_relaxed);
        g_sprintResumeTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(65);
    }, bedrocktools::events::EventPriority::First);

    // 2. В каждом тике проверяем вертикальную скорость (падение) и таймер W-Tap
    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (!input) return;

        auto now = std::chrono::steady_clock::now();
        bool isFalling = false;

        // Читаем указатель на StateVectorComponent (по смещению 0x228)
        auto* stateVec = *reinterpret_cast<bedrocktools::sdk::Vec3**>(
            reinterpret_cast<std::uintptr_t>(event.player) + bedrocktools::sdk::offsets::Actor::mStateVectorComponent
        );
        if (stateVec != nullptr) {
            // stateVec[0] = pos, stateVec[1] = posPrev, stateVec[2] = velocity
            float deltaY = stateVec[0].y - stateVec[1].y;
            float velY = stateVec[2].y;
            // Если игрок падает вниз (после подброса от удара в размене или прыжка)
            if (deltaY < -0.02f || velY < -0.10f) {
                isFalling = true;
            }
        }

        // Проверяем, активен ли сейчас сброс спринта после удара (W-Tap)
        bool wTapHolding = false;
        if (g_sprintResetActive.load(std::memory_order_relaxed)) {
            if (now < g_sprintResumeTime) {
                wTapHolding = true;
            } else {
                g_sprintResetActive.store(false, std::memory_order_relaxed);
            }
        }

        // Если игрок падает в размене или идет окно W-Tap — отпускаем спринт, чтобы прошел крит 1.5x
        if (isFalling || wTapHolding) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, false);
        } else {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }
    }, bedrocktools::events::EventPriority::First);
}
