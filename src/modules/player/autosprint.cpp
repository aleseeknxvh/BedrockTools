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
    std::atomic<bool> g_isSyntheticAttack{false};
    void* g_lastGameMode = nullptr;

    std::chrono::steady_clock::time_point g_nextClickTime{};
    std::mt19937 g_rng{std::random_device{}()};
    std::uniform_int_distribution<int> g_delayDist{71, 83}; // 71–83 мс = 12–14 CPS
}

AutoSprintModule::AutoSprintModule()
    : Module("AutoSprint", "Holds sprint and legit auto-clicks (12-14 CPS) only while holding LMB.") {}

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
    // Запоминаем указатель на gameMode для остановки копания и обычных ударов
    bedrocktools::events::bus().subscribe<bedrocktools::events::AttackEvent>([](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::GameModeActionEvent>([](auto& event) {
        if (event.gameMode) g_lastGameMode = event.gameMode;
    });

    bedrocktools::events::bus().subscribe<bedrocktools::events::LocalPlayerPreTickEvent>([this](auto& event) {
        if (!enabled || !event.player) return;

        // 1. Автоспринт
        auto* input = bedrocktools::sdk::moveInputComponent(event.player);
        if (input) {
            input->mRawInputState.set(MoveInputState::Flag::SprintDown, true);
        }

        // 2. Работаем ТОЛЬКО пока физически зажата ЛКМ
        if (!g_mouseLmbHeld.load(std::memory_order_relaxed)) {
            return;
        }

        auto now = std::chrono::steady_clock::now();
        if (now < g_nextClickTime) {
            return;
        }
        g_nextClickTime = now + std::chrono::milliseconds(g_delayDist(g_rng));

        using PlayerSwingFn = bool (*)(void*, std::uint8_t);
        using LevelGetHitResultFn = void* (*)(void*);
        using HitResultGetEntityFn = void* (*)(void*);
        using AttackFn = bool (*)(void*, void*, bool, const void*);
        using StopDestroyBlockFn = void (*)(void*, const void*);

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
        static auto stopDestroyFn = bedrocktools::sdk::function<StopDestroyBlockFn>(
            bedrocktools::memory::SignatureId::GameModeStopDestroyBlock
        );

        // 3. Делаем обычный взмах рукой (работает и в небо, и в блок, и в игрока)
        if (swingFn) {
            swingFn(event.player, 0);
        }

        // 4. Проверяем, куда именно направлен прицел в момент клика
        void* levelPtr = *reinterpret_cast<void**>(
            reinterpret_cast<std::uintptr_t>(event.player) + bedrocktools::sdk::offsets::Actor::mLevel
        );
        if (!levelPtr || !getHitResultFn) return;

        void* hit = getHitResultFn(levelPtr);
        if (!hit) return;

        int mType = *reinterpret_cast<int*>(
            reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mType
        );

        // Если прицел на блоке (mType == 0) — сбрасываем копание, чтобы не спамить пакетами ломания и не кикало
        if (mType == 0 && g_lastGameMode != nullptr && stopDestroyFn != nullptr) {
            const void* blockPos = reinterpret_cast<const void*>(
                reinterpret_cast<std::uintptr_t>(hit) + bedrocktools::sdk::offsets::HitResult::mPos
            );
            stopDestroyFn(g_lastGameMode, blockPos);
        }
        // Если прицел на сущности (mType == 1) — проводим удар как при обычном клике мышью
        else if (mType == 1 && g_lastGameMode != nullptr && getEntityFn != nullptr) {
            void* targetEntity = getEntityFn(hit);
            if (targetEntity != nullptr && targetEntity != event.player) {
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
    }, bedrocktools::events::EventPriority::First);
}
