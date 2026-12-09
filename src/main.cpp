// FWC Frame Click Counter — точка входа.
//
// Здесь: реализация Core, снятие уровня в POD-структуру (LevelData),
// хуки PlayLayer/GJBaseGameLayer и инициализация ImGui-оверлея.

#include "Core.h"
#include "ui/Overlay.h"
#include "macro/WishlistParser.h"

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/Enums.hpp>
#include <Geode/utils/cocos.hpp>

#include <imgui-cocos.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// Core
// ---------------------------------------------------------------------------

namespace fwc {

Core& Core::get() {
    static Core inst;
    return inst;
}

Core::~Core() {
    if (m_deepThread.joinable()) m_deepThread.join();
}

double Core::resolvedTps() const {
    // приоритет: ручное поле; иначе TPS из заголовка макро; иначе 240
    if (manualTps >= 30.0 && manualTps <= 20000.0) return manualTps;
    if (macroLoaded && working.meta.tpsFromHeader) return working.meta.tps;
    return 240.0;
}

void Core::refreshList() {
    available = MacroManager::scanMacros();
    if (selectedFile >= (int)available.size()) selectedFile = -1;
    if (selectedFile < 0 && !available.empty()) selectedFile = 0;
}

bool Core::loadSelected(std::string& err) {
    err.clear();
    if (selectedFile < 0 || selectedFile >= (int)available.size()) {
        err = "файл не выбран";
        return false;
    }
    std::vector<std::string> w;
    Macro m;
    if (!MacroManager::loadFile(available[selectedFile].path, m, err, w))
        return false;

    // Флаг P1/P2 в Silicate-реплеях разных версий трактуется по-разному
    // (часть писателей ставит его на первого игрока, часть — на второго).
    // В одиночном уровне второго игрока нет, поэтому все клики — P1.
    if (levelCaptured && !level.twoPlayer) {
        size_t p2 = 0;
        for (const auto& in : m.inputs) {
            if (in.player == PlayerSlot::P2) ++p2;
        }
        if (p2 > 0) {
            for (auto& in : m.inputs) in.player = PlayerSlot::P1;
            w.push_back("макро: клики P2 переведены в P1 (одиночный уровень)");
        }
    }

    {
        std::lock_guard<std::mutex> g(mtx);
        original = std::move(m);
        working = original;
        macroLoaded = true;
        workingDirty = false;
        simValid = false;
        deepStale = false;
        sim = SimResult{};
        warnings = std::move(w);
        if (working.meta.tpsFromHeader) manualTps = working.meta.tps;
        mode = AnalyzeMode::Fast;
        cbf.resetLive();
    }
    buildHistogram(); // берёт mtx сам
    return true;
}

void Core::unload() {
    std::lock_guard<std::mutex> g(mtx);
    macroLoaded = false;
    working = Macro{};
    original = Macro{};
    simValid = false;
    deepStale = false;
    warnings.clear();
}

bool Core::exportEdited(std::string& outPath, std::string& err) {
    if (!macroLoaded) {
        err = "макро не загружено";
        return false;
    }
    if (!MacroManager::exportWorking(working, outPath, err))
        return false;
    workingDirty = false;
    return true;
}

// ------------------------------------------------------- запись кликов

void Core::startRecording() {
    {
        std::lock_guard<std::mutex> g(mtx);
        recorded.clear();
        recordLastTick = 0;
        std::memset(m_recState, 0, sizeof(m_recState));
    }
    recording = true;
    lastError.clear();
    log::info("FWC: запись кликов начата");
}

void Core::stopRecording() {
    recording = false;
    size_t count = 0;
    {
        std::lock_guard<std::mutex> g(mtx);
        count = recorded.size();
    }
    log::info("FWC: запись кликов остановлена ({} событий)", count);
}

void Core::recordButton(int playerIndex, int button, bool down, double levelTime) {
    if (!recording.load()) return;
    if (playerIndex < 0 || playerIndex > 1 || button < 1 || button > 3) return;

    Button btn = Button::Jump;
    switch (button) {
        case 1: btn = Button::Jump; break;
        case 2: btn = Button::Left; break;
        case 3: btn = Button::Right; break;
    }

    std::lock_guard<std::mutex> g(mtx);
    if (m_recState[playerIndex][button] == down) return;
    m_recState[playerIndex][button] = down;

    int64_t tick = (int64_t)std::llround(std::max(0.0, levelTime) * 240.0);
    if (!recorded.empty() && tick < recorded.back().tick) {
        tick = recorded.back().tick; // защита от скачков времени
    }
    recorded.push_back({
        tick,
        btn,
        down,
        playerIndex == 1 ? PlayerSlot::P2 : PlayerSlot::P1
    });
    recordLastTick = tick;
}

void Core::onGameButton(bool down, int button, bool isPlayer1, double levelTime) {
    recordButton(isPlayer1 ? 0 : 1, button, down, levelTime);
}

void Core::onPlayerButton(PlayerObject* player, int button, bool down) {
    if (!inLevel || !player) return;
    auto* pl = PlayLayer::get();
    if (!pl) return;
    const bool isP2 = (player == pl->m_player2);
    recordButton(isP2 ? 1 : 0, button, down, pl->m_gameState.m_levelTime);
}

bool Core::saveRecording(std::string& outPath, std::string& err) {
    err.clear();
    outPath.clear();

    std::vector<MacroInput> inputs;
    std::string name;
    {
        std::lock_guard<std::mutex> g(mtx);
        inputs = recorded;
        name = levelName;
    }
    if (inputs.empty()) {
        err = "запись пуста — включите запись, поиграйте и остановите её";
        return false;
    }

    Macro macro;
    macro.meta.formatName = "FWC запись (Wishlist json)";
    macro.meta.tps = 240.0;
    macro.meta.tpsFromHeader = true;
    macro.meta.levelName = name;
    macro.inputs = std::move(inputs);
    macro.sortInputs();

    // Имя файла — только безопасные ASCII-символы (кириллица в пути уже есть).
    std::string safe;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == ' ') safe.push_back((char)c);
    }
    if (safe.empty()) safe = "Level";

    auto dir = MacroManager::macrosDir();
    std::filesystem::path out = dir / (safe + "_rec.json");
    for (int i = 2; std::filesystem::exists(out) && i < 999; ++i) {
        out = dir / (safe + "_rec_" + std::to_string(i) + ".json");
    }

    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f) {
        err = "не удалось создать " + out.string();
        return false;
    }
    f << WishlistParser::serialize(macro);
    f.close();
    if (!f.good()) {
        err = "ошибка записи файла " + out.string();
        return false;
    }

    outPath = out.string();
    lastError.clear();

    // Сразу подхватываем сохранённый файл, чтобы можно было анализировать.
    refreshList();
    for (int i = 0; i < (int)available.size(); ++i) {
        if (available[i].path == out) {
            selectedFile = i;
            std::string loadErr;
            loadSelected(loadErr);
            break;
        }
    }

    log::info("FWC: запись сохранена в {}", outPath);
    return true;
}

