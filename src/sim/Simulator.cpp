#include "Simulator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <sstream>

namespace fwc {

using namespace fwc::physics;

namespace {

// Допуски и константы ре-симуляции
constexpr double kPosTolerance = 1.5;      // units
constexpr double kVelTolerance = 90.0;     // units/s (1.5 Vel)
constexpr int64_t kResimMargin = 60;       // тиков наблюдения после правленого участка

struct Ev {
    size_t globalIndex; // индекс в Macro::inputs
    Button button;
    bool isDown;
};

struct WindowSpan {
    int64_t start = -1, end = -1;
};

int btnIdx(Button b) { return (int)b; }

// Один прогон симуляции
struct Engine {
    const LevelData& lvl;
    double tps;
    double dt;
    bool deep;
    std::vector<bool> usedOnce; // орбы/пады — один раз за попытку

    Engine(const LevelData& l, double t, SimMode mode)
        : lvl(l), tps(std::max(1.0, t)), dt(1.0 / std::max(1.0, t)),
          deep(mode == SimMode::Deep)
    {
        usedOnce.assign(lvl.objects.size(), false);
    }

    static double upSign(const SimPlayer& p) { return p.gravDown ? 1.0 : -1.0; }
    double redHalf(const SimPlayer& p) const { return playerRedHalf(p.gm, p.mini); }
    double blueHalf(const SimPlayer& p) const { return playerBlueHalf(p.gm, p.mini); }

    bool overlap(const SimPlayer& p, const LevelObject& o, double half) const {
        return std::fabs(p.x - o.x) < o.halfW + half && std::fabs(p.y - o.y) < o.halfH + half;
    }

    void objectWindow(double x, size_t& begin, size_t& end) const {
        const double margin = 160.0;
        auto lo = std::lower_bound(lvl.objects.begin(), lvl.objects.end(), x - margin,
            [](const LevelObject& o, double v) { return o.x < v; });
        auto hi = std::upper_bound(lvl.objects.begin(), lvl.objects.end(), x + margin,
            [](double v, const LevelObject& o) { return v < o.x; });
        begin = (size_t)(lo - lvl.objects.begin());
        end = (size_t)(hi - lvl.objects.begin());
    }

    static bool isPortalKind(ObjKind k) {
        return k == ObjKind::PortalMode || k == ObjKind::PortalSpeed ||
               k == ObjKind::PortalGravDown || k == ObjKind::PortalGravUp ||
               k == ObjKind::PortalSizeRegular || k == ObjKind::PortalSizeMini ||
               k == ObjKind::PortalDual || k == ObjKind::PortalSolo;
    }
    static bool isPadKind(ObjKind k) {
        return k >= ObjKind::PadYellow && k <= ObjKind::PadBlue;
    }
    static bool isToggleOrbKind(ObjKind k) {
        // toggle-орбы: клик валиден в ЛЮБОЙ тик пролёта хитбокса
        return k == ObjKind::OrbBlue || k == ObjKind::OrbGreen;
    }

    // ---------------------------------------------------------------- телепорт паука
    void spiderTeleport(SimPlayer& p, bool& applied) {
        applied = true;
        if (!deep) return; // в Medium позиции поверхностей недоступны
        double half = redHalf(p);
        double dir = -upSign(p); // ищем поверхность «против гравитации»
        double bestY = std::numeric_limits<double>::quiet_NaN();
        size_t begin, end;
        objectWindow(p.x, begin, end);
        for (size_t i = begin; i < end; ++i) {
            const LevelObject& o = lvl.objects[i];
            if (o.kind != ObjKind::Solid && o.kind != ObjKind::Slope) continue;
            if (std::fabs(p.x - o.x) >= o.halfW + half * 0.5) continue;
            bool inDirection = dir > 0 ? (o.y - o.halfH > p.y + half) : (o.y + o.halfH < p.y - half);
            if (!inDirection) continue;
            double target = dir > 0 ? (o.y - o.halfH) : (o.y + o.halfH);
            if (std::isnan(bestY) || (dir > 0 ? target < bestY : target > bestY))
                bestY = target;
        }
        if (!std::isnan(bestY)) {
            p.y = bestY + upSign(p) * half;
            p.gravDown = !p.gravDown;
            p.yvel = 0;
            p.onGround = true;
        }
        // поверхности нет — телепорта нет (как в игре пустой клик паука)
    }

