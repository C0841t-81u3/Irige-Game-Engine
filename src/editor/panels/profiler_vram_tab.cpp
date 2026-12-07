#include "editor/panels/asset_console_panel.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <imgui.h>

#include "editor/theme.hpp"

namespace irige::editor {

namespace {

ImVec4 profiler_bar_color(core::ProfilePass pass) noexcept {
    switch (pass) {
        case core::ProfilePass::EcsStep:     return ImVec4(0.28f, 0.72f, 0.46f, 0.92f);
        case core::ProfilePass::Physics:     return ImVec4(0.27f, 0.58f, 0.85f, 0.92f);
        case core::ProfilePass::Animation:   return ImVec4(0.92f, 0.72f, 0.28f, 0.92f);
        case core::ProfilePass::Audio:       return ImVec4(0.84f, 0.48f, 0.78f, 0.92f);
        case core::ProfilePass::CullAndPack: return ImVec4(0.55f, 0.48f, 0.84f, 0.92f);
        case core::ProfilePass::GpuCull:     return ImVec4(0.32f, 0.78f, 0.82f, 0.92f);
        case core::ProfilePass::ShadowPass:  return ImVec4(0.85f, 0.63f, 0.25f, 0.92f);
        case core::ProfilePass::ColorPass:   return ImVec4(0.86f, 0.42f, 0.30f, 0.92f);
        case core::ProfilePass::EditorUi:    return ImVec4(0.38f, 0.70f, 0.76f, 0.92f);
        case core::ProfilePass::TotalFrame:  return theme::kAccentBlueHover;
        case core::ProfilePass::Count:       return theme::kAccentBlue;
    }
    return theme::kAccentBlue;
}

/// Zero-rounding profiler bar emitting a constant vertex/index count regardless of fill fraction,
/// preventing ImGui `PathArcTo` vertex-buffer reallocations when pass percentages fluctuate.
void draw_profiler_bar(float frac, const ImVec4& fill_color, const char* label) {
    const float bar_w = std::max(32.0f, ImGui::GetContentRegionAvail().x);
    const float bar_h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + bar_w, p0.y + bar_h);
    ImGui::Dummy(ImVec2(bar_w, bar_h));

    if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
        const ImU32 bg_col = ImGui::GetColorU32(ImGuiCol_FrameBg);
        const ImU32 fg_col = ImGui::ColorConvertFloat4ToU32(fill_color);
        const ImU32 tx_col = ImGui::GetColorU32(ImGuiCol_Text);
        const float clamped = std::clamp(frac, 0.0f, 1.0f);
        dl->AddRectFilled(p0, p1, bg_col, 0.0f);
        dl->AddRectFilled(p0, ImVec2(p0.x + bar_w * clamped, p1.y), fg_col, 0.0f);
        const ImVec2 tx_pos(p0.x + 6.0f, p0.y + ImGui::GetStyle().FramePadding.y);
        dl->AddText(tx_pos, tx_col, label);
    }
}

}  // namespace

