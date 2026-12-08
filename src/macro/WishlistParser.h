#pragma once
// Парсер Wishlist .json (приоритетный формат макро) + сериализация обратно.
//
// Канонический формат (то, что пишет экспорт):
//   {
//     "format": "fwc-wishlist-1",
//     "tps": 240,                 // TPS записи
//     "level": "Subsuming Vortex",
//     "inputs": [
//       { "tick": 123, "button": "jump", "down": true, "player": 1 }
//     ]
//   }
//
// Импорт толерантен: принимаются ключи tick/frame/time, button/key/btn,
// down/pressed/isDown/hold, player/p, а также верхнеуровневый массив
// событий без обёртки и вариант с "bindings" (перенаправляется в
// XDBotParser). Ошибки — мягкие: некорректные элементы пропускаются
// с предупреждением, краша быть не может.

#include "MacroInput.h"
#include <string>
#include <vector>

namespace fwc {

class WishlistParser {
public:
    // parse возвращает false, только если распознать файл целиком не удалось.
    static bool parse(const std::string& text, Macro& out, std::string& err,
                      std::vector<std::string>& warnings);

    static std::string serialize(const Macro& macro);
};

} // namespace fwc
