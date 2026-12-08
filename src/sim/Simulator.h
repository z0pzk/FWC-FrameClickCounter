#pragma once
// Детерминированная симуляция игрока по макро.
//
//  Medium — полная физика (порталы, орбы, пады по позициям объектов) БЕЗ
//           коллизий с блоками/шипами: определяет «реальные» клики,
//           отсекает пустые нажатия, поддерживает 2P.
//  Deep   — Medium + коллизии с хитбоксами объектов, корректные пары
//           down/up, орб-окна из реальных хитбоксов toggle-орбов,
//           кросс-проверка TPS (заявленный vs 240).
//
// Снапшоты состояния хранятся на КАЖДЫЙ тик — ре-симуляция после правки
// стартует с ближайшего снапшота, а не с нуля.
//
// Всё выполняется на POD-данных (LevelData снимается с уровня в главный
// поток один раз) — симуляция безопасно гоняется на фоновом потоке.

#include "../macro/MacroInput.h"
#include "Physics.h"
#include <string>
#include <vector>

namespace fwc {

enum class ObjKind : uint8_t {
    Solid, Slope, Hazard,
    OrbYellow, OrbPink, OrbRed, OrbBlue, OrbGreen, OrbBlack, OrbSpider, OrbDash, OrbGravityDash,
    PadYellow, PadPink, PadRed, PadBlue,
    PortalMode, PortalSpeed, PortalGravDown, PortalGravUp, PortalSizeRegular, PortalSizeMini,
    PortalDual, PortalSolo,
    Other
};

struct LevelObject {
    ObjKind kind = ObjKind::Other;
    float x = 0, y = 0;          // центр, units (пространство уровня)
    float halfW = 15, halfH = 15; // половина хитбокса
    float rotationDeg = 0;
    int gamemode = 0;            // PortalMode: physics::Gamemode
    int speed = 1;               // PortalSpeed: physics::Speed
    int objectID = 0;
};

struct LevelData {
    bool platformer = false;
    bool twoPlayer = false;
    int startGamemode = 0;  // physics::Gamemode
    int startSpeed = 1;     // physics::Speed (Normal)
    bool startMini = false;
    double playerStartX = 0.0;
    double playerStartY = physics::kGroundY + 15.0;
    std::vector<LevelObject> objects; // отсортированы по x
    int unknownObjects = 0;           // не распознанных объектов (точность симуляции ниже)
};

struct SimPlayer {
    double x = 0, y = 0;
    double yvel = 0;                 // units/s
    physics::Gamemode gm = physics::Gamemode::Cube;
    physics::Speed speed = physics::Speed::S1;
    bool mini = false;
    bool gravDown = true;
    bool onGround = true;
    bool dead = false;
    bool holding = false;
    bool dashing = false;
    double dashAngleDeg = 0;
    // клавиши платформера/2P
    bool left = false, right = false, up = false, downKey = false;
};

struct SimState {
    SimPlayer p1;
    SimPlayer p2;
    bool dual = false;
};

struct SimSnapshot {
    int64_t tick = 0;
    SimState state;
};

enum class SimMode { Medium, Deep };
enum class ClickKind : uint8_t { Fixed, Window };

struct ClickInfo {
    size_t downIndex = SIZE_MAX;   // индекс события нажатия в Macro::inputs
    size_t upIndex = SIZE_MAX;     // индекс события отпускания (если есть)
    PlayerSlot player = PlayerSlot::P1;
    Button button = Button::Jump;
    int64_t tick = 0;
    bool isDown = true;
    ClickKind kind = ClickKind::Fixed;
    int64_t windowStart = -1;      // Window: валиден в любом тике [start..end]
    int64_t windowEnd = -1;
    bool valid = true;             // изменил ли состояние / выжил ли игрок
    bool real = false;             // «реальный» клик (меняет траекторию)
    std::string reason;            // почему невалиден / почему отсечён
};

struct SimResult {
    bool ok = false;
    std::string error;
    std::string warning;           // например, расхождение кросс-проверки TPS
    double tps = 240.0;
    SimMode mode = SimMode::Medium;
    std::vector<SimSnapshot> snapshots;  // snapshot[i] = состояние НА НАЧАЛЕ тика i
    std::vector<ClickInfo> clicks;       // по каждому down/up-каналу
    int64_t deathTick = -1;
    int64_t simulatedTicks = 0;
    int64_t maxTick = 0;
};

class Simulator {
public:
    void setLevel(LevelData data);

    // Полная симуляция макро. crossCheck240 (Deep): дополнительный прогон
    // на 240 TPS; при расхождении — warning.
    SimResult run(const Macro& macro, double tps, SimMode mode, bool crossCheck240);

    // Ре-симуляция участка [fromTick .. toTick+margin] со снапшота,
    // валидация кликов участка. Возвращает обновлённые ClickInfo.
    bool revalidate(const Macro& macro, SimResult& result,
                    int64_t fromTick, int64_t toTick, std::string& err);

    // Кросс-проверка: тот же макро на другом TPS.
    static bool crossCheck(const Macro& macro, const LevelData& level,
                           double tpsA, double tpsB, std::string& warningOut,
                           int64_t& deathTickA, int64_t& deathTickB);

    // Перестраивает скелет clicks под текущий порядок macro.inputs
    // (после правок и сортировки); снапшоты/траектория сохраняются.
    //.kind/.real у кликов при этом сбрасываются — после правок с окнами
    // рекомендуется перезапустить полный Deep-анализ.
    static void refreshClickSkeleton(const Macro& macro, SimResult& result);

private:
    LevelData m_level;
};

} // namespace fwc
