#include "Overlay.h"
#include "../Core.h"
#include "../editor/ClickEditor.h"
#include "../macro/MacroManager.h"

#include <Geode/Geode.hpp>
#include <Geode/utils/file.hpp>
#include <imgui-cocos.hpp>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace geode::prelude;

namespace fwc {

namespace {

// ---------------------------------------------------------------------------
// Состояние и оформление
// ---------------------------------------------------------------------------

bool s_open = false;
bool s_centerNext = false;
bool s_fontFallback = false;

ImFont* s_bodyFont = nullptr;
ImFont* s_titleFont = nullptr;
float s_appliedScale = 1.0f;

// Палитра: тёмная панель с бирюзовым акцентом (в тон кнопке в паузе).
const ImVec4 kAccent = ImVec4(0.33f, 0.79f, 0.98f, 1.00f);
const ImVec4 kOk = ImVec4(0.38f, 0.87f, 0.55f, 1.00f);
const ImVec4 kWarn = ImVec4(0.98f, 0.76f, 0.32f, 1.00f);
const ImVec4 kDanger = ImVec4(0.97f, 0.42f, 0.42f, 1.00f);
const ImVec4 kMuted = ImVec4(0.55f, 0.61f, 0.70f, 1.00f);

ImVec4 cbfTone(int cbf) {
    if (cbf >= 4) return kDanger;
    if (cbf >= 2) return kWarn;
    return kOk;
}

// Цвет порога окна клика (0 — максимально точно, 12+ — широкое окно).
// Та же палитра, что и у кружков в уровне.
ImVec4 windowTone(int bucket) {
    switch (bucket) {
        case 0:  return ImVec4(1.00f, 0.34f, 0.54f, 1.00f);
        case 1:  return ImVec4(1.00f, 0.46f, 0.36f, 1.00f);
        case 2:  return ImVec4(1.00f, 0.78f, 0.28f, 1.00f);
        case 3:  return ImVec4(0.93f, 0.96f, 0.41f, 1.00f);
        case 4:  return ImVec4(0.46f, 0.96f, 0.52f, 1.00f);
        case 5:  return ImVec4(0.36f, 0.95f, 0.81f, 1.00f);
        case 6:  return ImVec4(0.38f, 0.89f, 1.00f, 1.00f);
        case 7:  return ImVec4(0.44f, 0.65f, 1.00f, 1.00f);
        case 8:  return ImVec4(0.78f, 0.60f, 1.00f, 1.00f);
        case 9:  return ImVec4(0.83f, 0.59f, 1.00f, 1.00f);
        case 10: return ImVec4(0.89f, 0.57f, 1.00f, 1.00f);
        case 11: return ImVec4(0.94f, 0.94f, 0.94f, 1.00f);
        default: return ImVec4(0.78f, 0.86f, 0.94f, 1.00f); // 12+
    }
}

// Уникальные метки для виджетов с одинаковым текстом.
int s_idCounter = 0;
std::string id(const char* base) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "##%s%d", base, ++s_idCounter);
    return std::string(base) + buf;
}

void sectionHeader(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    ImGui::SeparatorText(label);
    ImGui::PopStyleColor();
}

void mutedWrapped(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextWrappedV(fmt, args);
    ImGui::PopStyleColor();
    va_end(args);
}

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

// ---------------------------------------------------------------------------
// Шрифт с кириллицей
// ---------------------------------------------------------------------------

ImVector<ImWchar> buildGlyphRanges() {
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesCyrillic());

    // Кириллица + типографика и символы, которые встречаются в интерфейсе.
    static const ImWchar extra[] = {
        0x2010, 0x203A, // дефисы, тире, кавычки, многоточие
        0x2116, 0x2117, // №, знак охраны
        0x2190, 0x2199, // стрелки
        0x2200, 0x22FF, // математика
        0x2500, 0x25FF, // рамки и геометрические фигуры
        0
    };
    builder.AddRanges(extra);

    ImVector<ImWchar> out;
    builder.BuildRanges(&out);
    return out;
}

