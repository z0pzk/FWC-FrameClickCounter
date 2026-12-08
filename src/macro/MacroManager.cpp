#include "MacroManager.h"
#include "WishlistParser.h"
#include "XDBotParser.h"
#include <Geode/Geode.hpp>
#include <algorithm>
#include <fstream>
#include <sstream>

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
    auto dir = macrosDir();
    for (auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        auto ext = entry.path().extension().string();
        if (ext.empty()) continue;
        std::string e = ext.substr(1);
        for (char& c : e) c = (char)std::tolower((unsigned char)c);
        if (e != "json" && e != "gbot" && e != "mhr") continue;
        MacroFile f;
        f.name = entry.path().filename().string();
        f.path = entry.path();
        f.ext = e;
        out.push_back(std::move(f));
    }
    std::sort(out.begin(), out.end(), [](const MacroFile& a, const MacroFile& b) { return a.name < b.name; });
    return out;
}

bool MacroManager::loadFile(const std::filesystem::path& path, Macro& out,
                            std::string& err, std::vector<std::string>& warnings)
{
    err.clear();
    warnings.clear();

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "не удалось открыть файл";
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.size() > 256 * 1024 * 1024) {
        err = "файл слишком большой (>256 МБ)";
        return false;
    }

    std::string ext;
    {
        auto e = path.extension().string();
        if (!e.empty()) e = e.substr(1);
        for (char& c : e) c = (char)std::tolower((unsigned char)c);
        ext = e;
    }

    bool ok = false;
    if (ext == "gbot") {
        ok = XDBotParser::parseText(text, out, err, warnings);
    } else if (ext == "mhr") {
        // MegaHack .mhr: опциональная поддержка. Файл может быть бинарным —
        // тогда честно просим JSON-экспорт из MH, краша не будет.
        if (!text.empty() && (text[0] == '{' || text[0] == '[')) {
            ok = WishlistParser::parse(text, out, err, warnings);
            if (ok) out.meta.formatName = "MegaHack .mhr (json)";
        } else {
            err = "бинарный .mhr не поддерживается — экспортируйте макро из MegaHack в JSON и положите .json в папку macros";
            return false;
        }
    } else { // .json и всё остальное — пробуем Wishlist-формат (приоритетный)
        ok = WishlistParser::parse(text, out, err, warnings);
        if (!ok && text.find("\"bindings\"") != std::string::npos) {
            ok = XDBotParser::parseText(text, out, err, warnings);
        }
    }

    if (ok) {
        out.meta.sourcePath = path.string();
        if (out.meta.formatName.empty())
            out.meta.formatName = ext == "gbot" ? "XD Bot .gbot" : "Wishlist json";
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
