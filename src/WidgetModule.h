#pragma once
#include "Settings.h"
#include "Engine.h"

namespace OInf::Widget
{
    void Initialize();
    void Update(const WidgetSnapshot& snapshot);
    bool Available();
    void ApplySettings(const Settings& settings);
    void Show();
    void Hide();
    void ShowAll();
    void HideAll();
    void ResetPosition();
}
