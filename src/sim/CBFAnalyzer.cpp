#include "CBFAnalyzer.h"
#include <algorithm>
#include <cmath>

namespace fwc {

static int64_t frameOfTick(int64_t tick, double tps, double fps) {
    if (tps <= 0.0 || fps <= 0.0) return 0;
    double v = (double)tick / tps * fps;
    if (v < 0.0) return 0;
    return (int64_t)std::floor(v);
}

void CBFAnalyzer::build(const std::vector<int64_t>& sortedClickTicks, int64_t maxTick) {
    frames.clear();
    maxCBF = 0;
    avgCBF = 0.0;
    if (sortedClickTicks.empty()) return;

    int64_t lastTick = std::max<int64_t>(maxTick, sortedClickTicks.back());
    int64_t lastFrame = frameOfTick(lastTick, tpsActual, monitorFps);
    frames.assign((size_t)lastFrame + 1, FrameCBF{});

    // окно кадра k: тики [ceil(k*tps/fps) .. ceil((k+1)*tps/fps) - 1]
    for (int64_t k = 0; k <= lastFrame; ++k) {
        auto& f = frames[(size_t)k];
        f.firstTick = (int64_t)std::ceil((double)k * tpsActual / monitorFps);
        f.lastTick = (int64_t)std::ceil((double)(k + 1) * tpsActual / monitorFps) - 1;
        if (f.lastTick < f.firstTick) f.lastTick = f.firstTick;
    }

    for (int64_t t : sortedClickTicks) {
        size_t fr = (size_t)frameOfTick(t, tpsActual, monitorFps);
        if (fr >= frames.size()) fr = frames.size() - 1;
        frames[fr].clicks++;
        maxCBF = std::max(maxCBF, frames[fr].clicks);
    }

    int64_t framesWithClicks = 0;
    int64_t totalClicks = 0;
    for (const auto& f : frames) {
        if (f.clicks > 0) {
            ++framesWithClicks;
            totalClicks += f.clicks;
        }
    }
    avgCBF = framesWithClicks ? (double)totalClicks / (double)framesWithClicks : 0.0;
}

void CBFAnalyzer::resetLive() {
    liveCBF = 0;
    livePeak = 0;
    liveFrame = -1;
    liveHistory.clear();
}

void CBFAnalyzer::onGameTick(int64_t tick, int clicksThisTick) {
    int64_t fr = frameOfTick(tick, tpsActual, monitorFps);
    if (liveFrame < 0) {
        liveFrame = fr;
    } else if (fr != liveFrame) {
        // кадр закрылся — отправляем его CBF в историю
        liveHistory.push_back(liveCBF);
        if (liveHistory.size() > 300) liveHistory.erase(liveHistory.begin());
        livePeak = std::max(livePeak, liveCBF);
        liveCBF = 0;
        liveFrame = fr;
    }
    liveCBF += std::max(0, clicksThisTick);
    livePeak = std::max(livePeak, liveCBF);
}

} // namespace fwc
