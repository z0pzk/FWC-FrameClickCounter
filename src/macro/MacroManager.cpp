#include "MacroManager.h"
#include "SilicateParser.h"
#include "WishlistParser.h"
#include "XDBotParser.h"
#include <Geode/Geode.hpp>
#include <Geode/loader/Dirs.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

using namespace geode::prelude;

namespace fwc {

void Macro::sortInputs() {
    std::stable_sort(inputs.begin(), inputs.end(), [](const MacroInput& a, const MacroInput& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        if (a.player != b.player) return a.player < b.player;
        return (int)a.button < (int)b.button;
    });
}

int64_t Macro::maxTick() const {
    int64_t m = 0;
    for (const auto& in : inputs) m = std::max(m, in.tick);
    return m;
}

size_t Macro::countClicks() const {
    size_t n = 0;
    for (const auto& in : inputs) if (in.isDown) ++n;
    return n;
}

std::filesystem::path MacroManager::macrosDir() {
    std::error_code ec;
    std::filesystem::path base = Mod::get()->getSaveDir().string();
    std::filesystem::path dir = base / "macros";
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::vector<MacroManager::MacroFile> MacroManager::scanMacros() {
    std::vector<MacroFile> out;
    std::error_code ec;

    struct ScanDir {
        std::filesystem::path dir;
        std::string source;
    };

    std::vector<ScanDir> dirs;
    dirs.push_back({ macrosDir(), "FWC" });

    // Silicate (peony.silicate) складывает реплеи в geode-persistent.
    auto persistent = geode::dirs::getModPersistentDir();
    dirs.push_back({ persistent / "peony.silicate" / "replays", "Silicate" });
    dirs.push_back({ persistent / "peony.silicate" / "macros", "Silicate" });
    dirs.push_back({ persistent / "peony.silicate", "Silicate" });

    auto lowerExt = [](const std::filesystem::path& p) {
        std::string e = p.extension().string();
        if (!e.empty() && e[0] == '.') e = e.substr(1);
        for (char& c : e) c = (char)std::tolower((unsigned char)c);
        return e;
    };
    auto isMacro = [](const std::string& e) {
        return e == "json" || e == "gbot" || e == "mhr" ||
               e == "slc" || e == "slc2" || e == "slc3";
    };

    std::vector<std::string> seen;
    for (const auto& sd : dirs) {
        ec.clear();
        if (!std::filesystem::exists(sd.dir, ec) ||
            !std::filesystem::is_directory(sd.dir, ec)) {
            continue;
        }
        for (auto& entry : std::filesystem::directory_iterator(sd.dir, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;

            auto ext = lowerExt(entry.path());
            if (!isMacro(ext)) continue;

            const std::string fname = entry.path().filename().string();
            std::string fnameLow = fname;
            for (char& c : fnameLow) c = (char)std::tolower((unsigned char)c);
            if (ext == "json" && (fnameLow == "settings.json" || fnameLow == "config.json" ||
                                  fnameLow == "mod.json" || fnameLow == "saved.json" ||
                                  fnameLow == "keybinds.json" || fnameLow == "labels.json")) {
                continue;
            }

            auto full = entry.path().string();
            if (std::find(seen.begin(), seen.end(), full) != seen.end()) continue;
            seen.push_back(full);

            MacroFile f;
            f.name = fname;
            f.path = entry.path();
            f.ext = ext;
            f.source = sd.source;
            out.push_back(std::move(f));
            if (out.size() >= 300) break;
        }
        if (out.size() >= 300) break;
    }

    std::sort(out.begin(), out.end(), [](const MacroFile& a, const MacroFile& b) {
        if (a.source != b.source) return a.source < b.source;
        return a.name < b.name;
    });
    return out;
}

bool MacroManager::loadFile(const std::filesystem::path& path, Macro& out,
                            std::string& err, std::vector<std::string>& warnings)
{
    err.clear();
    warnings.clear();

    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        err = "не удалось открыть файл";
        return false;
    }
    auto size = f.tellg();
    if (size <= 0) {
        err = "файл пуст";
        return false;
    }
    if (size > 256ll * 1024 * 1024) {
        err = "файл слишком большой (>256 МБ)";
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        err = "ошибка чтения файла";
        return false;
    }

    std::string ext;
    {
        auto e = path.extension().string();
        if (!e.empty()) e = e.substr(1);
        for (char& c : e) c = (char)std::tolower((unsigned char)c);
        ext = e;
    }

    const bool slcExt = ext == "slc" || ext == "slc2" || ext == "slc3";
    const bool slcMagic = SilicateParser::looksLike(bytes);

    bool ok = false;
    if (slcExt || slcMagic) {
        ok = SilicateParser::parse(bytes, out, err, warnings);
    } else if (ext == "gbot") {
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        ok = XDBotParser::parseText(text, out, err, warnings);
    } else if (ext == "mhr") {
        // MegaHack .mhr: опциональная поддержка. Файл может быть бинарным —
        // тогда честно просим JSON-экспорт из MH, краша не будет.
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!text.empty() && (text[0] == '{' || text[0] == '[')) {
            ok = WishlistParser::parse(text, out, err, warnings);
            if (ok) out.meta.formatName = "MegaHack .mhr (json)";
        } else {
            err = "бинарный .mhr не поддерживается — экспортируйте макро из MegaHack в JSON и положите .json в папку macros";
            return false;
        }
    } else { // .json и всё остальное — пробуем Wishlist-формат (приоритетный)
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        ok = WishlistParser::parse(text, out, err, warnings);
        if (!ok && text.find("\"bindings\"") != std::string::npos) {
            ok = XDBotParser::parseText(text, out, err, warnings);
        }
    }

    if (ok) {
        out.meta.sourcePath = path.string();
        if (out.meta.formatName.empty()) {
            if (slcExt || slcMagic) out.meta.formatName = "Silicate .slc";
            else if (ext == "gbot") out.meta.formatName = "XD Bot .gbot";
            else if (ext == "mhr") out.meta.formatName = "MegaHack .mhr";
            else out.meta.formatName = "Wishlist json";
        }
        if (out.inputs.size() > 10'000'000) {
            err = "макро слишком большое (>10 млн событий)";
            return false;
        }
    }
    return ok;
}

bool MacroManager::exportWorking(const Macro& macro, std::string& outPath, std::string& err) {
    std::filesystem::path src = macro.meta.sourcePath;
    std::string stem = src.stem().string();
    std::string ext = src.extension().string();
    if (ext.empty() || ext == ".") ext = ".json";
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext != ".gbot") ext = ".json"; // не-.gbot экспортируем каноническим Wishlist json

    std::filesystem::path out = macrosDir() / (stem + "_edited" + ext);
    std::string text = (ext == ".gbot") ? XDBotParser::serialize(macro)
                                        : WishlistParser::serialize(macro);
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f) {
        err = "не удалось создать " + out.string();
        return false;
    }
    f << text;
    f.close();
    outPath = out.string();
    return true;
}

} // namespace fwc
