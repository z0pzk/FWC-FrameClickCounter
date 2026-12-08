#include "Physics.h"
#include <cmath>

namespace fwc::physics {

// Горизонтальные скорости, units/s. Классические значения GD
// (0.5x/1x/2x/3x/4x порталы скорости).
static const double kXSpeed[kSpeedCount] = { 251.16, 311.58, 387.42, 468.0, 576.0 };

// Скорость прыжка куба, Vel (GD Docs, Gamemodes, по порталу скорости).
static const double kCubeJump[kSpeedCount] = { 10.62, 11.18, 11.42, 11.23, 11.23 };

// Сила волны, Vel (GD Docs, Gamemodes).
static const double kWave[kSpeedCount] = { 4.186, 5.193, 6.457, 7.8, 9.6 };

// Тяга робота при удержании, Vel (GD Docs, Gamemodes).
static const double kRobotHold[kSpeedCount] = { 5.31, 5.59, 5.71, 5.615, 5.615 };

// Гравитация при 240 TPS и скорости 1x: 0.216 Vel за тик
// (см. примечание GD Docs про 11.18 - 0.216).
static constexpr double kGravityPerTickVels240 = 0.216;
static constexpr double kGravityAccel1XVelsPerSec = kGravityPerTickVels240 * 240.0; // 51.84

static int spIdx(Speed sp) {
    int i = (int)sp;
    if (i < 0) i = 0;
    if (i >= kSpeedCount) i = kSpeedCount - 1;
    return i;
}

double xSpeedUnitsPerSec(Speed sp) { return kXSpeed[spIdx(sp)]; }
double cubeJumpVels(Speed sp) { return kCubeJump[spIdx(sp)]; }
double waveVels(Speed sp) { return kWave[spIdx(sp)]; }
double robotHoldVels(Speed sp) { return kRobotHold[spIdx(sp)]; }

static const double kBallClick[kSpeedCount] = { 3.186, 3.354, 3.426, 3.369, 3.369 };
double ballClickVels(Speed sp) { return kBallClick[spIdx(sp)]; }

double gravityAccelVelsPerSec(Speed sp) {
    // Высота прыжка куба одинакова по порталам: a ~ jumpVel².
    // Множители — вывод из задокументированных скоростей прыжка;
    // эталон — 1x (0.216 Vel/тик при 240 TPS).
    double ratio = kCubeJump[spIdx(sp)] / kCubeJump[1];
    return kGravityAccel1XVelsPerSec * ratio * ratio;
}

double maxFallVels(Gamemode gm) {
    // GD Docs, таблица Max y-velocity.
    switch (gm) {
        case Gamemode::Cube:   return 15.0;
        case Gamemode::Ship:   return 8.0;   // вверх; вниз ограничение 6.4 (см. ниже)
        case Gamemode::Ball:   return 15.0;
        case Gamemode::Ufo:    return 6.4;
        case Gamemode::Wave:   return 0.0;   // скорость волны задаётся явно
        case Gamemode::Robot:  return 15.0;
        case Gamemode::Spider: return 15.0;
        case Gamemode::Swing:  return 8.0;
    }
    return 15.0;
}

double playerRedHalf(Gamemode gm, bool mini) {
    // GD Docs, Hitboxes (размеры, units): половина ширины/высоты.
    if (gm == Gamemode::Wave) return mini ? 3.0 : 5.0;        // 10 / 6
    if (gm == Gamemode::Spider) return mini ? 8.25 : 13.75;   // 27.5 / 16.5
    return mini ? 9.0 : 15.0;                                 // 30 / 18
}

double playerBlueHalf(Gamemode gm, bool mini) {
    if (gm == Gamemode::Wave) return 1.5;                     // 3
    return mini ? 5.0 : 4.5;                                  // 10 / 9
}

// --- орбы (GD Docs, Orbs and Pads) ---------------------------------------
//
// База — жёлтый орб куба (= скорость прыжка куба на текущем портале).
// В таблице «Cube yellow orb, multiplied by X» трактуем базу как
// cubeJumpVels(текущий портал).

double orbJumpVels(Gamemode gm, Speed sp, Orb orb) {
    double base = cubeJumpVels(sp);
    switch (gm) {
        case Gamemode::Cube:
            switch (orb) {
                case Orb::Yellow: return base;            // = скорость прыжка
                case Orb::Pink:   return base * 0.72;
                case Orb::Red:    return base * 1.38;
                case Orb::Blue:   return base * 0.4;      // затем toggle
                case Orb::Green:  return base * -1.0;     // затем toggle
                case Orb::Black:  return -15.0;           // yvel = -15G
            }
            break;
        case Gamemode::Ship:
            switch (orb) {
                case Orb::Yellow: return 8.0;             // yvel = 8G
                case Orb::Pink:   return base * 0.37;
                case Orb::Red:    return base;            // «same as cube yellow orb»
                case Orb::Blue:   return base * 0.4;      // затем toggle
                case Orb::Green:  return base * -0.7;     // затем toggle
                case Orb::Black:  return -14.0;           // затем возврат к -6.4G
            }
            break;
        case Gamemode::Ball:
            switch (orb) {
                case Orb::Yellow: return base * 0.7;
                case Orb::Pink:   return base * 0.7 * 0.77;
                case Orb::Red:    return base * 0.7 * 1.34;
                case Orb::Blue:   return base * 0.4;      // затем toggle
                case Orb::Green:  return base * 0.7 * -1.0; // затем toggle
                case Orb::Black:  return -15.0;
            }
            break;
        case Gamemode::Ufo:
            switch (orb) {
                case Orb::Yellow: return 8.0;             // yvel = 8G
                case Orb::Pink:   return base * 0.42;
                case Orb::Red:    return base * 1.02;
                case Orb::Blue:   return base * 0.4;      // затем toggle
                case Orb::Green:  return -8.0;            // затем toggle
                case Orb::Black:  return -11.2;           // «does not stop accelerating»
            }
            break;
        case Gamemode::Wave:
            return 0.0;                                   // волна: только toggle гравитации
        case Gamemode::Robot:
            switch (orb) {
                case Orb::Yellow: return base * 0.9;
                case Orb::Pink:   return base * 0.72;
                case Orb::Red:    return base * 1.28;
                case Orb::Blue:   return base * 0.4;
                case Orb::Green:  return base * -1.0;
                case Orb::Black:  return -15.0;
            }
            break;
        case Gamemode::Spider:
            switch (orb) {
                case Orb::Yellow: return base * 0.7;
                case Orb::Pink:   return base * 0.7 * 0.77;
                case Orb::Red:    return base * 0.7 * 1.34;
                case Orb::Blue:   return base * 0.4;
                case Orb::Green:  return base * 0.7 * -1.0;
                case Orb::Black:  return -15.0;
            }
            break;
        case Gamemode::Swing:
            switch (orb) {
                case Orb::Yellow: return base * 0.6;
                case Orb::Pink:   return base * 0.72;
                case Orb::Red:    return base * 1.38;
                case Orb::Blue:   return base * 0.4;
                case Orb::Green:  return base * -1.0;
                case Orb::Black:  return -14.0;
            }
            break;
    }
    return base;
}

bool orbTogglesGravity(Gamemode gm, Orb orb) {
    switch (orb) {
        case Orb::Blue: return true;                      // все режимы: 0.4 + toggle
        case Orb::Green: return gm != Gamemode::Wave;     // волна: toggle без скорости
        case Orb::Pink:
        case Orb::Red:
            return gm == Gamemode::Wave;                  // волне жёлтых нет, пинк/ред — тоже toggle-only
        default: return false;
    }
}

// --- пады (GD Docs, Orbs and Pads, таблица Pads) ---------------------------

double padJumpVels(Gamemode gm, Speed sp, Orb padColor) {
    switch (gm) {
        case Gamemode::Cube:
        case Gamemode::Robot:
            switch (padColor) {
                case Orb::Yellow: return 16.0;
                case Orb::Pink:   return 10.4;
                case Orb::Red:    return 20.0;
                case Orb::Blue:   return 6.4;
                default: return 0;
            }
        case Gamemode::Ship:
            switch (padColor) {
                case Orb::Yellow: return 16.0;   // затем 8G на следующий тик (упрощение: клампится к 8)
                case Orb::Pink:   return 5.6;
                case Orb::Red:    return 10.08;
                case Orb::Blue:   return 6.4;
                default: return 0;
            }
        case Gamemode::Ball:
            switch (padColor) {
                case Orb::Yellow: return 9.6;
                case Orb::Pink:   return 6.72;
                case Orb::Red:    return 12.0;
                case Orb::Blue:   return 3.84;
                default: return 0;
            }
        case Gamemode::Ufo:
            switch (padColor) {
                case Orb::Yellow: return 16.0;   // затем 8G (упрощение)
                case Orb::Pink:   return 6.4;
                case Orb::Red:    return 9.6;
                case Orb::Blue:   return 6.4;
                default: return 0;
            }
        case Gamemode::Spider:
            switch (padColor) {
                case Orb::Yellow: return 9.6;
                case Orb::Pink:   return 6.72;
                case Orb::Red:    return 12.0;
                case Orb::Blue:   return 3.84;
                default: return 0;
            }
        case Gamemode::Swing:
            switch (padColor) {
                case Orb::Yellow: return 9.6;
                case Orb::Pink:   return 6.24;
                case Orb::Red:    return 12.0;
                case Orb::Blue:   return 3.84;
                default: return 0;
            }
        case Gamemode::Wave:
            return 0.0;                           // волне важен только синий пад (toggle)
    }
    return 0.0;
}

bool padTogglesGravity(Gamemode, Orb padColor) { return padColor == Orb::Blue; }

const char* gamemodeName(Gamemode gm) {
    switch (gm) {
        case Gamemode::Cube: return "cube";
        case Gamemode::Ship: return "ship";
        case Gamemode::Ball: return "ball";
        case Gamemode::Ufo: return "ufo";
        case Gamemode::Wave: return "wave";
        case Gamemode::Robot: return "robot";
        case Gamemode::Spider: return "spider";
        case Gamemode::Swing: return "swing";
    }
    return "?";
}

} // namespace fwc::physics
