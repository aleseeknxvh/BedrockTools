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
#include <cmath>
#include <cstdint>
#include <random>

namespace {
    constexpr int kMouseLeft = 1;
    std::atomic<bool> g_mouseLmbHeld{false};
    std::atomic<bool> g_actionHeld{false};
    std::atomic<bool> g_isSyntheticAttack{false};
    void* g_lastGameMode = nullptr;

    std::chrono::steady_clock::time_point g_nextClickTime{};
    std::mt19937 g_rng{std::random_device{}()};
    std::uniform_int_distribution<int> g_delayDist{75, 88}; // ~11.5–13.3 CPS (не кикает сервер)
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "Holds sprint and legit auto-clicks (12-13 CPS) while holding attack.") {}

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
    // Запоминаем gameMode при первом реальном ударе и запускаем удержание (и для мыши, и для Pojav)
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([this](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
        if (!enabled || g_isSyntheticAttack.load(std::memory_order_relaxed)) return;

        g_actionHeld.store(true, std::memory_order_relaxed);
        g_nextClickTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_delayDist(g_rng));
    });

    // Ловим начало и конец удержания кнопки удара на уровне движка игры
    bedrocktools::events::bus().subscribe<bedrocktools::events::GameModeActionEvent>([this](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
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

        // 1. Автоспринт
        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        // 2. Работаем пока зажата кнопка (срабатывает и на мыши, и на кнопках Pojav)
        bool holding = g_mouseLmbHeld.load(std::memory_order_relaxed) ||
                       g_actionHeld.load(std::memory_order_relaxed);
        if (!holding) return;

        auto now = std::chrono::steady_clock::now();
        if (now < g_nextClickTime) return;
        g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

        using PlayerSwingFn = bool (*)(void*, std::uint8_t);
        using LevelGetHitResultFn = void* (*)(void*);
        using HitResultGetEntityFn = void* (*)(void*);
        using AttackFn = bool (*)(void*, void*, bool, const void*);

        static auto swingFn = bedrocktools::sdk::function<PlayerSwingFn>(
            bedrocktools::memory::SignatureId::LocalPlayerSwing
        );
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

        // 3. Обычный взмах рукой
        if (swingFn) {
            swingFn(event.player, 0);
        }

        // 4. Если прицел наведен на сущность (mType == 1) в пределах 3.2 блока — проводим удар
        // Если прицел на блоке (mType == 0) — не вызываем StopDestroyBlock, чтобы сервер не кикал за спам пакетами!
        if (g_lastGameMode != nullptr && getHitResultFn && getEntityFn) {
            void* levelPtr = *reinterpret_cast<void**>(
                reinterpret_cast<std::uintptr_t>(event.player) + bedrocktools::sdk::offsets::Actor::mLevel
            );
            if (levelPtr) {
                void* hit = getHitResultFn(levelPtr);
                if (hit) {
                    int mType = *reinterpret_cast<int*>(
                        reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mType
                    );
                    if (mType == 1) {
                        void* targetEntity = getEntityFn(hit);
                        if (targetEntity != nullptr && targetEntity != event.player) {
                            bedrocktools::sdk::Vec3 startPos = *reinterpret_cast<bedrocktools::sdk::Vec3*>(
                                reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mStartPos
                            );
                            bedrocktools::sdk::Vec3 pos = *reinterpret_cast<bedrocktools::sdk::Vec3*>(
                                reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mPos
                            );
                            float dx = startPos.x - pos.x;
                            float dy = startPos.y - pos.y;
                            float dz = startPos.z - pos.z;
                            float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

                            if (dist <= 3.2f) {
                                const void* hitPos = reinterpret_cast<const void*>(
                                    reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mPos
                                );
                                g_isSyntheticAttack.store(true, std::memory_order_relaxed);
                                if (survivalAttackFn) {
                                    survivalAttackFn(g_lastGameMode, targetEntity, true, hitPos);
                                } else if (gameModeAttackFn) {
                                    gameModeAttackFn(g_lastGameMode, targetEntity, true, hitPos);
                                }
                                g_isSyntheticAttack.store(false, std::memory_order_relaxed);
                            }
                        }
                    }
                }
            }
        }
    }, bedrocktools::events::EventPriority::First);
}
