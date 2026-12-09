#include "Overlay.h"
#include "../Core.h"
#include "../editor/ClickEditor.h"
#include "../macro/MacroManager.h"

#include <imgui-cocos.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace fwc {

namespace {

// Уникальные метки для виджетов с одинаковым текстом.
int s_idCounter = 0;
std::string id(const char* base) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "##%s%d", base, ++s_idCounter);
    return std::string(base) + buf;
}

void textWarn(const char* fmt, ...) { /* не используется */ }

// Гистограмма -> ~N бакетов для ImGui::PlotHistogram
void fillBuckets(const std::vector<FrameCBF>& frames, std::vector<float>& out, int maxCBF) {
    out.clear();
    if (frames.empty()) return;
    const size_t buckets = 160;
    out.assign(buckets, 0.0f);
    size_t span = std::max<size_t>(1, frames.size() / buckets);
    for (size_t i = 0; i < buckets; ++i) {
        size_t lo = i * frames.size() / buckets;
        size_t hi = std::min(frames.size(), lo + span);
        int peak = 0;
        for (size_t j = lo; j < hi; ++j) peak = std::max(peak, frames[j].clicks);
        out[i] = maxCBF > 0 ? (float)peak / (float)maxCBF : 0.0f;
        if (out[i] > 1.0f) out[i] = 1.0f;
    }
}

} // namespace