ImFont* addFontFromMemory(std::vector<uint8_t>& bytes, float size, const ImWchar* ranges) {
    if (bytes.empty()) return nullptr;

    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = false;
    cfg.RasterizerMultiply = 1.05f;
    // Буфер живёт в статической переменной: шрифт может перестраиваться.
    cfg.FontDataOwnedByAtlas = false;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
        bytes.data(), (int)bytes.size(), size, &cfg, ranges);
}

std::vector<std::filesystem::path> fontCandidates() {
    std::vector<std::filesystem::path> candidates;

    if (auto* mod = Mod::get()) {
        candidates.push_back(mod->getResourcesDir() / "Roboto-Regular.ttf");
    }

#if defined(GEODE_IS_WINDOWS)
    candidates.emplace_back("C:/Windows/Fonts/segoeui.ttf");
    candidates.emplace_back("C:/Windows/Fonts/arial.ttf");
    candidates.emplace_back("C:/Windows/Fonts/calibri.ttf");
#elif defined(GEODE_IS_ANDROID)
    candidates.emplace_back("/system/fonts/Roboto-Regular.ttf");
    candidates.emplace_back("/system/fonts/NotoSans-Regular.ttf");
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    candidates.emplace_back("/System/Library/Fonts/Supplemental/Arial.ttf");
    candidates.emplace_back("/System/Library/Fonts/Helvetica.ttc");
#endif

    return candidates;
}

void setupStyle() {
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();

    style.WindowPadding = ImVec2(16, 14);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(9, 7);
    style.ItemInnerSpacing = ImVec2(6, 6);
    style.WindowRounding = 12.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.TabRounding = 6.0f;
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.ScrollbarSize = 12.0f;
    style.GrabMinSize = 12.0f;
    style.SeparatorTextBorderSize = 1.0f;
    style.SeparatorTextPadding = ImVec2(12, 6);
    style.FontSizeBase = 18.0f;
    style.FontScaleMain = 1.0f;
    style.FontScaleDpi = 1.0f;
    s_appliedScale = 1.0f;

    style.Colors[ImGuiCol_Text] = ImVec4(0.91f, 0.93f, 0.96f, 1.00f);
    style.Colors[ImGuiCol_TextDisabled] = kMuted;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.067f, 0.086f, 0.97f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.075f, 0.090f, 0.115f, 0.85f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.060f, 0.075f, 0.100f, 0.98f);
    style.Colors[ImGuiCol_Border] = ImVec4(0.20f, 0.25f, 0.32f, 0.80f);
    style.Colors[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.12f, 0.16f, 1.00f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.14f, 0.17f, 0.22f, 1.00f);
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.16f, 0.20f, 0.26f, 1.00f);
    style.Colors[ImGuiCol_TitleBg] = ImVec4(0.045f, 0.055f, 0.075f, 1.00f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.060f, 0.090f, 0.125f, 1.00f);
    style.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.045f, 0.055f, 0.075f, 1.00f);
    style.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.060f, 0.075f, 0.100f, 1.00f);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.040f, 0.050f, 0.070f, 0.60f);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.24f, 0.30f, 0.38f, 1.00f);
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.32f, 0.40f, 0.50f, 1.00f);
    style.Colors[ImGuiCol_ScrollbarGrabActive] = kAccent;
    style.Colors[ImGuiCol_CheckMark] = kAccent;
    style.Colors[ImGuiCol_SliderGrab] = kAccent;
    style.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.50f, 0.87f, 1.00f, 1.00f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.12f, 0.35f, 0.46f, 0.85f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.18f, 0.50f, 0.64f, 1.00f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.10f, 0.62f, 0.80f, 1.00f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.18f, 0.45f, 0.58f, 0.55f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.58f, 0.72f, 0.65f);
    style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.24f, 0.66f, 0.82f, 0.75f);
    style.Colors[ImGuiCol_Separator] = ImVec4(0.20f, 0.25f, 0.32f, 0.75f);
    style.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.30f, 0.55f, 0.68f, 0.80f);
    style.Colors[ImGuiCol_SeparatorActive] = kAccent;
    style.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.30f, 0.70f, 0.90f, 0.25f);
    style.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.35f, 0.75f, 0.95f, 0.60f);
    style.Colors[ImGuiCol_ResizeGripActive] = kAccent;
    style.Colors[ImGuiCol_Tab] = ImVec4(0.10f, 0.14f, 0.19f, 1.00f);
    style.Colors[ImGuiCol_TabHovered] = ImVec4(0.18f, 0.42f, 0.55f, 1.00f);
    style.Colors[ImGuiCol_TabSelected] = ImVec4(0.12f, 0.35f, 0.46f, 1.00f);
    style.Colors[ImGuiCol_PlotHistogram] = kAccent;
    style.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.55f, 0.90f, 1.00f, 1.00f);
    style.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.08f, 0.11f, 0.15f, 1.00f);
    style.Colors[ImGuiCol_TableBorderStrong] = ImVec4(0.20f, 0.25f, 0.32f, 0.80f);
    style.Colors[ImGuiCol_TableBorderLight] = ImVec4(0.16f, 0.20f, 0.26f, 0.60f);
    style.Colors[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
    style.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.20f, 0.55f, 0.75f, 0.45f);
}

