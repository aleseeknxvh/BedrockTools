#include "autosprint.hpp"
#include <bedrocktools/events/AttackEvent.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/GameModeActionEvent.hpp>
#include <bedrocktools/events/LocalPlayerPreTickEvent.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/Functions.hpp>
#include <bedrocktools/sdk/Offsets.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>

namespace {
    constexpr int kMouseLeft = 1;
    std::atomic<bool> g_mouseLmbHeld{false};
    std::atomic<bool> g_destroyHeld{false};
    void* g_lastGameMode = nullptr;

    std::chrono::steady_clock::time_point g_nextClickTime{};
    std::mt19937 g_rng{std::random_device{}()};
    std::uniform_int_distribution<int> g_delayDist{71, 83}; // 71–83 мс = 12–14 CPS
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "Holds sprint and auto-clicks (12-14 CPS) when holding LMB.") {}

bool AutoSprintModule::onMouseEvent(int button, bool isDown) {
    if (button == kMouseLeft) {
        if (!enabled) {
            g_mouseLmbHeld.store(false, std::memory_order_relaxed);
            return false;
        }
        g_mouseLmbHeld.store(isDown, std::memory_order_relaxed);
        if (isDown) {
            g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
        }
    }
    return false;
}

void AutoSprintModule::onInit() {
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::GameModeActionEvent>([this](auto& event) {
        if (event.gameMode) {
            g_lastGameMode = event.gameMode;
        }
        if (!enabled) {
            g_destroyHeld.store(false, std::memory_order_relaxed);
            return;
        }
        if (event.action == bedrocktools::events::GameModeAction::StartDestroyBlock ||
            event.action == bedrocktools::events::GameModeAction::Attack) {
            g_destroyHeld.store(true, std::memory_order_relaxed);
            g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
        } else if (event.action == bedrocktools::events::GameModeAction::StopDestroyBlock) {
            g_destroyHeld.store(false, std::memory_order_relaxed);
        }
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        // 1. Автоспринт
        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        // 2. Проверяем, зажата ли ЛКМ или кнопка удара
        bool holding = g_mouseLmbHeld.load(std::memory_order_relaxed) ||
                       g_destroyHeld.load(std::memory_order_relaxed);
        if (!holding) return;

        auto now = std::chrono::steady_clock::now();
        if (now < g_nextClickTime) return;
        g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

        // 3. Делаем взмах рукой (12–14 CPS)
        using PlayerSwingFn = bool (*)(void*, std::uint8_t);
        static auto swingFn = bedrocktools::sdk::function<PlayerSwingFn>(
            bedrocktools::memory::SignatureId::LocalPlayerSwing
        );
        if (swingFn) {
            swingFn(event.player, 0);
        }

        // 4. Если наведено на сущность (моба/игрока) — наносим удар с правильной сигнатурой из GameHooks.cpp
        if (g_lastGameMode != nullptr) {
            using LevelGetHitResultFn = void* (*)(void*);
            using HitResultGetEntityFn = void* (*)(void*);
            using AttackFn = bool (*)(void*, void*, bool, const void*);

            static auto getHitResultFn = bedrocktools::sdk::function<LevelGetHitResultFn>(
                bedrocktools::memory::SignatureId::LevelGetHitResult
            );
            static auto getEntityFn = bedrocktools::sdk::function<HitResultGetEntityFn>(
                bedrocktools::memory::SignatureId::HitResultGetEntity
            );
            static auto survivalAttackFn = bedrocktools::sdk::function<AttackFn>(
                bedrocktools::memory::SignatureId::SurvivalModeAttack
            );
            static auto gameModeAttackFn = bedrocktools::sdk::function<AttackFn>(
                bedrocktools::memory::SignatureId::GameModeAttack
            );

            void* levelPtr = *reinterpret_cast<void**>(
                reinterpret_cast<std::uintptr_t>(event.player) + bedrocktools::sdk::offsets::Actor::mLevel
            );

            if (levelPtr && getHitResultFn && getEntityFn) {
                void* hit = getHitResultFn(levelPtr);
                if (hit) {
                    int mType = *reinterpret_cast<int*>(
                        reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mType
                    );
                    if (mType == 1) {
                        void* targetEntity = getEntityFn(hit);
                        const void* hitPos = reinterpret_cast<const void*>(
                            reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mPos
                        );
                        if (targetEntity != nullptr) {
                            if (survivalAttackFn) {
                                survivalAttackFn(g_lastGameMode, targetEntity, true, hitPos);
                            } else if (gameModeAttackFn) {
                                gameModeAttackFn(g_lastGameMode, targetEntity, true, hitPos);
                            }
                        }
                    }
                }
            }
        }
    }, bedrocktools::events::EventPriority::First);
}