    // ---------------------------------------------------------------- орбы/пады
    bool applyOrb(SimPlayer& p, size_t orbIdx, ClickKind& kindOut) {
        const LevelObject& o = lvl.objects[orbIdx];
        if (usedOnce[orbIdx]) return false;
        usedOnce[orbIdx] = true;
        kindOut = ClickKind::Fixed;

        if (p.gm == Gamemode::Wave) {
            // волне важен только toggle
            p.gravDown = !p.gravDown;
            kindOut = ClickKind::Window;
            return true;
        }

        switch (o.kind) {
            case ObjKind::OrbYellow: case ObjKind::OrbPink: case ObjKind::OrbRed: {
                Orb orb = o.kind == ObjKind::OrbYellow ? Orb::Yellow
                        : o.kind == ObjKind::OrbPink ? Orb::Pink : Orb::Red;
                double v = orbJumpVels(p.gm, p.speed, orb);
                p.yvel = upSign(p) * velsToUnitsPerSec(v);
                break;
            }
            case ObjKind::OrbBlue: case ObjKind::OrbGreen: {
                Orb orb = o.kind == ObjKind::OrbBlue ? Orb::Blue : Orb::Green;
                double v = orbJumpVels(p.gm, p.speed, orb);
                if (o.kind == ObjKind::OrbBlue) {
                    p.gravDown = !p.gravDown;
                    p.yvel = upSign(p) * velsToUnitsPerSec(std::fabs(v));
                } else {
                    p.yvel = -upSign(p) * velsToUnitsPerSec(std::fabs(v));
                    p.gravDown = !p.gravDown;
                }
                kindOut = ClickKind::Window;
                break;
            }
            case ObjKind::OrbBlack: {
                p.yvel = -upSign(p) * velsToUnitsPerSec(15.0);
                break;
            }
            case ObjKind::OrbSpider: {
                bool applied = false;
                spiderTeleport(p, applied);
                break;
            }
            case ObjKind::OrbDash: case ObjKind::OrbGravityDash: {
                double a = o.rotationDeg;
                if (a >= 90.0 && a <= 270.0) a = 180.0 - a; // GD Docs: приведение угла
                a = std::clamp(a, -70.0, 70.0);
                p.dashing = true;
                p.dashAngleDeg = a;
                if (o.kind == ObjKind::OrbGravityDash) p.gravDown = !p.gravDown;
                break;
            }
            default:
                return false;
        }
        return true;
    }

    bool applyPad(SimPlayer& p, size_t padIdx) {
        const LevelObject& o = lvl.objects[padIdx];
        if (usedOnce[padIdx]) return false;
        if (p.gm == Gamemode::Wave) {
            if (o.kind == ObjKind::PadBlue) { usedOnce[padIdx] = true; p.gravDown = !p.gravDown; return true; }
            return false;
        }
        Orb c;
        switch (o.kind) {
            case ObjKind::PadYellow: c = Orb::Yellow; break;
            case ObjKind::PadPink:   c = Orb::Pink;   break;
            case ObjKind::PadRed:    c = Orb::Red;    break;
            case ObjKind::PadBlue:   c = Orb::Blue;   break;
            default: return false;
        }
        usedOnce[padIdx] = true;
        double v = padJumpVels(p.gm, p.speed, c);
        if (c == Orb::Blue) {
            p.yvel = upSign(p) * velsToUnitsPerSec(v);
            p.gravDown = !p.gravDown;
            return true;
        }
        p.yvel = upSign(p) * velsToUnitsPerSec(v);
        return true;
    }

