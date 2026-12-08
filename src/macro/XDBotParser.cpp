#include "XDBotParser.h"
#include <matjson.hpp>
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <sstream>

namespace fwc {

struct XdState {
    bool hold = false;
    bool left = false;
    bool jump = false;
    bool down = false;
    bool up = false;
};

static void readState(const matjson::Value& v, XdState& s) {
    auto bf = [&](const char* key) -> bool {
        if (!v.isObject() || !v.contains(key)) return false;
        auto r = v[key].asBool();
        if (r) return r.unwrap();
        auto n = v[key].asDouble();
        return n ? n.unwrap() != 0 : false;
    };
    s.hold = bf("hold");
    s.left = bf("left");
    s.jump = bf("jump");
    s.down = bf("down");
    s.up = bf("up");
}

static void emitDiffs(const XdState& prev, const XdState& cur, int64_t frame,
                      PlayerSlot player, std::vector<MacroInput>& out) {
    auto push = [&](Button b, bool down) {
        MacroInput in{};
        in.tick = frame;
        in.button = b;
        in.isDown = down;
        in.player = player;
        out.push_back(in);
    };
    // "jump" и "hold" в .gbot описывают одно и то же действие игрока
    // (основная кнопка); приоритет — jump, hold используется как fallback.
    bool curJump = cur.jump || (cur.hold && !prev.jump);
    bool prevJump = prev.jump || prev.hold;
    if (curJump != prevJump) push(Button::Jump, curJump);
    if (cur.left != prev.left) push(Button::Left, cur.left);
    if (cur.down != prev.down) push(Button::Down, cur.down);
    if (cur.up != prev.up) push(Button::Up, cur.up);
}

bool XDBotParser::parseText(const std::string& text, Macro& out, std::string& err,
                            std::vector<std::string>& warnings)
{
    auto parsed = matjson::Value::parse(text);
    if (!parsed) {
        err = ".gbot: JSON не разбирается";
        return false;
    }
    matjson::Value root = std::move(parsed).unwrap();
    if (!root.isObject() || !root.contains("bindings") || !root["bindings"].isArray()) {
        err = ".gbot: нет массива bindings";
        return false;
    }

    out = Macro{};
    out.meta.formatName = "XD Bot .gbot";

    // TPS записи — из заголовка, если есть; иначе 240 (стандарт 2.208),
    // предупреждение, чтобы пользователь мог указать вручную.
    bool tpsFound = false;
    for (const char* key : { "tps", "fps", "clock", "tickrate" }) {
        if (root.contains(key) && root[key].isNumber()) {
            auto r = root[key].asDouble();
            double v = r ? r.unwrap() : 0;
            if (v >= 30.0 && v <= 20000.0) {
                out.meta.tps = v;
                out.meta.tpsFromHeader = true;
                tpsFound = true;
            }
            break;
        }
    }
    if (root.contains("botinfo") && root["botinfo"].isObject()) {
        auto& bi = root["botinfo"];
        if (bi.contains("tps") && bi["tps"].isNumber()) {
            auto r = bi["tps"].asDouble();
            double v = r ? r.unwrap() : 0;
            if (v >= 30.0 && v <= 20000.0) {
                out.meta.tps = v;
                out.meta.tpsFromHeader = true;
                tpsFound = true;
            }
        }
        if (bi.contains("name") && bi["name"].isString()) {
            auto s = bi["name"].asString();
            if (s) out.meta.levelName = s.unwrap();
        }
    }
    if (!tpsFound)
        warnings.push_back(".gbot: TPS записи не указан — принят 240 (проверьте вручную для нестандартных физ-модов)");

    auto& bindings = root["bindings"];
    XdState p1{}, p2{};
    int64_t lastFrame = -1;
    size_t skipped = 0;
    out.inputs.reserve(bindings.size() * 2);

    for (auto& el : bindings) {
        if (!el.isObject()) { ++skipped; continue; }
        int64_t frame;
        if (el.contains("frame") && el["frame"].isNumber()) {
            auto r = el["frame"].asDouble();
            frame = r ? (int64_t)r.unwrap() : -1;
        } else {
            // нет явного кадра — считаем кадры плотными (по индексу)
            frame = lastFrame + 1;
        }
        if (frame < 0) { ++skipped; continue; }

        XdState np1 = p1, np2 = p2;
        if (el.contains("p1")) readState(el["p1"], np1);
        if (el.contains("p2")) readState(el["p2"], np2);

        emitDiffs(p1, np1, frame, PlayerSlot::P1, out.inputs);
        emitDiffs(p2, np2, frame, PlayerSlot::P2, out.inputs);

        p1 = np1;
        p2 = np2;
        lastFrame = frame;
    }
    if (skipped)
        warnings.push_back(".gbot: пропущено некорректных элементов: " + std::to_string(skipped));

    out.sortInputs();
    return true;
}

bool XDBotParser::parseFile(const std::string& path, Macro& out, std::string& err,
                            std::vector<std::string>& warnings)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "не удалось открыть файл";
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseText(ss.str(), out, err, warnings);
}

std::string XDBotParser::serialize(const Macro& macro) {
    // Сворачиваем события обратно в снимки состояний по кадрам.
    // Состояние кнопки = состояние после последнего события до данного кадра.
    struct Ev { int64_t tick; PlayerSlot p; Button b; bool down; };
    std::vector<Ev> evs;
    for (const auto& in : macro.inputs)
        evs.push_back({in.tick, in.player, in.button, in.isDown});
    std::stable_sort(evs.begin(), evs.end(),
                     [](const Ev& a, const Ev& b) { return a.tick < b.tick; });

    std::map<int64_t, std::array<bool, 10>> snapshots; // кадр -> состояние [p*5 + button]
    auto bIdx = [](Button b) {
        switch (b) {
            case Button::Jump: return 0;
            case Button::Left: return 1;
            case Button::Right: return 2;
            case Button::Up: return 3;
            case Button::Down: return 4;
        }
        return 0;
    };

    std::array<bool, 10> cur{};
    for (const auto& e : evs) {
        cur[(int)e.p * 5 + bIdx(e.b)] = e.down;
        snapshots[e.tick] = cur;
    }

    std::string out;
    out.reserve(96 + snapshots.size() * 120);
    out += "{\n  \"botinfo\": { \"name\": \"";
    std::string name;
    for (char c : macro.meta.levelName) {
        if (c == '"' || c == '\\') out += '\\';
        name += c;
    }
    out += name;
    out += "\", \"format\": \"xstore-v1\" },\n";
    out += "  \"tps\": " + std::to_string(macro.meta.tps) + ",\n";
    out += "  \"bindings\": [";
    size_t i = 0;
    for (auto& [frame, st] : snapshots) {
        if (i++) out += ",";
        auto pack = [&](int p) {
            std::string s = " \"p" + std::to_string(p + 1) + "\": { ";
            s += std::string("\"hold\":") + (st[p*5+0] ? "1" : "0");
            s += std::string(", \"left\":") + (st[p*5+1] ? "1" : "0");
            s += std::string(", \"jump\":") + (st[p*5+0] ? "1" : "0");
            s += std::string(", \"down\":") + (st[p*5+4] ? "1" : "0");
            s += std::string(", \"up\":") + (st[p*5+3] ? "1" : "0");
            s += ", \"rotation\":0, \"second\":0 }";
            return s;
        };
        out += "\n    { \"frame\": " + std::to_string(frame) + "," + pack(0) + "," + pack(1) + " }";
    }
    if (!snapshots.empty()) out += "\n  ";
    out += "]\n}\n";
    return out;
}

} // namespace fwc
