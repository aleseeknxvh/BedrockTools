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
    void* g_lastArg2 = nullptr;
    void* g_lastArg3 = nullptr;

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
    // Запоминаем gameMode и аргументы из реальной атаки игрока
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
        g_lastArg2 = event.argument2;
        g_lastArg3 = event.argument3;
    });

    // Ловим начало/конец зажатия кнопки удара (работает и для мыши, и для кнопок Pojav)
    bedrocktools::events::bus().subscribe<bedrocktools::events::GameModeActionEvent>([this](auto& event) {
        if (event.gameMode) {
            g_lastGameMode = event.gameMode;
        }
        if (!enabled) {
            g_destroyHeld.store(false, std::memory_order_relaxed);
            return;
        }
        if (event.action == bedrocktools::events::GameModeAction::StartDestroyBlock) {
            g_destroyHeld.store(true, std::memory_order_relaxed);
            g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
        } else if (event.action == bedrocktools::events::GameModeAction::StopDestroyBlock) {
            g_destroyHeld.store(false, std::memory_order_relaxed);
        }
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        // 1. Включаем автоспринт
        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        // 2. Проверяем удержание ЛКМ / кнопки удара
        bool holding = g_mouseLmbHeld.load(std::memory_order_relaxed) ||
                       g_destroyHeld.load(std::memory_order_relaxed);

        if (!holding) return;

        auto now = std::chrono::steady_clock::now();
        if (now < g_nextClickTime) return;
        g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

        // 3. Взмах рукой (12–14 CPS)
        using PlayerSwingFn = bool (*)(void*, std::uint8_t);
        static auto swingFn = bedrocktools::sdk::function<PlayerSwingFn>(
            bedrocktools::memory::SignatureId::LocalPlayerSwing
        );
        if (swingFn) {
            swingFn(event.player, 0);
        }

        // 4. Проверяем цель под прицелом и наносим реальный удар
        if (g_lastGameMode != nullptr) {
            using LevelGetHitResultFn = void* (*)(void*);
            using HitResultGetEntityFn = void* (*)(void*);
            using GameModeAttackFn = bool (*)(void*, void*, void*, void*);

            static auto getHitResultFn = bedrocktools::sdk::function<LevelGetHitResultFn>(
                bedrocktools::memory::SignatureId::LevelGetHitResult
            );
            static auto getEntityFn = bedrocktools::sdk::function<HitResultGetEntityFn>(
                bedrocktools::memory::SignatureId::HitResultGetEntity
            );
            static auto survivalAttackFn = bedrocktools::sdk::function<GameModeAttackFn>(
                bedrocktools::memory::SignatureId::SurvivalModeAttack
            );
            static auto gameModeAttackFn = bedrocktools::sdk::function<GameModeAttackFn>(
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
                    if (mType == 1) { // 1 = наведено на сущность (Entity)
                        void* targetEntity = getEntityFn(hit);
                        if (targetEntity != nullptr) {
                            if (survivalAttackFn) {
                                survivalAttackFn(g_lastGameMode, targetEntity, g_lastArg2, g_lastArg3);
                            } else if (gameModeAttackFn) {
                                gameModeAttackFn(g_lastGameMode, targetEntity, g_lastArg2, g_lastArg3);
                            }
                        }
                    }
                }
            }
        }
    }, bedrocktools::events::EventPriority::First);
}