    void applyPortal(SimPlayer& p, const LevelObject& o) {
        switch (o.kind) {
            case ObjKind::PortalMode: p.gm = (Gamemode)std::clamp(o.gamemode, 0, 7); p.dashing = false; break;
            case ObjKind::PortalSpeed: p.speed = (Speed)std::clamp(o.speed, 0, 4); break;
            case ObjKind::PortalGravDown: p.gravDown = true; break;
            case ObjKind::PortalGravUp: p.gravDown = false; break;
            case ObjKind::PortalSizeRegular: p.mini = false; break;
            case ObjKind::PortalSizeMini: p.mini = true; break;
            case ObjKind::PortalDual: break;
            case ObjKind::PortalSolo: break;
            default: break;
        }
    }

    // ---------------------------------------------------------------- клики режимов
    bool gamemodeClick(SimPlayer& p) {
        double up = upSign(p);
        switch (p.gm) {
            case Gamemode::Cube:
                if (!p.onGround) return false;
                p.yvel = up * velsToUnitsPerSec(cubeJumpVels(p.speed));
                p.onGround = false;
                return true;
            case Gamemode::Ball:
                if (!p.onGround) return false;
                p.yvel = up * velsToUnitsPerSec(ballClickVels(p.speed));
                p.gravDown = !p.gravDown;
                p.onGround = false;
                return true;
            case Gamemode::Ufo:
                p.yvel = up * velsToUnitsPerSec(kUfoClickVels);
                return true;
            case Gamemode::Robot:
                p.yvel = up * velsToUnitsPerSec(robotHoldVels(p.speed));
                return true;
            case Gamemode::Spider: {
                bool applied = false;
                spiderTeleport(p, applied);
                return applied;
            }
            case Gamemode::Swing:
                p.yvel *= 0.8;
                p.gravDown = !p.gravDown;
                return true;
            default: // ship/wave — клик ничего не делает, важен hold
                return false;
        }
    }

    // ---------------------------------------------------------------- физика тика
    void physicsStep(SimPlayer& p) {
        double up = upSign(p);
        double g = gravityAccelVelsPerSec(p.speed) * kUnitsPerVel; // units/s²

        if (p.gm == Gamemode::Wave) {
            // волна игнорирует гравитацию: скорость задаётся hold/release
            double w = velsToUnitsPerSec(waveVels(p.speed));
            p.yvel = (p.holding ? up : -up) * w;
            p.dashing = false;
            return;
        }

        if (p.dashing) {
            double v = xSpeedUnitsPerSec(p.speed);
            p.yvel = v * std::tan(p.dashAngleDeg * 3.14159265358979323846 / 180.0);
            if (!p.holding) p.dashing = false; // упрощение: дэш до release
            return;
        }

        switch (p.gm) {
            case Gamemode::Ship: {
                // упрощение ship (docs: «not fully understood»): амплитуда = гравитации
                p.yvel += (p.holding ? +g : -g) * up * dt;
                double upCap = velsToUnitsPerSec(8.0);
                double downCap = velsToUnitsPerSec(6.4);
                p.yvel = std::clamp(p.yvel, -downCap, upCap);
                break;
            }
            case Gamemode::Robot: {
                if (p.holding) {
                    // удержание отключает гравитацию и держит тягу (GD Docs)
                    p.yvel = up * velsToUnitsPerSec(robotHoldVels(p.speed));
                } else {
                    // упрощение: гравитация возвращается сразу после release
                    p.yvel -= g * up * dt;
                    double maxFall = velsToUnitsPerSec(maxFallVels(p.gm));
                    if (up > 0) p.yvel = std::max(p.yvel, -maxFall);
                    else p.yvel = std::min(p.yvel, maxFall);
                }
                break;
            }
            case Gamemode::Swing: {
                double dir = p.holding ? -up : +up; // hold — по гравитации, release — против
                p.yvel += dir * g * dt;
                double cap = velsToUnitsPerSec(8.0);
                p.yvel = std::clamp(p.yvel, -cap, cap);
                break;
            }
            default: {
                p.yvel -= g * up * dt;
                double maxFall = velsToUnitsPerSec(maxFallVels(p.gm));
                if (up > 0) p.yvel = std::max(p.yvel, -maxFall);
                else p.yvel = std::min(p.yvel, maxFall);
                break;
            }
        }
    }