// ------------------------------------------------------------------ анализ

void Core::buildHistogram() {
    std::vector<int64_t> ticks;
    std::lock_guard<std::mutex> g(mtx);
    if (!macroLoaded) return;

    bool useSimClicks = simValid && !deepStale && sim.clicks.size() == working.inputs.size() &&
                        mode != AnalyzeMode::Fast;
    if (useSimClicks) {
        // Medium/Deep: учитываем только «реальные» валидные нажатия
        for (const auto& c : sim.clicks)
            if (c.isDown && c.real && c.valid) ticks.push_back(c.tick);
    } else {
        for (const auto& in : working.inputs)
            if (in.isDown) ticks.push_back(in.tick);
    }
    std::sort(ticks.begin(), ticks.end());
    cbf.tpsActual = resolvedTps();
    cbf.monitorFps = std::max(20.0, std::min(1000.0, monitorFps));
    cbf.build(ticks, working.maxTick());
}

void Core::runAnalysis() {
    if (!macroLoaded) {
        lastError = "макро не загружено";
        return;
    }
    lastError.clear();

    switch (mode) {
        case AnalyzeMode::Fast:
            buildHistogram();
            break;

        case AnalyzeMode::Medium: {
            if (!levelCaptured) {
                lastError = "зайдите в уровень, чтобы снять данные уровня";
                return;
            }
            Simulator s;
            s.setLevel(level);
            {
                std::lock_guard<std::mutex> g(mtx);
                sim = s.run(working, resolvedTps(), SimMode::Medium, false);
                simValid = true;
                deepStale = false;
            }
            buildHistogram(); // берёт mtx сам
            break;
        }

        case AnalyzeMode::Deep:
            startDeepBackground();
            break;
    }
}

