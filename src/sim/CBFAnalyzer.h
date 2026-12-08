#pragma once
// CBF-анализатор: сколько кликов приходится на один отрисованный кадр.
//
// Перевод тик -> кадр: frame = floor(tick / TPS_actual * monitorFPS).
// Маппинг точный и монотонный, дробная часть (tick * fps / tps) «накапливается»
// сама — дрейфа между кадрами нет, что эквивалентно явному аккумулятору
// дробного остатка (аккумулятор нужен был бы при округлениях на каждом шаге).

#include <cstdint>
#include <vector>

namespace fwc {

// Одна строка гистограммы: клики, попавшие в один отрисованный кадр.
struct FrameCBF {
    int64_t firstTick = 0; // первый тик окна кадра (включительно)
    int64_t lastTick = 0;
    int clicks = 0;
};

class CBFAnalyzer {
public:
    double tpsActual = 240.0; // TPS, на котором записан/симулируется макро
    double monitorFps = 60.0; // FPS монитора (оценка по dt)

    // Полная гистограмма по отсортированному списку тиков нажатий.
    void build(const std::vector<int64_t>& sortedClickTicks, int64_t maxTick);

    std::vector<FrameCBF> frames;
    int maxCBF = 0;
    double avgCBF = 0.0; // средний CBF по кадрам, где есть клики

    // realtime-режим: ядро вызывает onGameTick на каждый физический тик игры
    void resetLive();
    void onGameTick(int64_t tick, int clicksThisTick);

    int liveCBF = 0;              // клики в текущем (незакрытом) кадре
    int livePeak = 0;             // пик за попытку
    int64_t liveFrame = -1;
    std::vector<int> liveHistory; // история закрытых кадров
};

} // namespace fwc