void setupFonts() {
    auto& io = ImGui::GetIO();

    static ImVector<ImWchar> ranges;
    if (ranges.empty()) ranges = buildGlyphRanges();

    // Байты шрифта должны жить всё время работы ImGui (FontDataOwnedByAtlas = false).
    static std::vector<uint8_t> fontBytes;

    s_bodyFont = nullptr;
    s_titleFont = nullptr;
    s_fontFallback = false;

    std::filesystem::path loadedFrom;
    for (const auto& candidate : fontCandidates()) {
        auto data = geode::utils::file::readBinary(candidate);
        if (!data) continue;

        fontBytes = std::move(data.unwrap());
        s_bodyFont = addFontFromMemory(fontBytes, 18.0f, ranges.Data);
        if (s_bodyFont) {
            s_titleFont = addFontFromMemory(fontBytes, 27.0f, ranges.Data);
            loadedFrom = candidate;
            break;
        }
        fontBytes.clear();
    }

    if (!s_bodyFont) {
        s_bodyFont = io.Fonts->AddFontDefault();
        s_fontFallback = true;
    }
    if (!s_titleFont) s_titleFont = s_bodyFont;

    io.FontDefault = s_bodyFont;

    if (s_fontFallback) {
        log::warn("FWC: шрифт с кириллицей не найден — используется ImGui default");
    } else {
        log::info("FWC: UI font: {}", loadedFrom.filename().string());
    }
}

} // namespace

void Overlay::setup() {
    setupStyle();
    setupFonts();
}

void Overlay::open() {
    s_open = true;
    s_centerNext = true;

    auto& imgui = ImGuiCocos::get();
    if (imgui.isInitialized()) {
        imgui.setInputMode(ImGuiCocos::InputMode::Blocking);
        imgui.setVisible(true);
    }
}

void Overlay::close() {
    s_open = false;

    auto& imgui = ImGuiCocos::get();
    if (imgui.isInitialized()) {
        imgui.setVisible(false);
        imgui.setInputMode(ImGuiCocos::InputMode::Default);
    }
}

bool Overlay::isOpen() {
    return s_open;
}

