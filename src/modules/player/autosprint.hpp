#pragma once

#include "../Module.hpp"

class AutoSprintModule : public Module {
public:
    AutoSprintModule();
    void onInit() override;
    bool onMouseEvent(int button, bool isDown) override;
};