void Core::startDeepBackground() {
    if (analyzing) return;
    if (!levelCaptured) {
        lastError = "зайдите в уровень, чтобы снять данные уровня";
        return;
    }
    if (m_deepThread.joinable()) m_deepThread.join();

    analyzing = true;
    analyzeStatus = "Deep-анализ...";
    Macro macroCopy;
    LevelData levelCopy;
    double tps = resolvedTps();
    bool crossCheck240 = deepCrossCheck;
    {
        std::lock_guard<std::mutex> g(mtx);
        macroCopy = working;
        levelCopy = level;
    }

    m_deepThread = std::thread([this, macroCopy, levelCopy, tps, crossCheck240] {
        Simulator s;
        s.setLevel(levelCopy);
        SimResult result = s.run(macroCopy, tps, SimMode::Deep, crossCheck240);
        {
            std::lock_guard<std::mutex> g(mtx);
            sim = std::move(result);
            simValid = true;
            analyzeStatus.clear();
        }
        analyzing = false;
    });
}

bool Core::revalidateRange(int64_t fromTick, int64_t toTick, std::string& err) {
    err.clear();
    if (!simValid || sim.mode != SimMode::Deep || !levelCaptured) {
        err = "ре-симуляция требует завершённого Deep-анализа";
        return false;
    }
    Macro macroCopy;
    {
        std::lock_guard<std::mutex> g(mtx);
        macroCopy = working;
        // скелет кликов должен соответствовать текущему порядку working
        Simulator::refreshClickSkeleton(macroCopy, sim);
    }
    Simulator s;
    s.setLevel(level);
    std::lock_guard<std::mutex> g(mtx);
    bool ok = s.revalidate(working, sim, fromTick, toTick, err);
    // окна/типы кликов после правок устарели — нужен свежий полный Deep
    deepStale = true;
    return ok;
}

// ------------------------------------------------------------------ хуки

void Core::onEnterLevel(PlayLayer* pl) {
    LevelData ld = captureLevel(pl);
    std::lock_guard<std::mutex> g(mtx);
    level = std::move(ld);
    levelCaptured = true;
    platformerLevel = level.platformer;
    inLevel = true;
    lastGameTick = -1;
    cbf.resetLive();
    m_avgDt = 1.0 / 60.0;
    if (pl && pl->m_level) {
        levelName = std::string(pl->m_level->m_levelName);
    }
    if (!recording.load()) {
        // Новая сессия уровня: старые (несохранённые) записи не тащим дальше.
        recorded.clear();
        recordLastTick = 0;
        std::memset(m_recState, 0, sizeof(m_recState));
    }
}

void Core::onReset() {
    cbf.resetLive();
    lastGameTick = -1;
    if (recording.load()) {
        // Новая попытка — запись начинается с чистого листа.
        std::lock_guard<std::mutex> g(mtx);
        recorded.clear();
        recordLastTick = 0;
        std::memset(m_recState, 0, sizeof(m_recState));
    }
}

void Core::onDeath() {
    // пик попытки сохраняется; текущий кадр закрываем
    cbf.livePeak = std::max(cbf.livePeak, cbf.liveCBF);
}

