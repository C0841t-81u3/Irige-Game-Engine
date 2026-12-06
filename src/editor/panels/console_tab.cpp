#include "editor/panels/asset_console_panel.hpp"

#include <imgui.h>

#include "editor/theme.hpp"

namespace irige::editor {

void AssetConsolePanel::draw_output_console_tab(EditorContext& ctx) {
    if (!ctx.console) {
        return;
    }
    auto& console = *ctx.console;

    if (ImGui::Button("Clear")) {
        console.clear();
        last_console_seq_ = console.sequence();
    }
    ImGui::SameLine();
    ImGui::Checkbox("INFO", &show_info_);
    ImGui::SameLine();
    ImGui::Checkbox("WARN", &show_warn_);
    ImGui::SameLine();
    ImGui::Checkbox("ERROR", &show_error_);
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &console_auto_scroll_);
    ImGui::Separator();

    ImGui::BeginChild("##ConsoleScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const std::size_t total = console.count();
    for (std::size_t i = 0; i < total; ++i) {
        const LogEntry& e = console.at(i);
        if ((e.level == IRIGE_LOG_INFO && !show_info_) ||
            (e.level == IRIGE_LOG_WARN && !show_warn_) ||
            (e.level == IRIGE_LOG_ERROR && !show_error_)) {
            continue;
        }

        const char* tag = (e.level == IRIGE_LOG_ERROR) ? "ERROR"
                        : (e.level == IRIGE_LOG_WARN)  ? "WARN "
                                                       : "INFO ";
        const ImVec4 col = (e.level == IRIGE_LOG_ERROR) ? theme::kErrorRed
                         : (e.level == IRIGE_LOG_WARN)  ? theme::kWarnAmber
                                                        : theme::kAccentBlueHover;

        ImGui::TextColored(col, "[%6.2fs %s]", e.timestamp_sec, tag);
        ImGui::SameLine();
        ImGui::TextUnformatted(e.message);
    }

    const std::uint64_t seq = console.sequence();
    if (console_auto_scroll_ && seq != last_console_seq_) {
        ImGui::SetScrollHereY(1.0f);
    }
    last_console_seq_ = seq;
    ImGui::EndChild();
}

}  // namespace irige::editor
