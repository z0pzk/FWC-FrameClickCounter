#include "WishlistParser.h"
#include "XDBotParser.h"
#include <matjson.hpp>
#include <algorithm>

namespace fwc {

static double jsonNumOr(const matjson::Value& v, double def) {
    if (!v.isNumber()) return def;
    auto r = v.asDouble();
    return r ? r.unwrap() : def;
}

static bool jsonBoolOr(const matjson::Value& v, bool def) {
    if (v.isBool()) {
        auto r = v.asBool();
        return r ? r.unwrap() : def;
    }
    if (v.isNumber()) return jsonNumOr(v, def ? 1 : 0) != 0;
    return def;
}

static std::string jsonStrOr(const matjson::Value& v, std::string def) {
    if (v.isString()) {
        auto s = v.asString();
        return s ? s.unwrap() : def;
    }
    return def;
}

// Достаёт событие из одного элемента массива. Возвращает false, если элемент
// некорректен (мягкая ошибка — пропуск с предупреждением).
static bool parseInputElement(const matjson::Value& el, MacroInput& in) {
    double t = jsonNumOr(el["tick"], -1);
    if (t < 0) t = jsonNumOr(el["frame"], -1);
    if (t < 0) t = jsonNumOr(el["time"], -1);
    if (t < 0) return false;
    in.tick = (int64_t)t;

    Button b;
    if (!buttonFromName(jsonStrOr(el["button"], jsonStrOr(el["key"], jsonStrOr(el["btn"], "jump"))), b))
        return false;
    in.button = b;

    bool down = jsonBoolOr(el["down"], jsonBoolOr(el["pressed"], jsonBoolOr(el["isDown"], true)));
    in.isDown = down;

    double p = jsonNumOr(el["player"], jsonNumOr(el["p"], 1));
    in.player = p == 2 ? PlayerSlot::P2 : PlayerSlot::P1;
    return true;
}

bool WishlistParser::parse(const std::string& text, Macro& out, std::string& err,
                           std::vector<std::string>& warnings)
{
    auto parsed = matjson::Value::parse(text);
    if (!parsed) {
        err = "JSON не разбирается";
        return false;
    }
    matjson::Value root = std::move(parsed).unwrap();

    out = Macro{};

    if (root.isArray()) {
        out.inputs.reserve(root.size());
        size_t skipped = 0;
        for (auto& el : root) {
            MacroInput in{};
            if (!parseInputElement(el, in)) { ++skipped; continue; }
            out.inputs.push_back(in);
        }
        if (skipped)
            warnings.push_back("Wishlist: пропущено некорректных элементов: " + std::to_string(skipped));
        out.meta.formatName = "Wishlist json";
        out.meta.tps = 240.0;
        out.meta.tpsFromHeader = false;
        out.sortInputs();
        return true;
    }

    if (!root.isObject()) {
        err = "Wishlist .json: корень не объект и не массив";
        return false;
    }

    // TPS записи
    for (const char* key : { "tps", "recordTps", "record_tps", "clock", "tickrate" }) {
        if (root.contains(key) && root[key].isNumber()) {
            double v = jsonNumOr(root[key], 0);
            if (v >= 30.0 && v <= 20000.0) {
                out.meta.tps = v;
                out.meta.tpsFromHeader = true;
            }
            break;
        }
    }
    out.meta.levelName = jsonStrOr(root["level"], jsonStrOr(root["levelName"], ""));

    // bindings-вариант (xdBot-подобный) отдаём профильному парсеру
    if (root.contains("bindings") && root["bindings"].isArray()) {
        if (!XDBotParser::parseText(text, out, err, warnings)) {
            err = "bindings-формат не разобран: " + err;
            return false;
        }
        return true;
    }

    if (!root.contains("inputs") || !root["inputs"].isArray()) {
        err = "Wishlist .json: нет массива inputs";
        return false;
    }

    auto& arr = root["inputs"];
    out.inputs.reserve(arr.size());
    size_t skipped = 0;
    for (auto& el : arr) {
        MacroInput in{};
        if (!parseInputElement(el, in)) { ++skipped; continue; }
        out.inputs.push_back(in);
    }
    if (skipped)
        warnings.push_back("Wishlist: пропущено некорректных элементов: " + std::to_string(skipped));

    out.meta.formatName = "Wishlist json";
    out.sortInputs();
    return true;
}

// ---------------------------------------------------------------------------
// Сериализация — вручную, чтобы не зависеть от изменчивого API matjson.
// ---------------------------------------------------------------------------

static std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

std::string WishlistParser::serialize(const Macro& macro) {
    std::string out;
    out.reserve(64 + macro.inputs.size() * 56);
    out += "{\n  \"format\": \"fwc-wishlist-1\",\n";
    out += "  \"tps\": " + std::to_string(macro.meta.tps) + ",\n";
    if (!macro.meta.levelName.empty())
        out += "  \"level\": \"" + jsonEscape(macro.meta.levelName) + "\",\n";

    // down+up пары уже лежат отдельными событиями; экспортируем по возрастанию тика
    std::vector<MacroInput> sorted = macro.inputs;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const MacroInput& a, const MacroInput& b) { return a.tick < b.tick; });

    out += "  \"inputs\": [";
    for (size_t i = 0; i < sorted.size(); ++i) {
        const auto& in = sorted[i];
        if (i) out += ",";
        out += "\n    {\"tick\": " + std::to_string(in.tick);
        out += std::string(", \"button\": \"") + buttonName(in.button) + "\"";
        out += ", \"down\": ";
        out += in.isDown ? "true" : "false";
        out += ", \"player\": ";
        out += in.player == PlayerSlot::P2 ? "2" : "1";
        out += "}";
    }
    if (!sorted.empty()) out += "\n  ";
    out += "]\n}\n";
    return out;
}

} // namespace fwc
