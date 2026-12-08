#pragma once
// Ядро мода: состояние макро/анализа, связка хуков, оверлея и симулятора.
//
// Core — синглтон; методы объявлены здесь, реализованы в main.cpp
// (там же хуки и снятие уровня, которым нужны заголовки биндингов).

#include "macro/MacroInput.h"
#include "macro/MacroManager.h"
#include "sim/Simulator.h"
#include "sim/CBFAnalyzer.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class GJBaseGameLayer;
class PlayLayer;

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

    // --- настройки ---
    AnalyzeMode mode = AnalyzeMode::Fast;
    double manualTps = 240.0;     // ручное поле TPS
    double monitorFps = 60.0;     // оценка FPS по dt
    bool deepCrossCheck = true;   // Deep: кросс-проверка 240 TPS
    bool showOverlay = true;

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

    std::thread m_deepThread;
    double m_avgDt = 1.0 / 60.0;
};

} // namespace fwc