    void integrate(SimPlayer& p) {
        double vx;
        if (lvl.platformer) {
            vx = ((p.right ? 1.0 : 0.0) - (p.left ? 1.0 : 0.0)) * xSpeedUnitsPerSec(p.speed);
        } else {
            vx = xSpeedUnitsPerSec(p.speed);
        }
        p.x += vx * dt;
        p.y += p.yvel * dt;
    }

    void groundClamp(SimPlayer& p) {
        double half = redHalf(p);
        if (p.gravDown && p.y - half <= kGroundY) {
            p.y = kGroundY + half;
            if (p.yvel < 0) p.yvel = 0;
            p.onGround = true;
            return;
        }
        p.onGround = false;
    }

    // Deep-коллизии; true — смерть
    bool collide(SimPlayer& p) {
        if (!deep) return false;
        double half = redHalf(p);
        size_t begin, end;
        objectWindow(p.x, begin, end);
        for (size_t i = begin; i < end; ++i) {
            const LevelObject& o = lvl.objects[i];
            if (o.kind == ObjKind::Other) continue;
            if (!overlap(p, o, half)) continue;
            if (o.kind == ObjKind::Hazard) return true;
            if (o.kind != ObjKind::Solid && o.kind != ObjKind::Slope) continue;

            double dx = p.x - o.x, dy = p.y - o.y;
            double penX = o.halfW + half - std::fabs(dx);
            double penY = o.halfH + half - std::fabs(dy);
            if (penY <= penX) {
                bool fromAbove = dy > 0;
                bool landing = (fromAbove && p.gravDown) || (!fromAbove && !p.gravDown);
                p.y += fromAbove ? penY : -penY;
                if (landing) {
                    p.yvel = 0;
                    p.onGround = true;
                } else if (p.gm == Gamemode::Ship || p.gm == Gamemode::Wave ||
                           p.gm == Gamemode::Swing || p.gm == Gamemode::Ufo) {
                    p.yvel = 0; // скольжение о потолок
                } else {
                    return true; // удар головой
                }
            } else {
                return true; // боковое столкновение
            }
        }
        return false;
    }
};

// Полный прогон (или участок от снапшота). Заполняет snapshots/clicks.
struct RunCtx {
    Engine eng;
    std::vector<Ev> evLists[2];
    size_t evPos[2] = { 0, 0 };
    size_t downCredit[2][5]; // индекс активного down-события по кнопкам
    bool pressEdgeThisTick[2][5];
    std::vector<WindowSpan> toggleSpans; // по индексу объекта
    std::map<size_t, bool> spanOpen;

    RunCtx(const LevelData& lvl, double tps, SimMode mode)
        : eng(lvl, tps, mode)
    {
        for (int pi = 0; pi < 2; ++pi)
            for (int b = 0; b < 5; ++b) { downCredit[pi][b] = SIZE_MAX; pressEdgeThisTick[pi][b] = false; }
        toggleSpans.assign(lvl.objects.size(), WindowSpan{});
    }

    void buildEventLists(const Macro& macro) {
        for (int pi = 0; pi < 2; ++pi) evLists[pi].clear();
        for (size_t i = 0; i < macro.inputs.size(); ++i) {
            const MacroInput& in = macro.inputs[i];
            int pi = in.player == PlayerSlot::P2 ? 1 : 0;
            evLists[pi].push_back({ i, in.button, in.isDown });
        }
    }

