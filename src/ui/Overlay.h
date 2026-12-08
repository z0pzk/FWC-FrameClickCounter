#pragma once
// Оверлей (ImGui, gd-imgui-cocos): режимы, live CBF, гистограмма,
// список кликов, редактор, Deep-запуск и экспорт.

namespace fwc {

class Overlay {
public:
    // вызывается каждый кадр из ImGuiCocos::draw
    static void draw();
};

} // namespace fwc
