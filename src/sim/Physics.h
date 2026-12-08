#pragma once
// ВСЕ константы физики 2.208 вынесены в один файл (Physics.cpp).
//
// Источники значений (не выдуманы):
//  * GD Docs (boomlings.dev/reference/player_physics) — Gamemodes / Orbs and
//    Pads / Hitboxes: скорости в Vels, коэффициенты орбов и падов, максимумы
//    вертикальной скорости, размеры хитбоксов. 1 Vel = 60 units/s, 1 блок = 30
//    units, верх земли y = 105.
//  * Биндинги Geode SDK (bindings/2.208) — GameObjectType, LevelSettingsObject,
//    GJGameState, PlayerObject (m_yVelocity, m_playerSpeed, ...).
//
// Гравитация: по документации ускорение задаётся «на тик»; при 240 TPS и
// скорости 1x это 0.216 Vel/тик (11.18 - 0.216 = 10.964 на первом тике
// прыжка). Мы храним скорости в units/s и применяем a/tps за тик — так
// траектория инвариантна к TPS (как и задумано физ-модами).
//
// Зависящие от портала скорости множители гравитации выведены из
// задокументированных скоростей прыжка (высота прыжка постоянна:
// a = k * (jumpVel(sp) / jumpVel(1x))²). Значения помечены как вывод,
// при желании поправьте kGravity1X только здесь.

#include "../macro/MacroInput.h"

namespace fwc::physics {

enum class Gamemode : int { Cube = 0, Ship = 1, Ball = 2, Ufo = 3, Wave = 4, Robot = 5, Spider = 6, Swing = 7 };
enum class Speed : int { S05 = 0, S1 = 1, S2 = 2, S3 = 3, S4 = 4 };

// --- базовые величины ---
inline constexpr double kUnitsPerVel = 60.0;  // 1 Vel = 60 units/s
inline constexpr double kBlockSize   = 30.0;  // 1 блок = 30 units
inline constexpr double kGroundY     = 105.0; // верхняя кромка земли, units
inline constexpr int    kSpeedCount  = 5;     // порталы скорости 0.5x..4x

// --- горизонтальные скорости, units/s (классическая таблица GD) ---
double xSpeedUnitsPerSec(Speed sp);           // 251.16 / 311.58 / 387.42 / 468.0 / 576.0

// --- прыжок куба, Vel (документировано по порталу скорости) ---
double cubeJumpVels(Speed sp);                // 10.62 / 11.18 / 11.42 / 11.23 / 11.23

// --- вертикальные максимумы, Vel (падение; для ship это и потолок подъёма) ---
double maxFallVels(Gamemode gm);              // 15 / 6.4(ship) / 15 / 6.4 / - / 15 / 15 / 8

// --- волна, Vel (сила удержания) ---
double waveVels(Speed sp);                    // 4.186 / 5.193 / 6.457 / 7.8 / 9.6
inline constexpr double kMiniWaveSlope = 1.0; // уточнить при необходимости (большая волна = 45°)

// --- робот, Vel (постоянная тяга при удержании) ---
double robotHoldVels(Speed sp);               // 5.31 / 5.59 / 5.71 / 5.615 / 5.615

// --- клик шара и UFO, Vel ---
double ballClickVels(Speed sp);               // 3.186 / 3.354 / 3.426 / 3.369 / 3.369
inline constexpr double kUfoClickVels = 7.0;  // все порталы скорости

// --- гравитация, Vels/s (пересчёт в units/s² через kUnitsPerVel) ---
// 1x/240tps: 0.216 Vel за тик => a = 0.216 * 240 = 51.84 Vel/s.
double gravityAccelVelsPerSec(Speed sp);

// --- хитбоксы игрока (половина размера, units; по GD Docs Hitboxes) ---
double playerRedHalf(Gamemode gm, bool mini);   // столкновения/смерть: 30/18, wave 10/6, spider 27.5/16.5
double playerBlueHalf(Gamemode gm, bool mini);  // активация орбов: 9/10, wave 3

// --- орбы: итоговая скорость прыжка в Vel для (режим, орб, портал) ---
// Коэффициенты — из таблицы Orbs and Pads (куб-жёлтый орб = cubeJumpVels(sp)).
enum class Orb : int { Yellow = 0, Pink = 1, Red = 2, Blue = 3, Green = 4, Black = 5 };
double orbJumpVels(Gamemode gm, Speed sp, Orb orb);
// Переключает ли орб гравитацию (toggle-орбы — кандидаты Window-кликов).
bool orbTogglesGravity(Gamemode gm, Orb orb);

// --- пады: скорость в Vel ---
double padJumpVels(Gamemode gm, Speed sp, Orb padColor); // padColor: Yellow/Pink/Red/Blue
bool padTogglesGravity(Gamemode gm, Orb padColor);

inline double velsToUnitsPerSec(double vels) { return vels * kUnitsPerVel; }

const char* gamemodeName(Gamemode gm);
} // namespace fwc::physics