void AssetConsolePanel::draw_profiler_tab(EditorContext& ctx) {
    if (!ctx.profiler) {
        return;
    }

    auto& profiler = *ctx.profiler;
    const auto& total_stats = profiler.stats(core::ProfilePass::TotalFrame);
    const double total_ref_ms = std::max(0.001, total_stats.smoothed_ms);
    const double fps = ctx.timer ? ctx.timer->smoothed_fps() : 0.0;
    const rhi::RenderStats rstats = ctx.pipeline ? ctx.pipeline->last_stats() : rhi::RenderStats{};
    const std::size_t arena_used = ctx.frame_arena ? ctx.frame_arena->used_bytes() : 0u;
    const std::size_t arena_peak = ctx.frame_arena ? ctx.frame_arena->peak_bytes() : 0u;
    const std::size_t arena_cap = ctx.frame_arena ? ctx.frame_arena->capacity_bytes() : 0u;

    char summary_buf[192];
    std::snprintf(summary_buf, sizeof(summary_buf),
                  "Frame: %.3f ms (%.0f FPS)  |  Draws: %u  |  Entities: %u / %u  |  Arena: %zu / %zu KB (Peak %zu KB)",
                  total_stats.smoothed_ms,
                  fps,
                  rstats.draw_calls,
                  rstats.visible_entities,
                  rstats.total_entities,
                  arena_used / 1024u,
                  arena_cap / 1024u,
                  arena_peak / 1024u);
    ImGui::TextColored(theme::kAccentBlueHover, "%s", summary_buf);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset Peaks")) {
        profiler.reset();
    }
    ImGui::Separator();

    constexpr std::array<core::ProfilePass, 10> kDisplayOrder{
        core::ProfilePass::EcsStep,
        core::ProfilePass::Physics,
        core::ProfilePass::Animation,
        core::ProfilePass::Audio,
        core::ProfilePass::CullAndPack,
        core::ProfilePass::GpuCull,
        core::ProfilePass::ShadowPass,
        core::ProfilePass::ColorPass,
        core::ProfilePass::EditorUi,
        core::ProfilePass::TotalFrame,
    };

    if (ImGui::BeginTable(
            "##FrameProfilerTable",
            5,
            ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthFixed, 108.0f);
        ImGui::TableSetupColumn("CPU Breakdown", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Avg (ms)", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn("Raw (ms)", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn("Peak (ms)", ImGuiTableColumnFlags_WidthFixed, 78.0f);
        ImGui::TableHeadersRow();

        for (const core::ProfilePass pass : kDisplayOrder) {
            const auto& st = profiler.stats(pass);
            const double pct = std::clamp((st.smoothed_ms / total_ref_ms) * 100.0, 0.0, 100.0);
            const float frac = static_cast<float>(pct / 100.0);

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(core::profile_pass_name(pass));

            ImGui::TableSetColumnIndex(1);
            char pct_buf[24];
            std::snprintf(pct_buf, sizeof(pct_buf), "%.1f%%", pct);
            draw_profiler_bar(frac, profiler_bar_color(pass), pct_buf);

            char num_buf[32];
            ImGui::TableSetColumnIndex(2);
            std::snprintf(num_buf, sizeof(num_buf), "%.3f", st.smoothed_ms);
            ImGui::TextUnformatted(num_buf);

            ImGui::TableSetColumnIndex(3);
            std::snprintf(num_buf, sizeof(num_buf), "%.3f", st.raw_ms);
            ImGui::TextUnformatted(num_buf);

            ImGui::TableSetColumnIndex(4);
            std::snprintf(num_buf, sizeof(num_buf), "%.3f", st.peak_ms);
            ImGui::TextUnformatted(num_buf);
        }
        ImGui::EndTable();
    }

    if (ctx.pipeline) {
        const auto& inst = ctx.pipeline->instanced_pass();
        const auto& gpu_cull = ctx.pipeline->gpu_cull_pass();
        const auto& sp = ctx.pipeline->shadow_pass();
        const std::size_t voices_playing = ctx.runtime ? ctx.runtime->audio_engine().playing_source_count() : 0u;
        const std::size_t voices_loaded = ctx.runtime ? ctx.runtime->audio_engine().loaded_source_count() : 0u;
        char hw_buf[256];
        std::snprintf(hw_buf, sizeof(hw_buf),
                      "Ring SSBO: %.2f MB (GPU Cull: %.2f MB, slice #%zu)  |  CSM: %zux%dx%d (%.2f MB)  |  Voices: %zu/%zu",
                      static_cast<double>(inst.vram_bytes()) / (1024.0 * 1024.0),
                      static_cast<double>(gpu_cull.vram_bytes()) / (1024.0 * 1024.0),
                      inst.ring_frame(),
                      sp.cascade_count(),
                      sp.resolution(),
                      sp.resolution(),
                      static_cast<double>(sp.vram_bytes()) / (1024.0 * 1024.0),
                      voices_playing,
                      voices_loaded);
        ImGui::TextColored(theme::kTextMuted, "%s", hw_buf);

        ImGui::Separator();
        ImGui::TextColored(theme::kAccentBlueHover, "VRAM & Streaming");

        rhi::TextureBudgetConfig cfg = ctx.pipeline->texture_budget();
        const rhi::TextureCompressionCaps& caps = ctx.pipeline->compression_caps();
        const rhi::TextureCompressionFormat active_fmt = ctx.pipeline->active_compression_format();

        const std::size_t total_vram = ctx.pipeline->total_vram_bytes();
        const std::size_t tex_vram = ctx.pipeline->texture_vram_bytes();
        const double used_mb = static_cast<double>(total_vram) / (1024.0 * 1024.0);
        const double tex_mb = static_cast<double>(tex_vram) / (1024.0 * 1024.0);
        const double budget_mb = static_cast<double>(std::max<std::uint32_t>(1u, cfg.vram_budget_mb));
        const float vram_frac = static_cast<float>(std::clamp(used_mb / budget_mb, 0.0, 1.0));
        char vram_label[128];
        std::snprintf(vram_label, sizeof(vram_label),
                      "VRAM Used: %.2f / %u MB (Textures: %.2f MB)",
                      used_mb, cfg.vram_budget_mb, tex_mb);
        const ImVec4 vram_col = (vram_frac >= 0.95f) ? theme::kErrorRed
                              : (vram_frac >= 0.75f) ? theme::kWarnAmber
                                                     : ImVec4(0.28f, 0.72f, 0.46f, 0.92f);
        draw_profiler_bar(vram_frac, vram_col, vram_label);

        const char* fmt_name = rhi::texture_compression_format_name(active_fmt);
        const char* hw_cap_name = rhi::texture_compression_format_name(caps.preferred);
        char fmt_buf[96];
        std::snprintf(fmt_buf, sizeof(fmt_buf), "Compression: %s (HW: %s)", fmt_name, hw_cap_name);
        ImGui::TextUnformatted(fmt_buf);
        ImGui::SameLine(0.0f, 16.0f);

        bool comp_enabled = cfg.enable_compression;
        if (ImGui::Checkbox("GPU Compression", &comp_enabled)) {
            cfg.enable_compression = comp_enabled;
            ctx.pipeline->set_texture_budget(cfg, true);
        }

        static const char* kTexQualityItems[] = {
            "Low (+2 Mip, 512px)",
            "Medium (+1 Mip, 1024px)",
            "High (0 Mip, 2048px)",
            "Ultra (0 Mip, 4096px)",
        };
        int tq_idx = static_cast<int>(cfg.quality);
        ImGui::SetNextItemWidth(210.0f);
        if (ImGui::Combo("Texture Quality (Mip Bias)", &tq_idx, kTexQualityItems, 4)) {
            ctx.pipeline->set_texture_quality(static_cast<rhi::TextureQuality>(tq_idx));
        }

        const auto& streamer = ctx.pipeline->asset_streamer();
        char stream_buf[160];
        std::snprintf(stream_buf, sizeof(stream_buf),
                      "Streaming: Pending: %zu  |  Uploaded: %zu  |  Cached Models: %zu / %zu",
                      streamer.pending_count(),
                      streamer.uploaded_count(),
                      ctx.pipeline->cached_model_count(),
                      rhi::RenderPipeline::kMaxModelAssets);
        ImGui::TextColored(theme::kTextMuted, "%s", stream_buf);
    }
}

}  // namespace irige::editor
