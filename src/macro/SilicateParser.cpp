#include "SilicateParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fwc {
namespace {

constexpr uint64_t kMaxActions = 5'000'000ULL;      // защита от раздувания файла
constexpr uint64_t kMaxRepeatWork = 5'000'000ULL;

template <typename T>
bool readLE(const std::vector<uint8_t>& bytes, size_t& pos, T& out) {
    if (pos + sizeof(T) > bytes.size()) return false;
    std::memcpy(&out, bytes.data() + pos, sizeof(T));
    pos += sizeof(T);
    return true;
}

// Читает n байт (1..8) как little-endian целое, не выходя за limit.
bool readPackedTo(const std::vector<uint8_t>& bytes, size_t& pos, size_t limit,
                  size_t n, uint64_t& out) {
    if (n == 0 || n > 8 || pos > limit || limit - pos < n) return false;
    out = 0;
    for (size_t i = 0; i < n; ++i) {
        out |= static_cast<uint64_t>(bytes[pos + i]) << (8 * i);
    }
    pos += n;
    return true;
}

bool slcButton(uint64_t raw, Button& out) {
    // Кодировка Silicate: 1 = jump, 2 = left, 3 = right (0 = swift).
    switch (raw) {
        case 1: out = Button::Jump; return true;
        case 2: out = Button::Left; return true;
        case 3: out = Button::Right; return true;
        default: return false;
    }
}

void pushEvent(std::vector<MacroInput>& out, uint64_t frame, Button button,
               bool down, bool player2)
{
    out.push_back({
        static_cast<int64_t>(frame),
        button,
        down,
        player2 ? PlayerSlot::P2 : PlayerSlot::P1
    });
}

struct ActionDecoder {
    std::vector<MacroInput>& inputs;
    std::vector<std::string>& warnings;
    uint64_t frame = 0;
    uint64_t got = 0;          // уже развёрнутых действий (включая special)
    uint64_t declared = 0;     // actionCount из атома
    bool truncated = false;    // файл кончился раньше, чем действия
    bool sawTpsChange = false;
    double lastTps = 240.0;

