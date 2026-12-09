#pragma once
// Ядро мода: состояние макро/анализа, связка хуков, оверлея и симулятора.
//
// Core — синглтон; методы объявлены здесь, реализованы в main.cpp
// (там же хуки и снятие уровня, которым нужны заголовки биндингов).

#include "macro/MacroInput.h"
#include "macro/MacroManager.h"
#include "sim/Simulator.h"
#include "sim/CBFAnalyzer.h"

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class GJBaseGameLayer;
class PlayLayer;
class PlayerObject;

namespace fwc {

LevelData captureLevel(PlayLayer* pl);

enum class AnalyzeMode : int { Fast = 0, Medium = 1, Deep = 2 };

class Core {
public:
    static Core& get();

    // --- макро ---
    std::vector<MacroManager::MacroFile> available;
    int selectedFile = -1;
    Macro original;  // загруженный исходник (не меняется)
    Macro working;   // рабочая копия для правок
    bool macroLoaded = false;
    bool workingDirty = false;

    void refreshList();
    bool loadSelected(std::string& err);
    void unload();
    bool exportEdited(std::string& outPath, std::string& err);

    // --- запись кликов (обычных и от бота) ---
    std::atomic<bool> recording{false};
    std::vector<MacroInput> recorded;
    std::string levelName;
    int64_t recordLastTick = 0;

    void startRecording();
    void stopRecording();
    bool saveRecording(std::string& outPath, std::string& err);

    // Точки захвата ввода: handleButton (основной вход) и
    // PlayerObject::pushButton/releaseButton (фолбэк для инъекций ботов).
    void onGameButton(bool down, int button, bool isPlayer1, double levelTime);
    void onPlayerButton(PlayerObject* player, int button, bool down);

    // --- воспроизведение макро в игре (как у бота / FB Counter) ---
    std::atomic<bool> playback{false};
    size_t playCursor = 0;
    double playBaseTime = -1.0;       // levelTime первого кадра проигрывания
    Macro playMacro;                  // снимок working на момент старта
    std::vector<float> playWindowFrames; // кадров до следующего клика для каждого события
    bool autoPlayOnLoad = false;      // авто-проигрыш после загрузки/записи

    void startPlayback();             // сброс уровня с начала + запуск
    void stopPlayback();
    void onPreUpdate(GJBaseGameLayer* base);      // инъекция ввода до шага физики
    void advancePlayback(GJBaseGameLayer* base);  // вызывается из update-хука

    // --- окна кликов (целые кадры монитора, округление вниз) ---
    // windowCounts[N] — число кликов, у которых до следующего клика ровно N
    // отрисованных кадров; индекс 12 — «12 и больше».
    // Фиксированный размер: оверлей читает его из другого потока, поэтому
    // вектор пересоздавать нельзя.
    std::array<int, 13> windowCounts{};

    // Клики текущего макро для рисования кружков «на лету» (без проигрывания):
    // тик, порог окна и игрок. Заполняется в buildHistogram().
    struct ClickMarkerInfo {
        int64_t tick = 0;
        int bucket = 0;      // 0..12, где 12 = «12+»
        int player = 0;      // 0 = P1, 1 = P2
    };
    std::vector<ClickMarkerInfo> markers;
    bool showClickMarkers = true; // рисовать кружки при обычной игре
    int windowTotal = 0;
    double windowAvg = 0.0;
    int windowMinBucket = 0;
    int windowMaxBucket = 0;
    std::string windowComment;        // подробный автокомментарий (оверлей)
    std::string windowHeadline;       // короткая строка для HUD в уровне

    // --- настройки ---
    AnalyzeMode mode = AnalyzeMode::Fast;
    double manualTps = 240.0;     // ручное поле TPS
    double monitorFps = 60.0;     // оценка FPS по dt
    bool deepCrossCheck = true;   // Deep: кросс-проверка 240 TPS

    double resolvedTps() const;   // manualTps > TPS из заголовка макро > 240

    // --- уровень ---
    LevelData level;              // снимок уровня (POD, безопасен для фонового потока)
    bool levelCaptured = false;
    bool platformerLevel = false;

    // --- анализ ---
    CBFAnalyzer cbf;
    SimResult sim;
    bool simValid = false;
    bool deepStale = false; // после правок: kind/окна кликов устарели
    std::atomic<bool> analyzing{false};
    std::string analyzeStatus;
    std::string lastError;
    std::vector<std::string> warnings;
    std::mutex mtx; // охраняет sim / working во время фонового Deep

    void runAnalysis(); // Fast — мгновенно; Medium — синхронно; Deep — фоном
    void buildHistogram();
    bool revalidateRange(int64_t fromTick, int64_t toTick, std::string& err);

    // --- хуки ---
    void onEnterLevel(PlayLayer* pl);
    void onReset();
    void onDeath();
    void onQuitLevel();
    void onFrame(float dt, GJBaseGameLayer* base);

    bool inLevel = false;
    int64_t lastGameTick = -1;

private:
    Core() = default;
    ~Core();
    void startDeepBackground();
    void recordButton(int playerIndex, int button, bool down, double levelTime);

    std::thread m_deepThread;
    double m_avgDt = 1.0 / 60.0;
    // Последнее записанное состояние по (игрок, кнопка); 1..3 = jump/left/right.
    bool m_recState[2][4] = {};
};

} // namespace fwc