void Core::onQuitLevel() {
    inLevel = false;
    levelCaptured = false;
    recording = false; // запись не продолжается вне уровня; данные остаются для сохранения
}

void Core::onFrame(float dt, GJBaseGameLayer* base) {
    // оценка FPS монитора по dt (EMA)
    if (dt > 1e-6f) {
        m_avgDt = m_avgDt * 0.9 + (double)dt * 0.1;
        monitorFps = 1.0 / m_avgDt;
    }

    auto pl = geode::cast::typeinfo_cast<PlayLayer*>(base);
    if (!pl) return; // не PlayLayer (редактор и т.п.)
    if (!macroLoaded) return;

    double tps = resolvedTps();
    int64_t tick = (int64_t)(base->m_gameState.m_levelTime * tps);

    // клики на этом тике (working отсортирован)
    int n = 0;
    {
        std::lock_guard<std::mutex> g(mtx);
        auto it = std::lower_bound(working.inputs.begin(), working.inputs.end(), tick,
            [](const MacroInput& a, int64_t t) { return a.tick < t; });
        for (; it != working.inputs.end() && it->tick == tick; ++it)
            if (it->isDown) ++n;
    }

    cbf.tpsActual = tps;
    cbf.monitorFps = std::max(20.0, std::min(1000.0, monitorFps));
    if (tick < lastGameTick) cbf.resetLive(); // рестарт попытки вне хука
    lastGameTick = tick;
    cbf.onGameTick(tick, n);
}

} // namespace fwc

// ---------------------------------------------------------------------------
// Снятие уровня (нужны биндинги — поэтому здесь, не в Core.h)
// ---------------------------------------------------------------------------

