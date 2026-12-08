#pragma once
// Парсер XD Bot .gbot.
//
// Формат — JSON со снимками состояния кнопок по кадрам записи:
//   {
//     "botinfo": { "name": "...", "author": "...", ... },
//     "bindings": [
//       { "frame": 0, "p1": { "hold":1, "left":0, "jump":1, "down":0, "up":0, "rotation":0, "second":0 },
//                     "p2": { ... } }
//     ]
//   }
//
// "frame" — кадр/тик записи при TPS записи (в 2.2 обычно 1:1 с тиком при 240 TPS).
// Снимки преобразуются в события (down/up) через diff соседних кадров.
// Ошибки мягкие: плохие элементы пропускаются, sparse-кадры означают
// "состояние не изменилось".

#include "MacroInput.h"
#include <string>
#include <vector>

namespace fwc {

class XDBotParser {
public:
    static bool parseText(const std::string& text, Macro& out, std::string& err,
                          std::vector<std::string>& warnings);
    static bool parseFile(const std::string& path, Macro& out, std::string& err,
                          std::vector<std::string>& warnings);
    // Экспорт обратно в .gbot (down+up события снова сворачиваются в снимки состояний)
    static std::string serialize(const Macro& macro);
};

} // namespace fwc
