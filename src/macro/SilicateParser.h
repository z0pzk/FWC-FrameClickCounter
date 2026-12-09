#pragma once
// Парсер реплеев Silicate (peony.silicate): .slc / .slc2 / .slc3.
//
// Поддерживаются:
//   * SLC3 (SLC3RPLY): meta-блок с TPS + RLE-атомы действий;
//   * SLC2 / SLC1: старый формат [tps][meta][count][packed...] и
//     [tps][count][{frame,state}...].
//
// Тики сохраняются в пространстве TPS записи (без пересчёта в 240), как и
// остальные макро в моде.

#include "MacroInput.h"

#include <cstdint>
#include <string>
#include <vector>

namespace fwc {

class SilicateParser {
public:
    static bool looksLike(const std::vector<uint8_t>& data);

    static bool parse(const std::vector<uint8_t>& data, Macro& out,
                      std::string& err, std::vector<std::string>& warnings);
};

} // namespace fwc
