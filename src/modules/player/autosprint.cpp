#include "autosprint.hpp"
#include <bedrocktools/events/AttackEvent.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/LocalPlayerPreTickEvent.hpp>
#include <bedrocktools/sdk/Offsets.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace {
    std::atomic<bool> g_sprintResetActive{false};
    std::chrono::steady_clock::time_point g_sprintResumeTime{};
    float g_prevPosY = 0.0f;
    bool g_hasPrevPos = false;
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "AutoSprint + Legit W-Tap & Trade Auto-Crit (releases sprint when falling/trading).") {}

bool AutoSprintModule::onMouseEvent(int /*button*/, bool /*isDown*/) {
    return false;
}

void AutoSprintModule::onInit() {
    // 1. При каждом ударе по врагу запускаем короткий сброс спринта (W-Tap / Crit window на 65 мс)
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([this](auto& event) {
        if (!enabled || !event.target) return;
        g_sprintResetActive.store(true, std::memory_order_relaxed);
        g_sprintResumeTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(65);
    }, bedrocktools::events::EventPriority::First);

    // 2. В каждом тике проверяем движение по вертикали (падение в размене) и таймер W-Tap
    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (!input) return;

        auto now = std::chrono::steady_clock::now();

        // Определяем, падает ли игрок вниз (после подброса от удара в размене или прыжка)
        bool isFalling = false;
        bedrocktools::sdk::Vec3 pos = *reinterpret_cast<bedrocktools::sdk::Vec3*>(
            reinterpret_cast<std::uintptr_t>(event.player) + bedrocktools::sdk::offsets::Actor::mPos
        );

        if (g_hasPrevPos) {
            float deltaY = pos.y - g_prevPosY;
            // Если координата Y уменьшается (игрок падает вниз), отключаем спринт для чистого крита
            if (deltaY < -0.02f) {
                isFalling = true;
            }
        }
        g_prevPosY = pos.y;
        g_hasPrevPos = true;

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