namespace fwc {

// Speed (игра: Normal=0, Slow=1, Fast=2, Faster=3, Fastest=4)
// -> physics::Speed (S05=0, S1=1, S2=2, S3=3, S4=4)
static int mapGameSpeed(int gameSpeed) {
    switch (gameSpeed) {
        case 0: return 1; // Normal -> 1x
        case 1: return 0; // Slow   -> 0.5x
        case 2: return 2;
        case 3: return 3;
        case 4: return 4;
    }
    return 1;
}

static bool classifyObject(GameObject* obj, LevelObject& out) {
    switch (obj->getType()) {
        case GameObjectType::Solid:
            out.kind = ObjKind::Solid;
            return true;
        case GameObjectType::Slope:
            out.kind = ObjKind::Slope;
            return true;
        case GameObjectType::Hazard:
        case GameObjectType::AnimatedHazard:
            out.kind = ObjKind::Hazard;
            return true;

        case GameObjectType::InverseGravityPortal: out.kind = ObjKind::PortalGravUp; return true;
        case GameObjectType::NormalGravityPortal:  out.kind = ObjKind::PortalGravDown; return true;
        case GameObjectType::RegularSizePortal:    out.kind = ObjKind::PortalSizeRegular; return true;
        case GameObjectType::MiniSizePortal:       out.kind = ObjKind::PortalSizeMini; return true;
        case GameObjectType::DualPortal:           out.kind = ObjKind::PortalDual; return true;
        case GameObjectType::SoloPortal:           out.kind = ObjKind::PortalSolo; return true;

        case GameObjectType::CubePortal:   out.kind = ObjKind::PortalMode; out.gamemode = 0; return true;
        case GameObjectType::ShipPortal:   out.kind = ObjKind::PortalMode; out.gamemode = 1; return true;
        case GameObjectType::BallPortal:   out.kind = ObjKind::PortalMode; out.gamemode = 2; return true;
        case GameObjectType::UfoPortal:    out.kind = ObjKind::PortalMode; out.gamemode = 3; return true;
        case GameObjectType::WavePortal:   out.kind = ObjKind::PortalMode; out.gamemode = 4; return true;
        case GameObjectType::RobotPortal:  out.kind = ObjKind::PortalMode; out.gamemode = 5; return true;
        case GameObjectType::SpiderPortal: out.kind = ObjKind::PortalMode; out.gamemode = 6; return true;
        case GameObjectType::SwingPortal:  out.kind = ObjKind::PortalMode; out.gamemode = 7; return true;

        case GameObjectType::YellowJumpPad: out.kind = ObjKind::PadYellow; return true;
        case GameObjectType::PinkJumpPad:   out.kind = ObjKind::PadPink;   return true;
        case GameObjectType::RedJumpPad:    out.kind = ObjKind::PadRed;    return true;
        case GameObjectType::GravityPad:    out.kind = ObjKind::PadBlue;   return true;

        case GameObjectType::YellowJumpRing: {
            // чёрный орб (id 1330 со времён 2.0) в enum не выделен
            out.kind = obj->m_objectID == 1330 ? ObjKind::OrbBlack : ObjKind::OrbYellow;
            return true;
        }
        case GameObjectType::PinkJumpRing:       out.kind = ObjKind::OrbPink;        return true;
        case GameObjectType::RedJumpRing:        out.kind = ObjKind::OrbRed;         return true;
        case GameObjectType::GravityRing:        out.kind = ObjKind::OrbBlue;        return true;
        case GameObjectType::GreenRing:          out.kind = ObjKind::OrbGreen;       return true;
        case GameObjectType::DashRing:           out.kind = ObjKind::OrbDash;        return true;
        case GameObjectType::GravityDashRing:    out.kind = ObjKind::OrbGravityDash; return true;
        case GameObjectType::SpiderOrb:          out.kind = ObjKind::OrbSpider;      return true;
        case GameObjectType::TeleportOrb:        out.kind = ObjKind::OrbSpider;      return true; // аппроксимация

        //蜘蛛-пад работает от hold, а не от клика — не влияет на CBF
        case GameObjectType::SpiderPad:
        case GameObjectType::Decoration:
        case GameObjectType::DropRing:
        case GameObjectType::GravityTogglePortal:
        case GameObjectType::TeleportPortal:
            return false;
        default:
            return false;
    }
}

LevelData captureLevel(PlayLayer* pl) {
    LevelData ld;

    if (auto* ls = pl->m_levelSettings) {
        ld.platformer = ls->m_platformerMode;
        ld.twoPlayer = ls->m_twoPlayerMode;
        ld.startGamemode = std::clamp(ls->m_startMode, 0, 7);
        ld.startSpeed = mapGameSpeed((int)ls->m_startSpeed);
        ld.startMini = ls->m_startMini;
    }

    if (pl->m_player1) {
        auto pos = pl->m_player1->getPosition();
        if (pos.x != 0.0f || pos.y != 0.0f) {
            ld.playerStartX = pos.x;
            ld.playerStartY = pos.y;
        }
    }

    size_t unrecognized = 0;
    for (auto* obj : geode::cocos::CCArrayExt<GameObject*>(pl->m_objects)) {
        if (!obj) continue;
        LevelObject lo;
        if (!classifyObject(obj, lo)) {
            ++unrecognized;
            continue;
        }
        auto pos = obj->getRealPosition();
        lo.x = pos.x;
        lo.y = pos.y;
        lo.halfW = std::max(1.0f, obj->m_width * 0.5f);
        lo.halfH = std::max(1.0f, obj->m_height * 0.5f);
        lo.rotationDeg = obj->getRotation();
        lo.objectID = obj->m_objectID;
        ld.objects.push_back(lo);
    }
    ld.unknownObjects = (int)unrecognized;
    return ld;
}

} // namespace fwc

// ---------------------------------------------------------------------------
// Хуки
// ---------------------------------------------------------------------------

class $modify(FWCPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        if (!PlayLayer::init(level, useReplay, dontCreateObjects))
            return false;
        fwc::Core::get().onEnterLevel(this);
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        fwc::Core::get().onReset();
    }

    void onQuit() {
        fwc::Overlay::close();
        PlayLayer::onQuit();
        fwc::Core::get().onQuitLevel();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        fwc::Core::get().onDeath();
    }
};

