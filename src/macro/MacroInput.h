#pragma once
// Внутренний формат макро: { tick, button, isDown, player }
//
// tick — номер физического тика в ПРОСТРАНСТВЕ ЗАПИСИ макро
// (tick = время * tps_записи). Все правки редактора происходят в этом
// пространстве; при экспорте оно сохраняется как есть.
//
// Файл не должен тянуть заголовки Geode — используется также на фоновом
// потоке Deep-анализа.

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace fwc {

enum class Button : uint8_t {
    Jump = 0,
    Left = 1,
    Right = 2,
    Up = 3,    // платформер: свободный полёт вверх
    Down = 4,  // платформер: вниз / присед
};

inline const char* buttonName(Button b) {
    switch (b) {
        case Button::Jump: return "jump";
        case Button::Left: return "left";
        case Button::Right: return "right";
        case Button::Up: return "up";
        case Button::Down: return "down";
    }
    return "jump";
}

inline bool buttonFromName(const std::string& name, Button& out) {
    auto norm = [](unsigned char c) { return (char)std::tolower(c); };
    std::string n;
    n.reserve(name.size());
    for (char c : name) n += norm((unsigned char)c);
    if (n == "jump" || n == "0" || n == "space" || n == "hold") { out = Button::Jump; return true; }
    if (n == "left" || n == "1") { out = Button::Left; return true; }
    if (n == "right" || n == "2") { out = Button::Right; return true; }
    if (n == "up" || n == "3") { out = Button::Up; return true; }
    if (n == "down" || n == "4") { out = Button::Down; return true; }
    return false;
}

enum class PlayerSlot : uint8_t { P1 = 0, P2 = 1 };

struct MacroInput {
    int64_t tick = 0;
    Button button = Button::Jump;
    bool isDown = false;
    PlayerSlot player = PlayerSlot::P1;
};

struct MacroMeta {
    std::string sourcePath;   // откуда загружен исходник
    std::string formatName;   // "Wishlist json" / "XD Bot .gbot" / ...
    double tps = 240.0;       // TPS записи (2.208 по умолчанию 240; бывают 60/360/2000)
    bool tpsFromHeader = false;
    std::string levelName;
};

struct Macro {
    MacroMeta meta;
    std::vector<MacroInput> inputs; // упорядочены по (player, button, tick) после sort()

    void sortInputs();
    int64_t maxTick() const;
    size_t countClicks() const; // down-события
};

} // namespace fwc