void Overlay::draw() {
    if (!s_open) return;

    auto& core = Core::get();
    s_idCounter = 0;

    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    if (disp.x <= 1.0f || disp.y <= 1.0f) return;

    // Мягкий DPI-скейл: на 1080p всё как задумано, на 720p/4K не разваливается.
    const float uiScale = std::clamp(disp.y / 1080.0f, 0.80f, 2.0f);
    if (std::fabs(uiScale - s_appliedScale) > 0.01f) {
        ImGui::GetStyle().ScaleAllSizes(uiScale / s_appliedScale);
        ImGui::GetStyle().FontScaleMain = uiScale;
        s_appliedScale = uiScale;
    }

    // Мобильные экраны: окно не больше дисплея, с ограничением при изменении размера.
    const float maxW = std::max(260.0f, disp.x * 0.95f);
    const float maxH = std::max(220.0f, disp.y * 0.95f);
    const float scale = s_appliedScale;
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(std::min(340.0f * scale, maxW), std::min(240.0f * scale, maxH)),
        ImVec2(maxW, maxH));

    if (s_centerNext) {
        ImGui::SetNextWindowPos(ImVec2(disp.x * 0.5f, disp.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(
            ImVec2(std::min(620.0f * scale, maxW), std::min(820.0f * scale, maxH)), ImGuiCond_Always);
        s_centerNext = false;
    } else {
        ImGui::SetNextWindowSize(
            ImVec2(std::min(620.0f * scale, maxW), std::min(820.0f * scale, maxH)), ImGuiCond_FirstUseEver);
    }

    bool open = true;
    if (!ImGui::Begin("FWC — Click Analyzer", &open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        if (!open) Overlay::close();
        return;
    }

    // ------------------------------------------------------------------ шапка
    if (s_titleFont) ImGui::PushFont(s_titleFont, 27.0f);
    ImGui::TextColored(kAccent, "FWC");
    ImGui::SameLine(0.0f, 9.0f);
    ImGui::TextUnformatted("Click Analyzer");
    if (s_titleFont) ImGui::PopFont();
    ImGui::SameLine(0.0f, 12.0f);
    ImGui::TextDisabled("v1.2");

    ImGui::TextDisabled("клики между отрисованными кадрами • анализ макро");

    ImGui::Spacing();
    ImGui::TextColored(core.inLevel ? kOk : kMuted, core.inLevel ? "LIVE" : "НЕТ УРОВНЯ");
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextDisabled("TPS %.1f", core.resolvedTps());
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextDisabled("FPS ~%.0f", core.monitorFps);
    if (core.cbf.maxCBF > 0) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(cbfTone(core.cbf.maxCBF), "CBF max %d", core.cbf.maxCBF);
    }
    if (core.recording.load()) {
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::TextColored(kDanger, "● REC");
    }

    // ------------------------------------------------------------------ карточки CBF
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.075f, 0.090f, 0.115f, 0.90f));
    ImGui::BeginChild("##fwc-stats", ImVec2(0, 96.0f * scale), ImGuiChildFlags_Borders);
    if (ImGui::BeginTable("##fwc-stat-table", 4, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
        auto stat = [&](const char* label, const char* value, const ImVec4& color) {
            ImGui::TableNextColumn();
            if (s_titleFont) ImGui::PushFont(s_titleFont, 29.0f);
            ImGui::TextColored(color, "%s", value);
            if (s_titleFont) ImGui::PopFont();
            ImGui::TextDisabled("%s", label);
        };

        char nowBuf[24], peakBuf[24], maxBuf[24], avgBuf[24];
        std::snprintf(nowBuf, sizeof(nowBuf), "%d", core.cbf.liveCBF);
        std::snprintf(peakBuf, sizeof(peakBuf), "%d", core.cbf.livePeak);
        std::snprintf(maxBuf, sizeof(maxBuf), "%d", core.cbf.maxCBF);
        std::snprintf(avgBuf, sizeof(avgBuf), "%.2f", core.cbf.avgCBF);

        stat("сейчас", nowBuf, cbfTone(core.cbf.liveCBF));
        stat("пик попытки", peakBuf, cbfTone(core.cbf.livePeak));
        stat("макс. в макро", maxBuf, cbfTone(core.cbf.maxCBF));
        stat("средний", avgBuf, kAccent);
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (!core.inLevel) {
        mutedWrapped("Зайдите в уровень и откройте это меню из паузы (кнопка CBF), чтобы снять объекты уровня для live-CBF и Deep-анализа.");
    } else {
        ImGui::Text("уровень снят: %s", core.platformerLevel ? "платформер" : "классика");
    }
    if (core.platformerLevel) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextWrapped("Платформер: Fast/Medium — неточная оценка, точность только в Deep.");
        ImGui::PopStyleColor();
    }

    // ------------------------------------------------------------------ макро
    sectionHeader("Макро");
    if (ImGui::Button("Обновить список")) core.refreshList();
    ImGui::SameLine();
    if (ImGui::Button("Загрузить выбранный")) {
        std::string err;
        if (!core.loadSelected(err)) core.lastError = err;
    }
    ImGui::SameLine();
    if (ImGui::Button("Открыть папку")) {
        geode::utils::file::openFolder(MacroManager::macrosDir());
    }

    mutedWrapped("Папка: %s", MacroManager::macrosDir().string().c_str());

    ImGui::BeginChild(id("files").c_str(), ImVec2(0, 104.0f * scale), ImGuiChildFlags_Borders);
    if (core.available.empty()) ImGui::TextDisabled("  .slc / .json / .gbot / .mhr файлов не найдено");
    for (int i = 0; i < (int)core.available.size(); ++i) {
        bool sel = (i == core.selectedFile);
        std::string label = core.available[i].name;
        if (!core.available[i].source.empty()) label += "  [" + core.available[i].source + "]";
        if (ImGui::Selectable(label.c_str(), &sel)) core.selectedFile = i;
        ImGui::SameLine();
        ImGui::TextDisabled(".%s", core.available[i].ext.c_str());
    }
    ImGui::EndChild();

    if (core.macroLoaded) {
        ImGui::TextColored(kAccent, "%s", core.working.meta.formatName.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("| тик: %lld | нажатий: %zu | TPS записи: %.1f%s",
                            (long long)core.working.maxTick(),
                            core.working.countClicks(),
                            core.working.meta.tps,
                            core.working.meta.tpsFromHeader ? " (из заголовка)" : " (ручное поле)");
        if (core.workingDirty) ImGui::TextColored(kWarn, "есть несохранённые правки");
    } else {
        ImGui::TextDisabled("макро не загружено");
    }
    for (const auto& w : core.warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextWrapped("%s", w.c_str());
        ImGui::PopStyleColor();
    }

    // ------------------------------------------------------------------ проигрывание
    sectionHeader("Проигрывание макро");
    if (!core.macroLoaded) {
        ImGui::TextDisabled("Сначала загрузите макро — затем его можно проиграть в уровне.");
    } else if (!core.inLevel) {
        ImGui::TextDisabled("Проигрывание доступно только внутри уровня.");
    } else {
        if (core.playback.load()) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.20f, 0.20f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.26f, 0.26f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.82f, 0.30f, 0.30f, 1.00f));
            if (ImGui::Button("■ Остановить проигрывание")) core.stopPlayback();
            ImGui::PopStyleColor(3);
            ImGui::SameLine();
            ImGui::TextColored(kAccent, "играет: %zu / %zu",
                               core.playCursor, core.playMacro.inputs.size());
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.55f, 0.70f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.84f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, kAccent);
            if (ImGui::Button("▶ Проиграть с начала", ImVec2(240.0f * scale, 32.0f * scale))) {
                // Сброс уровня делаем в следующем тике главного потока,
                // а не внутри отрисовки ImGui.
                Overlay::close();
                Loader::get()->queueInMainThread([] {
                    Core::get().startPlayback();
                });
            }
            ImGui::PopStyleColor(3);
        }
        ImGui::Checkbox("авто-проигрыш после загрузки/записи", &core.autoPlayOnLoad);
        mutedWrapped("Уровень сбрасывается на начало — нажмите «Продолжить», и макро пойдёт с нуля. "
                     "В точках кликов появляются кружки с числом: это сколько кадров до следующего "
                     "клика (всегда округляется вниз). Цвет кружка — порог окна: 0 — самый точный "
                     "клик, 12+ — широкое окно.");
    }

    // ------------------------------------------------------------------ запись
    sectionHeader("Запись макроса");
    if (!core.inLevel) {
        ImGui::TextDisabled("Запись доступна в уровне: зайдите в уровень, поставьте паузу и откройте CBF.");
    } else {
        static std::string s_saveMessage;

        if (!core.recording.load()) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.18f, 0.18f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.24f, 0.24f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.82f, 0.28f, 0.28f, 1.00f));
            if (ImGui::Button("● Начать запись кликов")) {
                core.startRecording();
                s_saveMessage.clear();
            }
            ImGui::PopStyleColor(3);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.64f, 0.20f, 0.20f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.00f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.90f, 0.30f, 0.30f, 1.00f));
            if (ImGui::Button("■ Остановить запись")) core.stopRecording();
            ImGui::PopStyleColor(3);
            ImGui::SameLine();
            ImGui::TextColored(kDanger, "REC  событий: %zu  тик: %lld",
                               core.recorded.size(), (long long)core.recordLastTick);
        }

        if (!core.recorded.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Сохранить запись")) {
                std::string outPath, err;
                if (core.saveRecording(outPath, err)) {
                    s_saveMessage = "Сохранено: " + outPath;
                } else {
                    s_saveMessage = "Ошибка записи: " + err;
                }
            }
            if (!core.levelName.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("уровень: %s", core.levelName.c_str());
            }
        }

        mutedWrapped("Пишутся все клики, проходящие через игру: обычные, от бота и из реплея "
                     "(handleButton + pushButton). Запись идёт и при закрытом оверлее; при "
                     "рестарте попытки она очищается и начинается заново. Сохранение — "
                     "в свою папку macros в формате Wishlist JSON.");
        if (!s_saveMessage.empty()) {
            ImGui::TextColored(kOk, "%s", s_saveMessage.c_str());
        }
    }

    // ------------------------------------------------------------------ TPS
    sectionHeader("TPS");
    ImGui::SetNextItemWidth(170.0f * scale);
    ImGui::InputDouble("TPS записи", &core.manualTps, 1.0, 10.0, "%.1f");
    ImGui::SameLine();
    if (ImGui::SmallButton("240")) core.manualTps = 240.0;
    ImGui::SameLine();
    ImGui::TextDisabled("используется: %.1f | FPS монитора ~%.0f", core.resolvedTps(), core.monitorFps);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Приоритет: ручное поле -> TPS из заголовка макро -> 240.\n"
                          "Сетка тиков симуляции всегда 1/TPS.");
    }

    // ------------------------------------------------------------------ режимы
    sectionHeader("Режим анализа");
    int mode = (int)core.mode;
    ImGui::RadioButton("Fast", &mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Medium", &mode, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Deep", &mode, 2);
    core.mode = (AnalyzeMode)mode;

    switch (core.mode) {
        case AnalyzeMode::Fast:
            ImGui::TextDisabled("CBF напрямую из макро, мгновенно, realtime.");
            break;
        case AnalyzeMode::Medium:
            ImGui::TextDisabled("Симуляция без коллизий: отсев пустых нажатий, 2P, realtime.");
            break;
        case AnalyzeMode::Deep:
            ImGui::TextDisabled("Коллизии, hold-пары, орб-окна, ре-симуляция, минимизация CBF.");
            break;
    }

    if (core.mode == AnalyzeMode::Deep) {
        ImGui::Checkbox("кросс-проверка TPS (240 vs заявленный)", &core.deepCrossCheck);
    }

    const bool deep = core.mode == AnalyzeMode::Deep;
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.55f, 0.70f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.84f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kAccent);
    if (ImGui::Button(deep ? "Запустить Deep-анализ" : "Анализировать", ImVec2(-1.0f, 34.0f * scale))) {
        core.runAnalysis();
    }
    ImGui::PopStyleColor(3);

    if (core.analyzing) {
        ImGui::TextColored(kAccent, "%s", core.analyzeStatus.c_str());
    }
    if (!core.lastError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kDanger);
        ImGui::TextWrapped("Ошибка: %s", core.lastError.c_str());
        ImGui::PopStyleColor();
    }
    if (core.simValid && !core.sim.warning.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextWrapped("Внимание: %s", core.sim.warning.c_str());
        ImGui::PopStyleColor();
    }
    if (core.simValid && core.sim.deathTick >= 0) {
        ImGui::TextWrapped("Симуляция: смерть на тике %lld из %lld",
                           (long long)core.sim.deathTick, (long long)core.sim.maxTick);
    }
    if (core.simValid && core.level.unknownObjects > 0) {
        ImGui::TextDisabled("В уровне есть неопознанные объекты (%d) — точность Deep снижена.",
                            (int)core.level.unknownObjects);
    }

    // ------------------------------------------------------------------ CBF-графики
    sectionHeader("CBF (клики на кадр)");
    if (core.inLevel && core.macroLoaded) {
        const int denom = std::max(1, std::max(core.cbf.livePeak, core.cbf.maxCBF));
        const float frac = std::clamp((float)core.cbf.liveCBF / (float)denom, 0.0f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, cbfTone(core.cbf.liveCBF));
        ImGui::ProgressBar(frac, ImVec2(-1.0f, 6.0f * scale), "");
        ImGui::PopStyleColor();

        if (!core.cbf.liveHistory.empty()) {
            std::vector<float> live(core.cbf.liveHistory.begin(), core.cbf.liveHistory.end());
            int peak = std::max(1, core.cbf.livePeak);
            for (auto& v : live) v = std::min(1.0f, (float)v / (float)peak);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, kAccent);
            ImGui::PlotHistogram("##live", live.data(), (int)live.size(), 0, nullptr,
                                 0.0f, 1.0f, ImVec2(0, 62.0f * scale));
            ImGui::PopStyleColor();
            ImGui::TextDisabled("live: %d в текущем кадре | пик попытки: %d",
                                core.cbf.liveCBF, core.cbf.livePeak);
        } else {
            ImGui::TextDisabled("live-история появится после нескольких кадров игры");
        }
    } else {
        ImGui::TextDisabled("live-CBF: зайдите в уровень и загрузите макро");
    }

    if (core.cbf.maxCBF > 0 || !core.cbf.frames.empty()) {
        ImGui::Text("Гистограмма: max %d, средний %.2f (по кадрам с кликами)",
                    core.cbf.maxCBF, core.cbf.avgCBF);
        static std::vector<float> buckets;
        fillBuckets(core.cbf.frames, buckets, core.cbf.maxCBF);
        if (!buckets.empty()) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, kAccent);
            ImGui::PlotHistogram("##hist", buckets.data(), (int)buckets.size(), 0, nullptr,
                                 0.0f, 1.0f, ImVec2(0, 96.0f * scale));
            ImGui::PopStyleColor();
        }
    }

    // ------------------------------------------------------- окна кликов
    sectionHeader("Окна кликов (целые кадры)");
    ImGui::Checkbox("показывать кружки кликов в уровне", &core.showClickMarkers);
    if (core.windowTotal == 0) {
        ImGui::TextDisabled("Нет кликов: загрузите макро и запустите анализ.");
    } else {
        // Баннер-комментарий (как в FB/NaN counter): сверху крупный
        // короткий заголовок, ниже — подробности с перцентилями.
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.09f, 0.11f, 0.14f, 0.92f));
        ImGui::BeginChild("##win-comment", ImVec2(0, 108.0f * scale),
                          ImGuiChildFlags_Borders);
        if (s_titleFont) ImGui::PushFont(s_titleFont, 22.0f);
        ImGui::TextColored(kAccent, "%s",
                           core.windowHeadline.empty() ? core.windowComment.c_str()
                                                       : core.windowHeadline.c_str());
        if (s_titleFont) ImGui::PopFont();
        ImGui::TextWrapped("%s", core.windowComment.c_str());
        ImGui::TextDisabled("Число = кадров до следующего клика при FPS ~%.0f (округление вниз).",
                            core.monitorFps);
        ImGui::EndChild();
        ImGui::PopStyleColor();

        // Цветной список порогов сверху вниз: 12, 11, ... 0.
        if (ImGui::BeginTable("##win-table", 2,
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
            for (int b = 12; b >= 0; --b) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const ImVec4 col = windowTone(b);
                char label[16];
                if (b >= 12) std::snprintf(label, sizeof(label), "12+:");
                else std::snprintf(label, sizeof(label), "%2d:", b);
                if (s_titleFont) ImGui::PushFont(s_titleFont, 24.0f);
                ImGui::TextColored(col, "%s", label);
                ImGui::TableNextColumn();
                ImGui::TextColored(ImVec4(0.95f, 0.96f, 0.98f, 1.00f), "%d", core.windowCounts[b]);
                if (s_titleFont) ImGui::PopFont();
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("кликов: %d • среднее окно %.2f • мин %d / макс %d кадр(ов)",
                            core.windowTotal, core.windowAvg,
                            core.windowMinBucket, core.windowMaxBucket);
        if (core.monitorFps > 1.0) {
            ImGui::TextDisabled("1 кадр ~ %.2f мс при ~%.0f FPS", 1000.0 / core.monitorFps, core.monitorFps);
        }
    }

    // ------------------------------------------------------------------ редактор
    if (core.macroLoaded) {
        sectionHeader("Редактор кликов (правки в рабочей копии)");
        static int selected = -1;
        static int rangeFrom = 0, rangeTo = 0;
        static int rangeDeltaTicks = 1;
        static int shiftMsAmt = 10;
        static int spreadWindowMs = 50;
        static int spreadThreshold = 3;

        if (selected >= (int)core.working.inputs.size()) {
            selected = core.working.inputs.empty() ? -1 : (int)core.working.inputs.size() - 1;
        }

        ImGui::BeginChild(id("clicks").c_str(), ImVec2(0, 170.0f * scale), ImGuiChildFlags_Borders);
        {
            const auto& ins = core.working.inputs;
            int lo = 0, hi = (int)ins.size();
            if (hi > 400) {
                lo = std::max(0, selected - 200);
                hi = std::min(hi, lo + 400);
            }
            for (int i = lo; i < hi; ++i) {
                const auto& in = ins[i];
                char label[160];
                std::snprintf(label, sizeof(label), "#%d  t=%lld  p%d  %s  %s",
                              i, (long long)in.tick,
                              in.player == PlayerSlot::P2 ? 2 : 1,
                              buttonName(in.button),
                              in.isDown ? "down" : "up");
                bool sel = (i == selected);
                if (ImGui::Selectable(label, &sel)) {
                    selected = i;
                    rangeFrom = rangeTo = (int)in.tick;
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
                    if (core.simValid && core.sim.mode == SimMode::Deep) {
                        core.revalidateRange(before.tick, before.tick, err);
                    }
                    if (core.mode == AnalyzeMode::Fast) core.buildHistogram();
                    core.lastError = rep.message;
                }
            };

            if (ImGui::Button("-1 тик")) doEdit(false, -1);
            ImGui::SameLine();
            if (ImGui::Button("+1 тик")) doEdit(false, +1);
            ImGui::SetNextItemWidth(90.0f * scale);
            ImGui::InputInt("мс", &shiftMsAmt);
            ImGui::SameLine();
            if (ImGui::Button("-мс")) doEdit(true, -(double)shiftMsAmt);
            ImGui::SameLine();
            if (ImGui::Button("+мс")) doEdit(true, +(double)shiftMsAmt);
        }

        ImGui::Separator();
        ImGui::SetNextItemWidth(120.0f * scale);
        ImGui::InputInt("участок от (тик)", &rangeFrom);
        ImGui::SetNextItemWidth(120.0f * scale);
        ImGui::InputInt("до", &rangeTo);
        ImGui::SetNextItemWidth(120.0f * scale);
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

        ImGui::SetNextItemWidth(120.0f * scale);
        ImGui::InputInt("размазка: окно ±мс", &spreadWindowMs);
        ImGui::SetNextItemWidth(120.0f * scale);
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
            ImGui::TextDisabled("Окна кликов устарели после правок — перезапустите Deep для актуальной размазки.");
        }

        if (ImGui::Button("Экспорт (*_edited в папку macros)")) {
            std::string outPath, err;
            if (core.exportEdited(outPath, err)) {
                core.lastError.clear();
                log::info("FWC: экспортировано в {}", outPath);
            } else {
                core.lastError = err;
            }
        }
    }

    // ------------------------------------------------------------------ подвал
    ImGui::Spacing();
    ImGui::Separator();
    if (s_fontFallback) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextWrapped("Шрифт с кириллицей не найден: русский текст может отображаться как ???. "
                           "Проверьте resources/Roboto-Regular.ttf в моде.");
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Закрыть", ImVec2(-1.0f, 0.0f))) {
        Overlay::close();
    }
    ImGui::TextDisabled("FWC • v1.2 • кнопка «CBF» в меню паузы");

    ImGui::End();
    if (!open) Overlay::close();
}

} // namespace fwc
