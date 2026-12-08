#pragma once
// MacroManager: сканирование папки макро, загрузка в общий формат,
// рабочая копия для правок, экспорт обратно в исходный формат.

#include "MacroInput.h"
#include <filesystem>
#include <string>
#include <vector>

namespace fwc {

class MacroManager {
public:
    struct MacroFile {
        std::string name;        // отображаемое имя
        std::filesystem::path path;
        std::string ext;         // "json" / "gbot" / "mhr"
    };

    // <saveDir>/macros — там лежат макро, оттуда же экспортируются правки
    static std::filesystem::path macrosDir();
    static std::vector<MacroFile> scanMacros();

    // Загрузка файла в общий формат (Wishlist .json приоритетен, .gbot, .mhr — мягко)
    static bool loadFile(const std::filesystem::path& path, Macro& out,
                         std::string& err, std::vector<std::string>& warnings);

    // Экспорт рабочей копии в формате исходного файла: *_edited.<ext>
    static bool exportWorking(const Macro& macro, std::string& outPath, std::string& err);
};

} // namespace fwc
