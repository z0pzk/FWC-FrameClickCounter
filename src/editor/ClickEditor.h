#pragma once
// Редактор кликов: сдвиги со snap-сеткой реального TPS и авто-размазка пиков.
//
// Все правки происходят над рабочей копией макро (Core::working);
// исходный файл не трогается — экспорт отдельной кнопкой.

#include "../macro/MacroInput.h"
#include "../sim/Simulator.h"
#include <cstdint>
#include <string>
#include <vector>

namespace fwc {

struct EditReport {
    int movedCount = 0;
    std::vector<size_t> newIndices; // новые индексы перемещённых down-событий
    std::string message;
};

class ClickEditor {
public:
    // Сдвиг всех событий участка [fromTick..toTick] на deltaTicks (со знаком).
    // Макро пересортировывается; тики не уходят ниже 0.
    static bool shift(Macro& m, int64_t fromTick, int64_t toTick, int64_t deltaTicks, EditReport& rep);

    // Сдвиг участка в мс, приводимый к сетке тиков реального TPS (snap).
    static bool shiftMs(Macro& m, int64_t fromTick, int64_t toTick, double deltaMs,
                        double tps, EditReport& rep);

    // Авто-размазка пиковых кадров: Window-клики (toggle-орбы) пересаживаются
    // на свободные тики внутри своего орб-окна (±windowTicks). Fixed-клики
    // не трогаются. Требует свежего Deep-результата.
    static bool spreadPeaks(Macro& m, const SimResult& sim, double tps, double monitorFps,
                            int windowTicks, int peakThreshold, EditReport& rep);
};

} // namespace fwc
