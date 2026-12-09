#include "SilicateParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fwc {
namespace {

template <typename T>
bool readLE(const std::vector<uint8_t>& bytes, size_t& pos, T& out) {
    if (pos + sizeof(T) > bytes.size()) return false;
    std::memcpy(&out, bytes.data() + pos, sizeof(T));
    pos += sizeof(T);
    return true;
}

bool slcButton(uint8_t raw, Button& out) {
    // Кодировка Silicate/GDR2: 1 = jump, 2 = left, 3 = right.
    switch (raw) {
        case 1: out = Button::Jump; return true;
        case 2: out = Button::Left; return true;
        case 3: out = Button::Right; return true;
        default: return false;
    }
}

void sortInputs(Macro& macro) {
    macro.sortInputs();
}

// ---------------------------------------------------------------------------
// SLC3RPLY
// ---------------------------------------------------------------------------

bool parseV3(const std::vector<uint8_t>& bytes, Macro& out,
             std::string& err, std::vector<std::string>& warnings)
{
    if (bytes.size() < 24 || std::memcmp(bytes.data(), "SLC3RPLY", 8) != 0) return false;

    size_t pos = 8;
    uint16_t metaSize = 0;
    if (!readLE(bytes, pos, metaSize)) return false;
    if (pos + static_cast<size_t>(metaSize) > bytes.size()) {
        err = "Silicate .slc: meta-блок выходит за пределы файла";
        return false;
    }

    double tps = 240.0;
    if (metaSize >= 8) {
        size_t tpsPos = pos;
        double rawTps = 240.0;
        if (readLE(bytes, tpsPos, rawTps) && std::isfinite(rawTps) &&
            rawTps >= 20.0 && rawTps <= 100000.0) {
            tps = rawTps;
        } else {
            warnings.push_back("Silicate: TPS в заголовке некорректен, используется 240");
        }
    }
    pos += static_cast<size_t>(metaSize);

    Macro parsed;
    parsed.meta.formatName = "Silicate .slc";
    parsed.meta.tps = tps;
    parsed.meta.tpsFromHeader = true;

    size_t foundActions = 0;

    while (pos < bytes.size()) {
        if (bytes[pos] == 0xCCu) break; // конец файла
        if (pos + 12 > bytes.size()) break;

        uint32_t atomId = 0;
        uint64_t atomLen = 0;
        if (!readLE(bytes, pos, atomId) || !readLE(bytes, pos, atomLen)) break;
        if (atomLen > bytes.size() - pos) {
            warnings.push_back("Silicate: атом выходит за пределы файла, разбор остановлен");
            break;
        }
        const size_t atomEnd = pos + static_cast<size_t>(atomLen);

        if (atomId == 1 && atomLen >= 8) {
            size_t aPos = pos;
            uint64_t actionCount = 0;
            if (readLE(bytes, aPos, actionCount) &&
                actionCount > 0 && actionCount < 20'000'000ULL) {
                foundActions = static_cast<size_t>(actionCount);
                parsed.inputs.reserve(foundActions);

                uint64_t curFrame = 0;
                uint64_t decoded = 0;

                auto emit = [&](uint64_t value) {
                    ++decoded;
                    curFrame += value >> 4;

                    const uint8_t low = static_cast<uint8_t>(value & 0xFu);
                    const uint8_t rawBtn = static_cast<uint8_t>((low >> 2) & 0x3u);
                    const bool isP1 = ((low >> 1) & 1u) != 0;
                    const bool down = (low & 1u) != 0;

                    Button button;
                    if (!slcButton(rawBtn, button)) return;
                    if (curFrame == 0 && !down) return; // артефакт первой записи

                    parsed.inputs.push_back({
                        static_cast<int64_t>(curFrame),
                        button,
                        down,
                        isP1 ? PlayerSlot::P1 : PlayerSlot::P2
                    });
                };

                while (aPos + 2 <= atomEnd && decoded < actionCount) {
                    const uint8_t mode = bytes[aPos++];
                    const uint8_t tag = bytes[aPos++];
                    const size_t width = static_cast<size_t>((tag >> 4) & 0xFu) + 1;
                    const uint64_t runCount = 1ULL << (tag & 0xFu);
                    if (width > 8) break;

                    if (mode == 0x00u) {
                        // Литеральный блок: runCount значений по width байт.
                        for (uint64_t r = 0; r < runCount && decoded < actionCount; ++r) {
                            if (aPos + width > atomEnd) { aPos = atomEnd; break; }
                            uint64_t value = 0;
                            for (size_t b = 0; b < width; ++b) {
                                value |= static_cast<uint64_t>(bytes[aPos++]) << (b * 8);
                            }
                            emit(value);
                        }
                    } else if (mode == 0x01u) {
                        // RLE: одно значение, повторённое runCount раз.
                        if (aPos + width > atomEnd) break;
                        uint64_t value = 0;
                        for (size_t b = 0; b < width; ++b) {
                            value |= static_cast<uint64_t>(bytes[aPos++]) << (b * 8);
                        }
                        for (uint64_t r = 0; r < runCount && decoded < actionCount; ++r) {
                            emit(value);
                        }
                    } else {
                        break; // неизвестный режим — дальше читать нельзя
                    }
                }

                if (decoded < actionCount) {
                    warnings.push_back("Silicate: декодировано " + std::to_string(decoded) +
                                       " из " + std::to_string(actionCount) + " действий");
                }
            }
        }

        pos = atomEnd;
        if (atomLen == 0) break;
    }

    if (parsed.inputs.empty()) {
        err = foundActions
            ? "Silicate .slc: действия есть, но кликов jump не найдено"
            : "Silicate .slc: не найдено атома действий";
        return false;
    }

    sortInputs(parsed);
    out = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// SLC2 / SLC1
// ---------------------------------------------------------------------------

bool parseLegacy(const std::vector<uint8_t>& bytes, Macro& out,
                 std::string& err, std::vector<std::string>& warnings)
{
    if (bytes.size() < 24) return false;

    size_t pos = 0;
    if (bytes[0] == 'S' && bytes[1] == 'L' && bytes[2] == 'C' &&
        (bytes[3] == '2' || bytes[3] == 2)) {
        pos = 4;
    }

    double tps = 0.0;
    if (!readLE(bytes, pos, tps)) return false;
    if (!std::isfinite(tps) || tps < 20.0 || tps > 100000.0) return false;

    Macro parsed;
    parsed.meta.formatName = "Silicate .slc";
    parsed.meta.tps = tps;
    parsed.meta.tpsFromHeader = true;

    // Вариант V2: [double tps] [uint64 metaLen] [meta] [uint64 count] [packed...]
    {
        size_t p = pos;
        uint64_t metaLen = 0;
        if (readLE(bytes, p, metaLen) && metaLen <= 65536 &&
            p + static_cast<size_t>(metaLen) + 8 <= bytes.size()) {
            p += static_cast<size_t>(metaLen);
            uint64_t count = 0;
            if (readLE(bytes, p, count) && count > 0 && count < 2'000'000ULL) {
                const size_t remaining = bytes.size() - p;
                if (remaining >= static_cast<size_t>(count) * 8) {
                    parsed.inputs.reserve(static_cast<size_t>(count));
                    double curTps = tps;
                    bool sane = true;
                    uint64_t prevFrame = 0;
                    bool sawTpsChange = false;

                    for (uint64_t i = 0; i < count; ++i) {
                        uint64_t raw = 0;
                        if (!readLE(bytes, p, raw)) { sane = false; break; }

                        const uint64_t frame = raw >> 4;
                        const uint8_t rawBtn = static_cast<uint8_t>((raw >> 2) & 0x3u);
                        const bool isP2 = ((raw >> 1) & 1u) != 0;
                        const bool down = (raw & 1u) != 0;

                        if (rawBtn == 0 && !down && isP2) {
                            // Служебная запись смены TPS + double нового TPS.
                            double newTps = curTps;
                            if (readLE(bytes, p, newTps) && std::isfinite(newTps) &&
                                newTps >= 20.0 && newTps <= 100000.0) {
                                curTps = newTps;
                                sawTpsChange = true;
                            }
                            continue;
                        }

                        if (frame > 50'000'000ULL) { sane = false; break; }
                        if (frame + 5 < prevFrame) { sane = false; break; }
                        prevFrame = frame;

                        Button button;
                        if (!slcButton(rawBtn, button)) continue;
                        parsed.inputs.push_back({
                            static_cast<int64_t>(frame),
                            button,
                            down,
                            isP2 ? PlayerSlot::P2 : PlayerSlot::P1
                        });
                    }

                    if (sane && !parsed.inputs.empty()) {
                        if (sawTpsChange) {
                            warnings.push_back("Silicate: в записи менялся TPS — проверьте тики вручную");
                        }
                        sortInputs(parsed);
                        out = std::move(parsed);
                        return true;
                    }
                    parsed.inputs.clear();
                }
            }
        }
    }

    // Вариант V1: [double tps] [uint64 count] [{uint64 frame; uint8 state}...]
    {
        size_t p = pos;
        uint64_t count = 0;
        if (readLE(bytes, p, count) && count > 0 && count < 2'000'000ULL &&
            p + static_cast<size_t>(count) * 9 <= bytes.size()) {
            parsed.inputs.reserve(static_cast<size_t>(count));
            for (uint64_t i = 0; i < count; ++i) {
                uint64_t frame = 0;
                uint8_t state = 0;
                if (!readLE(bytes, p, frame) || !readLE(bytes, p, state)) break;
                if (frame > 50'000'000ULL) { parsed.inputs.clear(); break; }

                const bool down = (state & 1u) != 0;
                const bool isP2 = ((state >> 1) & 1u) != 0;
                uint8_t rawBtn = static_cast<uint8_t>((state >> 2) & 0x3u);
                if (rawBtn == 0) rawBtn = 1; // старый формат: 0 = jump

                Button button;
                if (!slcButton(rawBtn, button)) continue;
                parsed.inputs.push_back({
                    static_cast<int64_t>(frame),
                    button,
                    down,
                    isP2 ? PlayerSlot::P2 : PlayerSlot::P1
                });
            }
            if (!parsed.inputs.empty()) {
                sortInputs(parsed);
                out = std::move(parsed);
                return true;
            }
        }
    }

    err = "Silicate: неподдерживаемая версия или повреждённый файл";
    return false;
}

} // namespace

bool SilicateParser::looksLike(const std::vector<uint8_t>& data) {
    if (data.size() >= 8 && std::memcmp(data.data(), "SLC3RPLY", 8) == 0) return true;
    return data.size() >= 3 && data[0] == 'S' && data[1] == 'L' && data[2] == 'C';
}

bool SilicateParser::parse(const std::vector<uint8_t>& data, Macro& out,
                           std::string& err, std::vector<std::string>& warnings)
{
    err.clear();
    if (data.empty()) {
        err = "пустой файл Silicate";
        return false;
    }

    if (data.size() >= 8 && std::memcmp(data.data(), "SLC3RPLY", 8) == 0) {
        if (parseV3(data, out, err, warnings)) return true;
        if (!err.empty()) return false; // V3 распознан, но повреждён
    }

    return parseLegacy(data, out, err, warnings);
}

} // namespace fwc