class $modify(FWCGJBaseGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        GJBaseGameLayer::update(dt);
        fwc::Core::get().onFrame(dt, this);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        fwc::Core::get().onGameButton(down, button, isPlayer1, m_gameState.m_levelTime);
    }
};

// Фолбэк-захват: некоторые боты (и xdBot/Silicate при воспроизведении) меняют
// состояние игрока напрямую, минуя handleButton. Ловим фактическое нажатие.
class $modify(FWCPlayerObject, PlayerObject) {
    bool pushButton(PlayerButton button) {
        const bool result = PlayerObject::pushButton(button);
        fwc::Core::get().onPlayerButton(this, (int)button, true);
        return result;
    }

    bool releaseButton(PlayerButton button) {
        const bool result = PlayerObject::releaseButton(button);
        fwc::Core::get().onPlayerButton(this, (int)button, false);
        return result;
    }
};

// ---------------------------------------------------------------------------
// Меню паузы: кнопка «CBF» (как у игровых настроек) открывает оверлей.
// ---------------------------------------------------------------------------

class $modify(FWCPauseLayer, PauseLayer) {
    CCNode* makeAnalyzerIcon() {
        auto* bg = CCScale9Sprite::create("GJ_button_02.png");
        bg->setContentSize({ 34.0f, 34.0f });

        auto* label = CCLabelBMFont::create("CBF", "bigFont.fnt");
        label->setScale(0.38f);
        label->setPosition({ 17.0f, 17.0f });
        bg->addChild(label, 1);
        return bg;
    }

    void onOpenAnalyzer(CCObject*) {
        fwc::Overlay::open();
    }

    void customSetup() {
        PauseLayer::customSetup();

        Ref<PauseLayer> selfRef = this;
        Loader::get()->queueInMainThread([selfRef]() {
            auto* self = static_cast<FWCPauseLayer*>(selfRef.data());
            if (!self || !self->getParent()) return;
            if (self->getChildByID("fwc-analyzer-button"_spr)) return;

            auto* btn = CCMenuItemSpriteExtra::create(
                self->makeAnalyzerIcon(),
                self,
                menu_selector(FWCPauseLayer::onOpenAnalyzer)
            );
            btn->setID("fwc-analyzer-button"_spr);

            if (auto* leftMenu = self->getChildByID("left-button-menu")) {
                leftMenu->addChild(btn);
                leftMenu->updateLayout();
                return;
            }
            if (auto* rightMenu = self->getChildByID("right-button-menu")) {
                rightMenu->addChild(btn);
                rightMenu->updateLayout();
                return;
            }

            auto winSize = CCDirector::sharedDirector()->getWinSize();
            auto* menu = CCMenu::create();
            menu->setPosition({ 0.0f, 0.0f });
            btn->setPosition({ 34.0f, winSize.height - 96.0f });
            menu->addChild(btn);
            self->addChild(menu, 50);
        });
    }

    void onResume(CCObject* sender) {
        fwc::Overlay::close();
        PauseLayer::onResume(sender);
    }

    void onRestart(CCObject* sender) {
        fwc::Overlay::close();
        PauseLayer::onRestart(sender);
    }

    void onQuit(CCObject* sender) {
        fwc::Overlay::close();
        PauseLayer::onQuit(sender);
    }
};

// ---------------------------------------------------------------------------
$on_mod(Loaded) {
    fwc::Core::get().refreshList();

    auto& imgui = ImGuiCocos::get();
    imgui.draw([] {
        fwc::Overlay::draw();
    });

    // Если ImGui уже инициализирован другим модом, setup() не вызовет колбэк —
    // применяем стиль/шрифт напрямую. Иначе регистрируем колбэк инициализации.
    if (imgui.isInitialized()) {
        fwc::Overlay::setup();
    } else {
        imgui.setup([] {
            fwc::Overlay::setup();
        });
    }

    // Оверлей скрыт до нажатия «CBF» в меню паузы.
    fwc::Overlay::close();

    log::info("FWC Frame Click Counter загружен");
}