    // Разворачивает одну запись Input/Repeat.
    void emitRecord(uint64_t delta, uint64_t button, bool hold, bool player2) {
        frame += delta;
        if (button == 0) {
            // Swift: нажатие и отпускание в одном тике.
            if (got + 2 > declared) { truncated = true; return; }
            pushEvent(inputs, frame, Button::Jump, true, player2);
            pushEvent(inputs, frame, Button::Jump, false, player2);
            got += 2;
            return;
        }
        Button btn;
        if (!slcButton(button, btn)) {
            // Неизвестная кнопка всё равно занимает действие.
            ++got;
            return;
        }
        if (got + 1 > declared) { truncated = true; return; }
        pushEvent(inputs, frame, btn, hold, player2);
        ++got;
    }
};

bool decodeV3Actions(const std::vector<uint8_t>& bytes, size_t pos, size_t end,
                     uint64_t actionCount, ActionDecoder& dec, std::string& err)
{
    dec.declared = actionCount;
    dec.got = 0;
    dec.frame = 0;

    while (dec.got < dec.declared) {
        if (pos + 2 > end) { dec.truncated = true; break; }

        const uint16_t header = static_cast<uint16_t>(bytes[pos]) |
                                (static_cast<uint16_t>(bytes[pos + 1]) << 8);
        pos += 2;
        const int sectionId = header >> 14;

        if (sectionId == 0 || sectionId == 1) {
            // Input: 00 XX XXXX ........ / Repeat: 01 XX XXXX XXXXX ...
            const size_t deltaBytes = static_cast<size_t>(1u) << ((header >> 12) & 0x3);
            const uint64_t length = 1ULL << ((header >> 8) & 0xF);
            const uint64_t repeats = (sectionId == 1)
                ? (1ULL << ((header >> 3) & 0x1F))
                : 1ULL;

            const uint64_t work = length * repeats;
            const uint64_t remaining = dec.declared - dec.got;
            if (work == 0 || work > remaining || work > kMaxRepeatWork) {
                err = "Silicate .slc: некорректная секция (слишком много действий)";
                return false;
            }

            struct Record {
                uint64_t delta;
                uint64_t button;
                bool hold;
                bool player2;
            };
            std::vector<Record> records;
            records.reserve(static_cast<size_t>(length));

            for (uint64_t i = 0; i < length; ++i) {
                uint64_t state = 0;
                if (!readPackedTo(bytes, pos, end, deltaBytes, state)) {
                    dec.truncated = true;
                    break;
                }
                records.push_back({
                    state >> 4,
                    (state >> 2) & 0x3ULL,
                    (state & 1ULL) != 0,
                    (state & 2ULL) != 0
                });
            }
            if (dec.truncated || records.size() != length) {
                dec.truncated = true;
                break;
            }

            for (uint64_t r = 0; r < repeats && !dec.truncated; ++r) {
                for (const auto& rec : records) {
                    dec.emitRecord(rec.delta, rec.button, rec.hold, rec.player2);
                    if (dec.truncated) break;
                }
            }
        } else if (sectionId == 2) {
            // Special: 10 XXXX XX ........
            const size_t deltaBytes = static_cast<size_t>(1u) << ((header >> 8) & 0x3);
            const int specialType = (header >> 10) & 0xF;

            uint64_t frameDelta = 0;
            if (!readPackedTo(bytes, pos, end, deltaBytes, frameDelta)) {
                dec.truncated = true;
                break;
            }
            dec.frame += frameDelta;

            if (specialType == 3) { // смена TPS + double
                if (pos + 8 > end) { dec.truncated = true; break; }
                double newTps = 0.0;
                std::memcpy(&newTps, bytes.data() + pos, sizeof(double));
                pos += 8;
                if (std::isfinite(newTps) && newTps >= 20.0 && newTps <= 100000.0 &&
                    std::fabs(newTps - dec.lastTps) > 0.5) {
                    dec.lastTps = newTps;
                    dec.sawTpsChange = true;
                }
            } else if (specialType <= 2) { // restart / restartfull / death + seed
                if (pos + 8 > end) { dec.truncated = true; break; }
                pos += 8;
            } else if (specialType == 4) {
                // bugpoint: без полезной нагрузки
            } else {
                err = "Silicate .slc: неизвестный тип специальной секции";
                return false;
            }

            if (dec.got + 1 > dec.declared) { dec.truncated = true; break; }
            ++dec.got;
        } else {
            err = "Silicate .slc: неизвестный идентификатор секции";
            return false;
        }
    }

    if (dec.got < dec.declared) {
        dec.warnings.push_back(
            "Silicate: декодировано " + std::to_string(dec.got) + " из " +
            std::to_string(dec.declared) + " действий");
    }
    return true;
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
    parsed.meta.formatName = "Silicate .slc (SLC3)";
    parsed.meta.tps = tps;
    parsed.meta.tpsFromHeader = true;

    bool foundAtom = false;
    bool sawTpsChange = false;

    while (pos < bytes.size()) {
        if (bytes[pos] == 0xCCu) break; // футер
        if (pos + 12 > bytes.size()) {
            warnings.push_back("Silicate: обрезанный заголовок атома, разбор остановлен");
            break;
        }

        uint32_t atomId = 0;
        uint64_t sizeAndFlags = 0;
        if (!readLE(bytes, pos, atomId) || !readLE(bytes, pos, sizeAndFlags)) break;

        const uint64_t atomLen = sizeAndFlags & 0x00FF'FFFF'FFFF'FFFFULL;
        if (atomLen > bytes.size() - pos) {
            warnings.push_back("Silicate: атом выходит за пределы файла, разбор остановлен");
            break;
        }
        const size_t atomEnd = pos + static_cast<size_t>(atomLen);

        if (atomId == 1 && atomLen >= 8) { // AtomId::Action
            foundAtom = true;
            size_t aPos = pos;
            uint64_t actionCount = 0;
            if (readLE(bytes, aPos, actionCount) && actionCount > 0 &&
                actionCount <= kMaxActions) {
                const uint64_t before = parsed.inputs.size();
                foundAtom = true;
                if (parsed.inputs.size() + actionCount > kMaxActions) {
                    err = "Silicate .slc: слишком много действий";
                    return false;
                }
                parsed.inputs.reserve(parsed.inputs.size() +
                                      static_cast<size_t>(std::min<uint64_t>(actionCount, kMaxActions)));

                ActionDecoder dec{ parsed.inputs, warnings };
                dec.lastTps = tps;
                if (!decodeV3Actions(bytes, aPos, atomEnd, actionCount, dec, err))
                    return false;
                if (dec.sawTpsChange) sawTpsChange = true;
                if (parsed.inputs.size() > before) foundAtom = true;
            } else if (actionCount > kMaxActions) {
                err = "Silicate .slc: слишком много действий в атомe";
                return false;
            }
        }

        pos = atomEnd;
        if (atomLen == 0) break;
    }

    if (sawTpsChange) {
        warnings.push_back(
            "Silicate: в реплее менялся TPS — тики после смены могут считаться неточно");
    }
    if (parsed.inputs.empty()) {
        err = foundAtom
            ? "Silicate .slc: в реплее нет кликов"
            : "Silicate .slc: не найдено атома действий";
        return false;
    }

    sortInputs(parsed);
    out = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// SLC2 ("SILL")
// ---------------------------------------------------------------------------

bool parseV2(const std::vector<uint8_t>& bytes, Macro& out,
             std::string& err, std::vector<std::string>& warnings)
{
    if (bytes.size() < 4 + 8 + 8 + 8 + 8 + 3) return false;
    if (std::memcmp(bytes.data(), "SILL", 4) != 0) return false;
    if (std::memcmp(bytes.data() + bytes.size() - 3, "EOM", 3) != 0) return false;

    const size_t end = bytes.size() - 3;
    size_t pos = 4;

    double tps = 240.0;
    if (!readLE(bytes, pos, tps)) return false;
    if (!std::isfinite(tps) || tps < 20.0 || tps > 100000.0) return false;

    uint64_t metaSize = 0;
    if (!readLE(bytes, pos, metaSize)) return false;
    if (metaSize > end || pos + metaSize > end) return false;
    pos += static_cast<size_t>(metaSize);

    uint64_t count = 0;
    uint64_t blobCount = 0;
    if (!readLE(bytes, pos, count) || !readLE(bytes, pos, blobCount)) return false;
    if (count > kMaxActions || blobCount > 100'000ULL) return false;

    struct Blob {
        uint64_t size = 0;
        uint64_t start = 0;
        uint64_t length = 0;
    };
    std::vector<Blob> blobs(static_cast<size_t>(blobCount));
    for (auto& b : blobs) {
        if (!readLE(bytes, pos, b.size) || !readLE(bytes, pos, b.start) ||
            !readLE(bytes, pos, b.length)) {
            return false;
        }
        if (b.size != 1 && b.size != 2 && b.size != 4 && b.size != 8) return false;
        if (b.start > count || b.length > count - b.start) return false;
    }

    Macro parsed;
    parsed.meta.formatName = "Silicate .slc (SLC2)";
    parsed.meta.tps = tps;
    parsed.meta.tpsFromHeader = true;
    parsed.inputs.reserve(static_cast<size_t>(std::min<uint64_t>(count, kMaxActions)));

    uint64_t frame = 0;
    bool sawTpsChange = false;
    double lastTps = tps;

    for (const auto& blob : blobs) {
        for (uint64_t i = 0; i < blob.length; ++i) {
            uint64_t state = 0;
            if (!readPackedTo(bytes, pos, end, static_cast<size_t>(blob.size), state)) {
                err = "Silicate .slc: повреждённые данные SLC2";
                return false;
            }

            const uint64_t delta = state >> 5;
            const uint64_t type = (state >> 2) & 0x7ULL;
            const bool player2 = (state & 2ULL) != 0;
            const bool hold = (state & 1ULL) != 0;
            frame += delta;

            if (type == 7) { // TPS
                if (pos + 8 > end) {
                    err = "Silicate .slc: обрезанная запись TPS (SLC2)";
                    return false;
                }
                double newTps = 0.0;
                std::memcpy(&newTps, bytes.data() + pos, sizeof(double));
                pos += 8;
                if (std::isfinite(newTps) && newTps >= 20.0 && newTps <= 100000.0 &&
                    std::fabs(newTps - lastTps) > 0.5) {
                    lastTps = newTps;
                    sawTpsChange = true;
                }
            } else if (type >= 4) {
                // Restart / RestartFull / Death / Skip — не клики.
            } else if (type == 0) {
                // Skip
            } else {
                Button btn;
                if (slcButton(type, btn))
                    pushEvent(parsed.inputs, frame, btn, hold, player2);
            }
        }
    }

    if (parsed.inputs.empty()) {
        err = "Silicate .slc: в реплее нет кликов (SLC2)";
        return false;
    }
    if (sawTpsChange) {
        warnings.push_back(
            "Silicate: в реплее менялся TPS — тики после смены могут считаться неточно");
    }

    sortInputs(parsed);
    out = std::move(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// SLC1 (без магии): [double tps][u32 count][{u32 packed}...][u64 seed]
//   frame = state >> 4, player2 = бит 3, button = (state >> 1) & 3, down = бит 0
// ---------------------------------------------------------------------------

bool parseV1(const std::vector<uint8_t>& bytes, Macro& out,
             std::string& err, std::vector<std::string>& warnings)
{
    if (bytes.size() < 8 + 4) return false;

    size_t pos = 0;
    double tps = 240.0;
    if (!readLE(bytes, pos, tps)) return false;
    if (!std::isfinite(tps) || tps < 20.0 || tps > 100000.0) return false;

    uint32_t count = 0;
    if (!readLE(bytes, pos, count)) return false;
    if (count == 0 || count > kMaxActions) return false;
    if (pos + static_cast<size_t>(count) * 4 > bytes.size()) return false;

    Macro parsed;
    parsed.meta.formatName = "Silicate .slc (SLC1)";
    parsed.meta.tps = tps;
    parsed.meta.tpsFromHeader = true;
    parsed.inputs.reserve(count);

    for (uint32_t i = 0; i < count; ++i) {
        uint32_t state = 0;
        if (!readLE(bytes, pos, state)) break;

        const uint64_t frame = state >> 4;
        const bool player2 = (state & 0x8u) != 0;
        const bool down = (state & 0x1u) != 0;
        const uint64_t rawButton = (state >> 1) & 0x3u;
        if (frame > 50'000'000ULL) {
            parsed.inputs.clear();
            break;
        }

        Button btn;
        if (slcButton(rawButton, btn))
            pushEvent(parsed.inputs, frame, btn, down, player2);
    }

    if (parsed.inputs.empty()) {
        err = "Silicate: неподдерживаемый или повреждённый файл";
        return false;
    }

    sortInputs(parsed);
    out = std::move(parsed);
    return true;
}

} // namespace

bool SilicateParser::looksLike(const std::vector<uint8_t>& data) {
    if (data.size() >= 8 && std::memcmp(data.data(), "SLC3RPLY", 8) == 0) return true;
    if (data.size() >= 4 && std::memcmp(data.data(), "SILL", 4) == 0) return true;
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
        if (err.empty()) err = "Silicate .slc: повреждённый файл SLC3";
        return false;
    }

    if (data.size() >= 4 && std::memcmp(data.data(), "SILL", 4) == 0) {
        if (parseV2(data, out, err, warnings)) return true;
        if (err.empty()) err = "Silicate .slc: повреждённый файл SLC2";
        return false;
    }

    return parseV1(data, out, err, warnings);
}

} // namespace fwc