void Overlay::draw() {
    auto& core = Core::get();
    s_idCounter = 0;

    // Мобильные экраны (android64): окно не больше дисплея,
    // с ограничением при изменении размера.
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float maxW = std::max(200.0f, disp.x * 0.95f);
    const float maxH = std::max(160.0f, disp.y * 0.95f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(280.0f, maxW), std::min(180.0f, maxH)), ImVec2(maxW, maxH));
    ImGui::SetNextWindowSize(ImVec2(std::min(560.0f, maxW), std::min(680.0f, maxH)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("FWC — Click Analyzer", &core.showOverlay)) {
        ImGui::End();
        return;
    }

    // ------------------------------------------------------------------ статус
    if (!core.inLevel) {
        ImGui::TextDisabled("не в уровне — зайдите в уровень для live-CBF и снятия данных");
    } else {
        ImGui::Text("уровень снят: %s", core.platformerLevel ? "платформер" : "классика");
    }
    if (core.platformerLevel) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.7f, 0.2f, 1.0f));
        ImGui::TextWrapped("платформер: Fast/Medium — неточная оценка, точность только в Deep");
        ImGui::PopStyleColor();
    }

    // ------------------------------------------------------------------ макро
    ImGui::SeparatorText("Макро (папка <saveDir>/macros)");
    {
        if (ImGui::Button("Обновить список")) core.refreshList();
        ImGui::SameLine();
        if (ImGui::Button("Загрузить выбранный")) {
            std::string err;
            if (!core.loadSelected(err)) core.lastError = err;
        }
        ImGui::BeginChild(id("files").c_str(), ImVec2(0, 84), ImGuiChildFlags_Borders);
        if (core.available.empty()) ImGui::TextDisabled("  .json/.gbot/.mhr файлов не найдено");
        for (int i = 0; i < (int)core.available.size(); ++i) {
            bool sel = (i == core.selectedFile);
            if (ImGui::Selectable(core.available[i].name.c_str(), &sel)) core.selectedFile = i;
        }
        ImGui::EndChild();

        if (core.macroLoaded) {
            ImGui::Text("%s | тик: %lld | нажатий: %zu | TPS записи: %.1f%s",
                        core.working.meta.formatName.c_str(),
                        (long long)core.working.maxTick(),
                        core.working.countClicks(),
                        core.working.meta.tps,
                        core.working.meta.tpsFromHeader ? " (из заголовка)" : " (ручное поле)");
            if (core.workingDirty) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "есть несохранённые правки");
        } else {
            ImGui::TextDisabled("макро не загружено");
        }
        for (const auto& w : core.warnings) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.7f, 0.2f, 1.0f));
            ImGui::TextWrapped("%s", w.c_str());
            ImGui::PopStyleColor();
        }
    }

    // ------------------------------------------------------------------ TPS
    ImGui::SeparatorText("TPS");
    ImGui::SetNextItemWidth(160);
    ImGui::InputDouble("TPS (ручное поле)", &core.manualTps, 1.0, 10.0, "%.1f");
    ImGui::SameLine();
    ImGui::Text("используется: %.1f | FPS монитора ~%.0f", core.resolvedTps(), core.monitorFps);

    // ------------------------------------------------------------------ режимы
    ImGui::SeparatorText("Режим анализа");
    int mode = (int)core.mode;
    ImGui::RadioButton("Fast", &mode, 0); ImGui::SameLine();
    ImGui::RadioButton("Medium", &mode, 1); ImGui::SameLine();
    ImGui::RadioButton("Deep", &mode, 2);
    core.mode = (AnalyzeMode)mode;
    switch (core.mode) {
        case AnalyzeMode::Fast:
            ImGui::TextDisabled("CBF напрямую из макро, мгновенно, realtime");
            break;
        case AnalyzeMode::Medium:
            ImGui::TextDisabled("симуляция без коллизий: отсев пустых нажатий, 2P, realtime");
            break;
        case AnalyzeMode::Deep:
            ImGui::TextDisabled("коллизии, hold-пары, орб-окна, ре-симуляция, минимизация CBF (по кнопке)");
            break;
    }

    if (core.mode == AnalyzeMode::Deep) ImGui::Checkbox("кросс-проверка TPS (240 vs заявленный)", &core.deepCrossCheck);

    if (ImGui::Button(core.mode == AnalyzeMode::Deep ? "Запустить Deep-анализ" : "Анализировать")) {
        core.runAnalysis();
    }
    if (core.analyzing) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", core.analyzeStatus.c_str());
    }
    if (!core.lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
        ImGui::TextWrapped("ошибка: %s", core.lastError.c_str());
        ImGui::PopStyleColor();
    }
    if (core.simValid && !core.sim.warning.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.2f, 1.0f));
        ImGui::TextWrapped("внимание: %s", core.sim.warning.c_str());
        ImGui::PopStyleColor();
    }
    if (core.simValid && core.sim.deathTick >= 0) {
        ImGui::TextWrapped("симуляция: смерть на тике %lld из %lld",
                           (long long)core.sim.deathTick, (long long)core.sim.maxTick);
    }
    if (core.simValid && core.level.unknownObjects > 0) {
        ImGui::TextDisabled("в уровне есть неопознанные объекты (%d) — точность Deep снижена",
                            (int)core.level.unknownObjects);
    }

    // ------------------------------------------------------------------ CBF
    ImGui::SeparatorText("CBF (клики на кадр)");
    if (core.inLevel && core.macroLoaded) {
        ImGui::Text("сейчас: %d | пик попытки: %d", core.cbf.liveCBF, core.cbf.livePeak);
        if (!core.cbf.liveHistory.empty()) {
            std::vector<float> live(core.cbf.liveHistory.begin(), core.cbf.liveHistory.end());
            int peak = std::max(1, core.cbf.livePeak);
            for (auto& v : live) v = std::min(1.0f, (float)v / (float)peak);
            ImGui::PlotHistogram("##live", live.data(), (int)live.size(), 0, nullptr, 0.0f, 1.0f, ImVec2(0, 60));
        }
    }
    if (core.cbf.maxCBF > 0 || !core.cbf.frames.empty()) {
        ImGui::Text("гистограмма: max %d, средний %.2f (по кадрам с кликами)", core.cbf.maxCBF, core.cbf.avgCBF);
        static std::vector<float> buckets;
        fillBuckets(core.cbf.frames, buckets, core.cbf.maxCBF);
        ImGui::PlotHistogram("##hist", buckets.data(), (int)buckets.size(), 0, nullptr, 0.0f, 1.0f, ImVec2(0, 100));
    }

    // ------------------------------------------------------------------ редактор
    if (core.macroLoaded) {
        ImGui::SeparatorText("Редактор кликов (правки в рабочей копии)");
        static int selected = -1;
        static int rangeFrom = 0, rangeTo = 0;
        static int rangeDeltaTicks = 1;
        static int shiftMsAmt = 10;
        static int spreadWindowMs = 50;
        static int spreadThreshold = 3;

        if (selected >= (int)core.working.inputs.size()) selected = core.working.inputs.empty() ? -1 : (int)core.working.inputs.size() - 1;

        ImGui::BeginChild(id("clicks").c_str(), ImVec2(0, 180), ImGuiChildFlags_Borders);
        {
            const auto& ins = core.working.inputs;
            int lo = 0, hi = (int)ins.size();
            if (hi > 400) {
                // окно просмотра вокруг выделенного
                lo = std::max(0, selected - 200);
                hi = std::min(hi, lo + 400);
            }
            for (int i = lo; i < hi; ++i) {
                const auto& in = ins[i];
                char label[128];
                std::snprintf(label, sizeof(label), "#%d  t=%lld  p%d  %s  %s",
                              i, (long long)in.tick,
                              in.player == PlayerSlot::P2 ? 2 : 1,
                              buttonName(in.button),
                              in.isDown ? "down" : "up");
                bool sel = (i == selected);
                if (ImGui::Selectable(label, &sel)) {
                    selected = i;
                    rangeFrom = rangeTo = in.tick;
                }
            }
        }
        ImGui::EndChild();

        if (selected >= 0 && selected < (int)core.working.inputs.size()) {
            const auto& in = core.working.inputs[selected];
            ImGui::Text("выбран #%d: тик %lld, %s, %s", selected, (long long)in.tick,
                        buttonName(in.button), in.isDown ? "нажатие" : "отпускание");
            if (core.simValid && !core.deepStale && core.sim.mode == SimMode::Deep &&
                selected < (int)core.sim.clicks.size()) {
                const auto& c = core.sim.clicks[selected];
                ImGui::TextDisabled("%s%s", c.kind == ClickKind::Window ? "Window (toggle-орб)" : "Fixed",
                                    c.real ? "" : " | не меняет траекторию");
            }

            auto doEdit = [&](bool ms, double amount) {
                EditReport rep;
                MacroInput before = core.working.inputs[selected];
                bool ok;
                if (ms) ok = ClickEditor::shiftMs(core.working, before.tick, before.tick, amount, core.resolvedTps(), rep);
                else    ok = ClickEditor::shift(core.working, before.tick, before.tick, (int64_t)amount, rep);
                if (ok) {
                    core.workingDirty = true;
                    core.deepStale = true;
                    if (!rep.newIndices.empty()) selected = (int)rep.newIndices.front();
                    std::string err;
                    if (core.simValid && core.sim.mode == SimMode::Deep)
                        core.revalidateRange(before.tick, before.tick, err);
                    if (core.mode == AnalyzeMode::Fast) core.buildHistogram();
                    core.lastError = rep.message;
                }
            };

            if (ImGui::Button("-1 тик")) doEdit(false, -1);
            ImGui::SameLine();
            if (ImGui::Button("+1 тик")) doEdit(false, +1);
            ImGui::SetNextItemWidth(90);
            ImGui::InputInt("мс", &shiftMsAmt);
            ImGui::SameLine();
            if (ImGui::Button("-мс")) doEdit(true, -(double)shiftMsAmt);
            ImGui::SameLine();
            if (ImGui::Button("+мс")) doEdit(true, +(double)shiftMsAmt);
        }

        ImGui::Separator();
        ImGui::SetNextItemWidth(110);
        ImGui::InputInt("участок от (тик)", &rangeFrom);
        ImGui::SetNextItemWidth(110);
        ImGui::InputInt("до", &rangeTo);
        ImGui::SetNextItemWidth(110);
        ImGui::InputInt("сдвиг, тиков", &rangeDeltaTicks);
        if (ImGui::Button("Сдвинуть участок")) {
            EditReport rep;
            if (ClickEditor::shift(core.working, rangeFrom, rangeTo, rangeDeltaTicks, rep)) {
                core.workingDirty = true;
                core.deepStale = true;
                core.lastError = rep.message;
                if (core.mode == AnalyzeMode::Fast) core.buildHistogram();
            }
        }

        ImGui::SetNextItemWidth(110);
        ImGui::InputInt("размазка: окно ±мс", &spreadWindowMs);
        ImGui::SetNextItemWidth(110);
        ImGui::InputInt("порог CBF", &spreadThreshold);
        if (ImGui::Button("Авто-размазка пиков (Window-клики)")) {
            EditReport rep;
            int winTicks = std::max(1, (int)std::llround(spreadWindowMs / 1000.0 * core.resolvedTps()));
            if (ClickEditor::spreadPeaks(core.working, core.sim, core.resolvedTps(), core.monitorFps,
                                         winTicks, spreadThreshold, rep)) {
                core.workingDirty = true;
                core.deepStale = true;
                core.lastError = rep.message;
                if (core.mode == AnalyzeMode::Fast) core.buildHistogram();
            }
        }
        if (core.deepStale && core.simValid) {
            ImGui::TextDisabled("окна кликов устарели после правок — перезапустите Deep для актуальной размазки");
        }

        if (ImGui::Button("Экспорт (*_edited в папку macros)")) {
            std::string outPath, err;
            if (core.exportEdited(outPath, err)) core.lastError.clear();
            else core.lastError = err;
        }
    }

    ImGui::End();
}

} // namespace fwc