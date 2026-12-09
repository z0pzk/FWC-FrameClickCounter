#pragma once
// Оверлей (ImGui, gd-imgui-cocos): режимы, live CBF, гистограмма,
// список кликов, редактор, Deep-запуск и экспорт.
//
// Открывается кнопкой «CBF» в меню паузы (PauseLayer) и закрывается
// при возврате в игру; по умолчанию скрыт.

namespace fwc {

class Overlay {
public:
    // Вызывается один раз при инициализации ImGui: стиль + шрифт с кириллицей.
    static void setup();

    // Вызывается каждый кадр из ImGuiCocos::draw.
    static void draw();

    static void open();
    static void close();
    static bool isOpen();
};

} // namespace fwc