    SimState seedState() const {
        SimState st;
        auto seed = [&](SimPlayer& p) {
            p.x = eng.lvl.playerStartX;
            p.y = eng.lvl.playerStartY;
            p.yvel = 0;
            p.gm = (Gamemode)std::clamp(eng.lvl.startGamemode, 0, 7);
            p.speed = (Speed)std::clamp(eng.lvl.startSpeed, 0, 4);
            p.mini = eng.lvl.startMini;
            p.gravDown = true;
            p.onGround = true;
            p.holding = false;
        };
        seed(st.p1);
        seed(st.p2);
        st.dual = eng.lvl.twoPlayer;
        return st;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Simulator
// ---------------------------------------------------------------------------

void Simulator::setLevel(LevelData data) {
    std::stable_sort(data.objects.begin(), data.objects.end(),
                     [](const LevelObject& a, const LevelObject& b) { return a.x < b.x; });
    m_level = std::move(data);
}

static SimState seedFromLevel(const LevelData& lvl) {
    SimState st;
    auto seed = [&](SimPlayer& p) {
        p.x = lvl.playerStartX;
        p.y = lvl.playerStartY;
        p.yvel = 0;
        p.gm = (Gamemode)std::clamp(lvl.startGamemode, 0, 7);
        p.speed = (Speed)std::clamp(lvl.startSpeed, 0, 4);
        p.mini = lvl.startMini;
        p.gravDown = true;
        p.onGround = true;
    };
    seed(st.p1);
    seed(st.p2);
    st.dual = lvl.twoPlayer;
    return st;
}

static void copyClickSkeleton(const Macro& macro, std::vector<ClickInfo>& clicks) {
    clicks.clear();
    clicks.resize(macro.inputs.size());
    for (size_t i = 0; i < macro.inputs.size(); ++i) {
        ClickInfo& c = clicks[i];
        c.downIndex = i;
        c.upIndex = SIZE_MAX;
        c.player = macro.inputs[i].player;
        c.button = macro.inputs[i].button;
        c.tick = macro.inputs[i].tick;
        c.isDown = macro.inputs[i].isDown;
    }
    // связываем down <-> up в канале (player, button)
    std::map<std::pair<int, int>, size_t> openDown;
    for (size_t i = 0; i < macro.inputs.size(); ++i) {
        auto key = std::make_pair((int)macro.inputs[i].player, (int)macro.inputs[i].button);
        if (macro.inputs[i].isDown) {
            openDown[key] = i;
        } else {
            auto it = openDown.find(key);
            if (it != openDown.end()) {
                clicks[it->second].upIndex = i;
                openDown.erase(it);
            }
        }
    }
}

void Simulator::refreshClickSkeleton(const Macro& macro, SimResult& result) {
    copyClickSkeleton(macro, result.clicks);
}

// Ядро прогона: [startTick .. stopTick]; snapshots пушатся с индекса startTick.
static void runEngine(const LevelData& lvl, const Macro& macro, double tps, SimMode mode,
                      int64_t stopTickExclusive, const SimState* startState, int64_t startTick,
                      SimResult& out)
{
    RunCtx ctx(lvl, tps, mode);
    ctx.buildEventLists(macro);
    // ищем позицию событий для startTick
    for (int pi = 0; pi < 2; ++pi) {
        size_t pos = 0;
        while (pos < ctx.evLists[pi].size()) {
            const MacroInput& in = macro.inputs[ctx.evLists[pi][pos].globalIndex];
            if (in.tick >= startTick) break;
            ++pos;
        }
        ctx.evPos[pi] = pos;
    }

    SimState st = startState ? *startState : seedFromLevel(lvl);

    if (startState == nullptr) copyClickSkeleton(macro, out.clicks);

    for (int64_t t = startTick; t < stopTickExclusive; ++t) {
        out.snapshots.push_back({ t, st });

        // --- события тика ---
        for (int pi = 0; pi < 2; ++pi) {
            SimPlayer& p = pi == 0 ? st.p1 : st.p2;
            auto& list = ctx.evLists[pi];
            size_t& pos = ctx.evPos[pi];
            for (int b = 0; b < 5; ++b) ctx.pressEdgeThisTick[pi][b] = false;
            while (pos < list.size()) {
                const MacroInput& in = macro.inputs[list[pos].globalIndex];
                if (in.tick > t) break;
                bool* flag = nullptr;
                switch (in.button) {
                    case Button::Jump: flag = &p.holding; break;
                    case Button::Left: flag = &p.left; break;
                    case Button::Right: flag = &p.right; break;
                    case Button::Up: flag = &p.up; break;
                    case Button::Down: flag = &p.downKey; break;
                }
                if (flag) *flag = in.isDown;
                if (in.isDown) {
                    ctx.pressEdgeThisTick[pi][(int)in.button] = true;
                    ctx.downCredit[pi][(int)in.button] = list[pos].globalIndex;
                } else if (ctx.downCredit[pi][(int)in.button] == list[pos].globalIndex) {
                    ctx.downCredit[pi][(int)in.button] = SIZE_MAX;
                }
                ++pos;
            }
        }

        auto simulatePlayer = [&](SimPlayer& p, int pi) {
            if (p.dead) return;

            // --- обработка нажатий ДО шага физики (позиция = конец прошлого тика) ---
            size_t begin, end;
            ctx.eng.objectWindow(p.x, begin, end);

            auto tryOrbPress = [&](Button btn, size_t evIdx) -> bool {
                if (btn != Button::Jump) return false;
                // орб в зоне?
                for (size_t i = begin; i < end; ++i) {
                    const LevelObject& o = lvl.objects[i];
                    if (o.kind < ObjKind::OrbYellow || o.kind > ObjKind::OrbGravityDash) continue;
                    if (!ctx.eng.overlap(p, o, ctx.eng.blueHalf(p))) continue;
                    ClickKind kind = ClickKind::Fixed;
                    if (ctx.eng.applyOrb(p, i, kind)) {
                        ClickInfo& c = out.clicks[evIdx];
                        c.kind = kind;
                        c.real = true;
                        if (kind == ClickKind::Window && ctx.toggleSpans[i].start >= 0) {
                            c.windowStart = ctx.toggleSpans[i].start;
                            c.windowEnd = ctx.toggleSpans[i].end;
                        }
                        return true;
                    }
                }
                return false;
            };

            // press-edge: «кликают» только нажатия Jump
            if (ctx.pressEdgeThisTick[pi][(int)Button::Jump]) {
                size_t evIdx = ctx.downCredit[pi][(int)Button::Jump];
                if (evIdx != SIZE_MAX) {
                    ClickInfo& c = out.clicks[evIdx];
                    if (!tryOrbPress(Button::Jump, evIdx)) {
                        if (ctx.eng.gamemodeClick(p)) {
                            c.real = true;
                        } else {
                            // пустое нажатие (в воздухе без орба) — свойство клика, не ошибка
                            c.real = false;
                            c.reason = "нет поверхности/орба в тик нажатия";
                        }
                    }
                }
            }

            // удержание: авто-повтор прыжка куба/шара с земли
            if (p.holding && (p.gm == Gamemode::Cube || p.gm == Gamemode::Ball) && p.onGround) {
                size_t evIdx = ctx.downCredit[pi][(int)Button::Jump];
                if (evIdx != SIZE_MAX && !out.clicks[evIdx].real) {
                    if (ctx.eng.gamemodeClick(p)) out.clicks[evIdx].real = true;
                }
            }

            // --- порталы ---
            for (size_t i = begin; i < end; ++i) {
                const LevelObject& o = lvl.objects[i];
                if (!Engine::isPortalKind(o.kind)) continue;
                if (ctx.eng.overlap(p, o, ctx.eng.redHalf(p))) ctx.eng.applyPortal(p, o);
            }

            // --- физика и движение ---
            ctx.eng.physicsStep(p);
            ctx.eng.integrate(p);
            ctx.eng.groundClamp(p);

            // --- пады (авто) ---
            {
                size_t b2, e2;
                ctx.eng.objectWindow(p.x, b2, e2);
                for (size_t i = b2; i < e2; ++i) {
                    const LevelObject& o = lvl.objects[i];
                    if (!Engine::isPadKind(o.kind)) continue;
                    if (ctx.eng.overlap(p, o, ctx.eng.blueHalf(p))) ctx.eng.applyPad(p, i);
                }
            }

            // --- коллизии (Deep) ---
            if (ctx.eng.collide(p)) { p.dead = true; return; }

            // --- орб-окна: интервалы перекрытия toggle-орбов (Deep) ---
            if (ctx.eng.deep) {
                size_t b3, e3;
                ctx.eng.objectWindow(p.x, b3, e3);
                for (size_t i = b3; i < e3; ++i) {
                    const LevelObject& o = lvl.objects[i];
                    if (!Engine::isToggleOrbKind(o.kind)) continue;
                    bool inside = ctx.eng.overlap(p, o, ctx.eng.blueHalf(p));
                    bool& open = ctx.spanOpen[i];
                    WindowSpan& span = ctx.toggleSpans[i];
                    if (inside && !open) {
                        open = true;
                        if (span.start < 0) { span.start = t; span.end = t; }
                    } else if (inside && open) {
                        span.end = t;
                    } else if (!inside && open) {
                        open = false;
                        span.end = t;
                    }
                }
            }
        };

        simulatePlayer(st.p1, 0);
        if (st.dual || lvl.twoPlayer) simulatePlayer(st.p2, 1);

        if (st.p1.dead || st.p2.dead) {
            out.deathTick = t;
            break;
        }
        out.simulatedTicks = t + 1 - startTick;
    }
}

SimResult Simulator::run(const Macro& macro, double tps, SimMode mode, bool crossCheck240) {
    SimResult res;
    res.tps = tps;
    res.mode = mode;
    res.maxTick = macro.maxTick();
    const int64_t totalTicks = std::max<int64_t>(res.maxTick + 240, 600);

    runEngine(m_level, macro, tps, mode, totalTicks, nullptr, 0, res);

    // классификация кликов для Medium/Deep: «реальные» уже помечены;
    // все клики по умолчанию Fixed
    if (mode == SimMode::Medium) {
        for (auto& c : res.clicks) {
            if (!c.real) {
                if (c.isDown && c.reason.empty())
                    c.reason = "не меняет состояние (пустое нажатие)";
            }
        }
        res.ok = true;
        return res;
    }

    res.ok = true;

    if (crossCheck240 && std::fabs(tps - 240.0) > 0.5) {
        std::string warn;
        int64_t deathA = -1, deathB = -1;
        if (crossCheck(macro, m_level, tps, 240.0, warn, deathA, deathB)) {
            res.warning = warn;
        }
    }
    return res;
}

bool Simulator::crossCheck(const Macro& macro, const LevelData& level,
                           double tpsA, double tpsB, std::string& warningOut,
                           int64_t& deathTickA, int64_t& deathTickB)
{
    Simulator sim;
    sim.setLevel(level);
    SimResult a = sim.run(macro, tpsA, SimMode::Deep, false);
    SimResult b = sim.run(macro, tpsB, SimMode::Deep, false);
    deathTickA = a.deathTick;
    deathTickB = b.deathTick;

    bool mismatch = false;
    if (a.deathTick != b.deathTick) {
        mismatch = true;
    } else {
        // сравнение траекторий по сэмплам
        int64_t n = std::min(a.simulatedTicks, b.simulatedTicks);
        for (int64_t t = 0; t < n; t += 240) {
            if (t >= (int64_t)a.snapshots.size() || t >= (int64_t)b.snapshots.size()) break;
            const SimState& sa = a.snapshots[(size_t)t].state;
            const SimState& sb = b.snapshots[(size_t)t].state;
            if (std::fabs(sa.p1.x - sb.p1.x) > 4.0 || std::fabs(sa.p1.y - sb.p1.y) > 4.0 ||
                std::fabs(sa.p1.yvel - sb.p1.yvel) > 4.0 * kUnitsPerVel) {
                mismatch = true;
                break;
            }
        }
    }
    if (mismatch) {
        std::ostringstream oss;
        oss << "кросс-проверка TPS: траектория при " << tpsA << " TPS отличается от 240 TPS"
            << " (deathTick " << deathTickA << " vs " << deathTickB << ")";
        warningOut = oss.str();
        return true;
    }
    warningOut.clear();
    return false;
}

// тривиальный форматтер не нужен: std::to_string

bool Simulator::revalidate(const Macro& macro, SimResult& result,
                           int64_t fromTick, int64_t toTick, std::string& err)
{
    err.clear();
    if (result.mode != SimMode::Deep || result.snapshots.empty()) {
        err = "ре-симуляция требует завершённого Deep-анализа";
        return false;
    }
    if (fromTick < 0) fromTick = 0;
    if (toTick < fromTick) toTick = fromTick;

    SimSnapshot snap = result.snapshots[(size_t)std::min<int64_t>(fromTick, (int64_t)result.snapshots.size() - 1)];

    // прогон участка с маржином наблюдения
    SimResult patch;
    patch.tps = result.tps;
    patch.mode = result.mode;
    copyClickSkeleton(macro, patch.clicks);

    runEngine(m_level, macro, result.tps, SimMode::Deep,
              toTick + kResimMargin, &snap.state, snap.tick, patch);

    // --- сравнение с базовой траекторией ---
    bool diverged = patch.deathTick >= 0 && result.deathTick < 0;
    if (!diverged) {
        int64_t watch = std::min<int64_t>(toTick + kResimMargin, (int64_t)result.snapshots.size());
        for (int64_t t = snap.tick; t < watch; t += 8) {
            const SimState& base = result.snapshots[(size_t)t].state;
            const SimState& cur = patch.snapshots[(size_t)(t - snap.tick)].state;
            if (std::fabs(base.p1.x - cur.p1.x) > kPosTolerance ||
                std::fabs(base.p1.y - cur.p1.y) > kPosTolerance ||
                std::fabs(base.p1.yvel - cur.p1.yvel) > kVelTolerance) {
                diverged = true;
                break;
            }
        }
    }

    if (diverged) {
        // помечаем все клики правленого участка невалидными
        for (auto& c : result.clicks) {
            if (c.tick >= fromTick && c.tick <= toTick) {
                c.valid = false;
                c.reason = patch.deathTick >= 0
                    ? "правка уводит в смерть (ре-симуляция)"
                    : "траектория после правки разошлась с базовой";
            }
        }
        err = "правка не прошла валидацию";
        return false;
    }

    // --- успех: подменяем снапшоты и валидируем клики участка ---
    for (int64_t t = snap.tick; t < toTick + kResimMargin && t < (int64_t)result.snapshots.size(); ++t) {
        size_t idx = (size_t)t;
        size_t pIdx = (size_t)(t - snap.tick);
        if (pIdx >= patch.snapshots.size()) break;
        result.snapshots[idx].state = patch.snapshots[pIdx].state;
    }

    // валидация кликов: Window-клик должен остаться внутри своего окна
    for (auto& c : result.clicks) {
        if (c.tick < fromTick || c.tick > toTick) continue;
        if (c.kind != ClickKind::Window) continue;
        if (c.tick < c.windowStart || c.tick > c.windowEnd) {
            c.valid = false;
            c.reason = "клик вне орб-окна";
        } else {
            c.valid = true;
            c.reason.clear();
        }
    }
    return true;
}

} // namespace fwc
