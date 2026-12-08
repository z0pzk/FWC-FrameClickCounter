#include "ClickEditor.h"
#include "../sim/CBFAnalyzer.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace fwc {

using Key = std::pair<int, int>; // (player, button)

static Key keyOf(const MacroInput& in) {
    return { (int)in.player, (int)in.button };
}

// После пересортировки ищем новый индекс события по содержимому
// (player, button, tick, isDown). При дублях возвращается первый подходящий.
static size_t findEvent(const Macro& m, const MacroInput& ev) {
    for (size_t i = 0; i < m.inputs.size(); ++i) {
        const MacroInput& in = m.inputs[i];
        if (in.tick == ev.tick && in.button == ev.button &&
            in.isDown == ev.isDown && in.player == ev.player)
            return i;
    }
    return SIZE_MAX;
}

bool ClickEditor::shift(Macro& m, int64_t fromTick, int64_t toTick, int64_t deltaTicks, EditReport& rep) {
    rep = EditReport{};
    if (deltaTicks == 0) {
        rep.message = "сдвиг равен 0";
        return true;
    }
    std::vector<MacroInput> edited;
    for (auto& in : m.inputs) {
        if (in.tick >= fromTick && in.tick <= toTick) {
            int64_t nt = std::max<int64_t>(0, in.tick + deltaTicks);
            if (nt != in.tick) {
                in.tick = nt;
                edited.push_back(in);
            }
        }
    }
    if (edited.empty()) {
        rep.message = "на участке нет событий";
        return true;
    }
    m.sortInputs();
    for (const auto& ev : edited) {
        size_t ni = findEvent(m, ev);
        if (ni != SIZE_MAX) rep.newIndices.push_back(ni);
    }
    rep.movedCount = (int)edited.size();
    rep.message = "сдвинуто событий: " + std::to_string(rep.movedCount);
    return true;
}

bool ClickEditor::shiftMs(Macro& m, int64_t fromTick, int64_t toTick, double deltaMs,
                          double tps, EditReport& rep)
{
    rep = EditReport{};
    // snap к сетке тиков реального TPS
    int64_t d = (int64_t)std::llround(deltaMs / 1000.0 * tps);
    if (d == 0) {
        rep.message = "слишком малый сдвиг для сетки TPS (" + std::to_string(tps) + ")";
        return true;
    }
    rep.message = "snap: " + std::to_string(d) + " тик(ов) при TPS " + std::to_string(tps);
    EditReport sub;
    bool ok = shift(m, fromTick, toTick, d, sub);
    rep.movedCount = sub.movedCount;
    rep.newIndices = std::move(sub.newIndices);
    rep.message += "; " + sub.message;
    return ok;
}

bool ClickEditor::spreadPeaks(Macro& m, const SimResult& sim, double tps, double monitorFps,
                              int windowTicks, int peakThreshold, EditReport& rep)
{
    rep = EditReport{};
    if (sim.mode != SimMode::Deep || sim.clicks.size() != m.inputs.size()) {
        rep.message = "нужен актуальный Deep-анализ (правки после него делают окна кликов устаревшими)";
        return false;
    }
    windowTicks = std::max(1, windowTicks);
    peakThreshold = std::max(2, peakThreshold);

    // гистограмма пиков по текущему макро
    std::vector<int64_t> ticks;
    ticks.reserve(m.inputs.size());
    for (const auto& in : m.inputs) if (in.isDown) ticks.push_back(in.tick);
    std::sort(ticks.begin(), ticks.end());
    CBFAnalyzer cbf;
    cbf.tpsActual = tps;
    cbf.monitorFps = monitorFps;
    cbf.build(ticks, m.maxTick());

    // занятые тики по каналам (все события, не только down)
    std::map<Key, std::set<int64_t>> busy;
    for (const auto& in : m.inputs) busy[keyOf(in)].insert(in.tick);

    // пары down -> up (индексы)
    std::map<Key, std::map<int64_t, size_t>> openDown;
    std::map<size_t, size_t> upIndexOf;
    for (size_t i = 0; i < m.inputs.size(); ++i) {
        const MacroInput& in = m.inputs[i];
        if (in.isDown) {
            openDown[keyOf(in)][in.tick] = i;
        } else {
            auto& od = openDown[keyOf(in)];
            auto it = od.upper_bound(in.tick);
            if (it != od.begin()) {
                --it;
                upIndexOf[it->second] = i;
                od.erase(it);
            }
        }
    }

    // снимки перемещённых down-событий (для поиска новых индексов после сортировки)
    std::vector<MacroInput> editedDowns;

    for (const auto& frame : cbf.frames) {
        if (frame.clicks < peakThreshold) continue;
        for (size_t i = 0; i < sim.clicks.size() && i < m.inputs.size(); ++i) {
            const ClickInfo& c = sim.clicks[i];
            if (!c.isDown || !c.valid || c.kind != ClickKind::Window) continue;
            if (c.tick < frame.firstTick || c.tick > frame.lastTick) continue;

            MacroInput& in = m.inputs[i];
            auto upIt = upIndexOf.find(i);
            int64_t upTick = upIt != upIndexOf.end() ? m.inputs[upIt->second].tick
                                                     : std::numeric_limits<int64_t>::max();

            // целевой тик: внутри орб-окна (если известно) и ±windowTicks
            int64_t lo = in.tick - windowTicks;
            int64_t hi = in.tick + windowTicks;
            if (c.windowStart >= 0) lo = std::max(lo, c.windowStart);
            if (c.windowEnd >= 0) hi = std::min(hi, c.windowEnd);
            if (lo > hi) continue;

            auto& bs = busy[keyOf(in)];
            int64_t best = -1;
            int64_t bestDist = std::numeric_limits<int64_t>::max();
            for (int64_t t = lo; t <= hi; ++t) {
                if (bs.count(t)) continue;
                int64_t d = std::abs(t - in.tick);
                if (d > 0 && d < bestDist) {
                    bestDist = d;
                    best = t;
                }
            }
            if (best < 0) continue;
            // down должен остаться строго до up
            if (upTick <= best) continue;

            int64_t delta = best - in.tick;
            bs.erase(in.tick);
            in.tick = best;
            bs.insert(best);
            editedDowns.push_back(in);
            if (upIt != upIndexOf.end()) {
                size_t ui = upIt->second;
                int64_t nut = std::max<int64_t>(0, m.inputs[ui].tick + delta);
                bs.erase(m.inputs[ui].tick);
                m.inputs[ui].tick = nut;
                bs.insert(nut);
            }
            ++rep.movedCount;
        }
    }

    if (rep.movedCount == 0) {
        rep.message = "переносимых Window-кликов в пиках не найдено";
        return true;
    }
    m.sortInputs();
    for (const auto& ev : editedDowns) {
        size_t ni = findEvent(m, ev);
        if (ni != SIZE_MAX) rep.newIndices.push_back(ni);
    }
    rep.message = "размазано Window-кликов: " + std::to_string(rep.movedCount);
    return true;
}

} // namespace fwc
