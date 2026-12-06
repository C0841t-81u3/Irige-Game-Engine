#include "editor/panels/asset_console_panel.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <imgui.h>

#include "editor/theme.hpp"
#include "scene/scene.hpp"

namespace irige::editor {

namespace {

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (cap == 0) {
        return;
    }
    const std::size_t n = std::min(src.size(), cap - 1u);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool is_shared_library_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".so" || ext == ".dll" || ext == ".dylib";
}

bool is_model_file_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".glb" || ext == ".gltf";
}

bool is_scene_file_ext(const std::filesystem::path& p) {
    return p.extension().string() == ".irige" && p.filename() != "project.irige";
}

bool is_audio_file_ext(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
    return ext == ".wav" || ext == ".ogg" || ext == ".mp3";
}

ImVec4 profiler_bar_color(core::ProfilePass pass) noexcept {
    switch (pass) {
        case core::ProfilePass::EcsStep:     return ImVec4(0.28f, 0.72f, 0.46f, 0.92f);
        case core::ProfilePass::Physics:     return ImVec4(0.27f, 0.58f, 0.85f, 0.92f);
        case core::ProfilePass::Animation:   return ImVec4(0.92f, 0.72f, 0.28f, 0.92f);
        case core::ProfilePass::Audio:       return ImVec4(0.84f, 0.48f, 0.78f, 0.92f);
        case core::ProfilePass::CullAndPack: return ImVec4(0.55f, 0.48f, 0.84f, 0.92f);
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

void AssetConsolePanel::configure_paths(
    const std::filesystem::path& project_root,
    const std::filesystem::path& exe_dir,
    const std::filesystem::path& engine_root) {
    project_root_ = project_root;
    exe_dir_ = exe_dir;
    engine_root_ = engine_root;
    browser_dir_ = project_root_;
    refresh_assets();
}

void AssetConsolePanel::set_project_root(const std::filesystem::path& project_root) {
    project_root_ = project_root;
    browser_dir_ = project_root_;
    refresh_assets();
}

void AssetConsolePanel::refresh_assets() {
    browser_entries_.clear();
    selected_browser_index_ = -1;

    namespace fs = std::filesystem;
    std::error_code ec;
    browser_dir_ = browser_dir_.lexically_normal();
    if (!fs::exists(browser_dir_, ec) || !fs::is_directory(browser_dir_, ec)) {
        browser_dir_ = project_root_.lexically_normal();
    }
    copy_cstr(browser_dir_display_, sizeof(browser_dir_display_), browser_dir_.string());

    for (const auto& entry : fs::directory_iterator(browser_dir_, fs::directory_options::skip_permission_denied, ec)) {
        const fs::path& p = entry.path();
        const std::string fname = p.filename().string();
        if (fname.empty() || fname[0] == '.') {
            continue;
        }
        CachedAssetEntry item{};
        copy_cstr(item.name, sizeof(item.name), fname);
        copy_cstr(item.full_path, sizeof(item.full_path), p.string());
        item.is_directory = entry.is_directory(ec);
        item.is_script_library = !item.is_directory && is_shared_library_ext(p);
        item.is_model_asset = !item.is_directory && is_model_file_ext(p);
        item.is_scene_file = !item.is_directory && is_scene_file_ext(p);
        item.is_audio_file = !item.is_directory && is_audio_file_ext(p);
        if (!item.is_directory) {
            item.size_bytes = entry.file_size(ec);
        }
        browser_entries_.push_back(item);
    }

    std::sort(browser_entries_.begin(), browser_entries_.end(),
              [](const CachedAssetEntry& a, const CachedAssetEntry& b) {
                  if (a.is_directory != b.is_directory) {
                      return a.is_directory > b.is_directory;
                  }
                  return std::string_view(a.name) < std::string_view(b.name);
              });
}

void AssetConsolePanel::spawn_or_assign_model(EditorContext& ctx, std::string_view raw_path) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    if (scene::SceneNode* sel = scene.find_node(ctx.selected_node_id);
        sel && (sel->type == scene::NodeType::MeshInstance ||
                sel->type == scene::NodeType::CharacterBody3D)) {
        if (ctx.assign_node_model(*sel, raw_path)) {
            ctx.mark_scene_dirty();
            ctx.record_undo("Assign Model");
        }
        return;
    }

    const std::string stem = std::filesystem::path(raw_path).stem().string();
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%.*s_%u",
                  static_cast<int>(std::min<std::size_t>(stem.size(), 44)),
                  stem.empty() ? "Mesh" : stem.c_str(),
                  ctx.added_node_counter++);
    const scene::NodeId created = scene.add_node(name_buf, scene::NodeType::MeshInstance, scene.root_id());
    if (created == scene::kInvalidNodeId) {
        ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return;
    }
    if (scene::SceneNode* node = scene.find_node(created)) {
        node->transform.position = ctx.spawn_position_ahead(22.0f);
        node->transform.scale = glm::vec3{2.5f, 2.5f, 2.5f};
        ctx.assign_node_model(*node, raw_path);
        ctx.selected_node_id = created;
        ctx.mark_scene_dirty();
        ctx.record_undo("Spawn Model");
    }
}

void AssetConsolePanel::spawn_or_assign_audio(EditorContext& ctx, std::string_view raw_path) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    if (scene::SceneNode* sel = scene.find_node(ctx.selected_node_id);
        sel && sel->type == scene::NodeType::AudioSource3D) {
        scene::Scene::set_node_audio(*sel, raw_path);
        ctx.runtime->sync_audio_source(*sel);
        ctx.mark_scene_dirty();
        ctx.record_undo("Assign Audio");
        return;
    }

    const std::string stem = std::filesystem::path(raw_path).stem().string();
    char name_buf[64];
    std::snprintf(name_buf, sizeof(name_buf), "%.*s_%u",
                  static_cast<int>(std::min<std::size_t>(stem.size(), 44)),
                  stem.empty() ? "Audio" : stem.c_str(),
                  ctx.added_node_counter++);
    const scene::NodeId created = scene.add_node(name_buf, scene::NodeType::AudioSource3D, scene.root_id());
    if (created == scene::kInvalidNodeId) {
        ctx.log_message(IRIGE_LOG_WARN, "[Scene] Maximum node capacity reached");
        return;
    }
    if (scene::SceneNode* node = scene.find_node(created)) {
        node->transform.position = ctx.spawn_position_ahead(14.0f, 2.0f);
        node->audio.spatialized = true;
        scene::Scene::set_node_audio(*node, raw_path);
        ctx.runtime->sync_audio_source(*node);
        ctx.selected_node_id = created;
        ctx.mark_scene_dirty();
        ctx.record_undo("Spawn Audio");
    }
}

void AssetConsolePanel::draw_asset_browser_tab(EditorContext& ctx) {
    if (!ctx.runtime) {
        return;
    }
    auto& scene = ctx.runtime->scene();
    auto& host = ctx.runtime->script_host();
    const auto sim_state = ctx.runtime->simulation_state();

    if (ImGui::Button("..")) {
        if (browser_dir_.has_parent_path() && browser_dir_ != browser_dir_.root_path()) {
            browser_dir_ = browser_dir_.parent_path();
            refresh_assets();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Project")) {
        browser_dir_ = project_root_;
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Scripts")) {
        const std::filesystem::path scripts_dir = exe_dir_ / "scripts";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(scripts_dir, ec) ? scripts_dir : (project_root_ / "examples" / "scripts");
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Models")) {
        const std::filesystem::path models_dir = project_root_ / "assets" / "models";
        const std::filesystem::path exe_models = exe_dir_ / "assets" / "models";
        std::error_code ec;
        browser_dir_ = std::filesystem::exists(models_dir, ec) ? models_dir : exe_models;
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Audio")) {
        const std::filesystem::path audio_dir = project_root_ / "assets" / "audio";
        const std::filesystem::path exe_audio = exe_dir_ / "assets" / "audio";
        const std::filesystem::path eng_audio = engine_root_ / "assets" / "audio";
        std::error_code ec;
        if (std::filesystem::exists(audio_dir, ec)) {
            browser_dir_ = audio_dir;
        } else if (std::filesystem::exists(exe_audio, ec)) {
            browser_dir_ = exe_audio;
        } else {
            browser_dir_ = eng_audio;
        }
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Scenes")) {
        const std::filesystem::path proj_scenes = project_root_ / "scenes";
        const std::filesystem::path proj_asset_scenes = project_root_ / "assets" / "scenes";
        const std::filesystem::path eng_scenes = engine_root_ / "assets" / "scenes";
        std::error_code ec;
        if (std::filesystem::exists(proj_scenes, ec)) {
            browser_dir_ = proj_scenes;
        } else if (std::filesystem::exists(proj_asset_scenes, ec)) {
            browser_dir_ = proj_asset_scenes;
        } else {
            browser_dir_ = eng_scenes;
        }
        refresh_assets();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        refresh_assets();
    }
    ImGui::SameLine();

    const bool has_valid_sel =
        selected_browser_index_ >= 0 &&
        static_cast<std::size_t>(selected_browser_index_) < browser_entries_.size();
    const bool has_selected_lib =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_script_library;
    const bool has_selected_model =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_model_asset;
    const bool has_selected_scene =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_scene_file;
    const bool has_selected_audio =
        has_valid_sel && browser_entries_[static_cast<std::size_t>(selected_browser_index_)].is_audio_file;

    auto attach_script_to_selected = [&](std::string_view script_path) {
        if (scene::SceneNode* target = scene.find_node(ctx.selected_node_id)) {
            scene::Scene::set_node_script(*target, script_path);
            const bool is_sim_active =
                (sim_state == runtime::SimulationState::Playing ||
                 sim_state == runtime::SimulationState::Paused);
            host.sync_node(target->id, target->script_path, target->script_enabled,
                           is_sim_active && target->active, target->active);
            if (sim_state == runtime::SimulationState::Paused) {
                host.pause_all();
            }
            ctx.mark_scene_dirty();
            ctx.record_undo("Attach Script");
        }
    };

    ImGui::BeginDisabled(!has_selected_lib || ctx.selected_node_id == scene::kInvalidNodeId);
    if (ImGui::Button("Attach Script")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        attach_script_to_selected(entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_model);
    if (ImGui::Button("Spawn / Assign Model")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        spawn_or_assign_model(ctx, entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_scene);
    if (ImGui::Button("Open Scene")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        ctx.load_scene(entry.full_path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!has_selected_audio);
    if (ImGui::Button("Spawn / Assign Audio")) {
        const auto& entry = browser_entries_[static_cast<std::size_t>(selected_browser_index_)];
        spawn_or_assign_audio(ctx, entry.full_path);
    }
    ImGui::EndDisabled();

    ImGui::TextColored(theme::kTextMuted, "Path: %s", browser_dir_display_);
    ImGui::Separator();

    ImGui::BeginChild("##AssetBrowserList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (browser_entries_.empty()) {
        ImGui::TextColored(theme::kTextMuted, "(empty directory)");
    }
    for (std::size_t i = 0; i < browser_entries_.size(); ++i) {
        const auto& entry = browser_entries_[i];
        const bool is_sel = (static_cast<int>(i) == selected_browser_index_);

        char row_label[192];
        if (entry.is_directory) {
            std::snprintf(row_label, sizeof(row_label), "[DIR]   %s", entry.name);
        } else if (entry.is_script_library) {
            std::snprintf(row_label, sizeof(row_label), "[LIB]   %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_model_asset) {
            std::snprintf(row_label, sizeof(row_label), "[GLTF]  %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_scene_file) {
            std::snprintf(row_label, sizeof(row_label), "[SCENE] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else if (entry.is_audio_file) {
            std::snprintf(row_label, sizeof(row_label), "[AUDIO] %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        } else {
            std::snprintf(row_label, sizeof(row_label), "        %s  (%.1f KB)",
                          entry.name, static_cast<double>(entry.size_bytes) / 1024.0);
        }

        const bool pushed_color =
            entry.is_directory || entry.is_script_library || entry.is_model_asset ||
            entry.is_scene_file || entry.is_audio_file;
        if (entry.is_directory) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccentBlueHover);
        } else if (entry.is_script_library || entry.is_scene_file) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kSuccessGreen);
        } else if (entry.is_model_asset) {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kWarnAmber);
        } else if (entry.is_audio_file) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.86f, 0.56f, 0.84f, 1.0f));
        }

        ImGui::PushID(static_cast<int>(i));
        const bool clicked = ImGui::Selectable(row_label, is_sel, ImGuiSelectableFlags_AllowDoubleClick);
        ImGui::PopID();
        if (pushed_color) {
            ImGui::PopStyleColor();
        }

        if (clicked) {
            selected_browser_index_ = static_cast<int>(i);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (entry.is_directory) {
                    browser_dir_ = std::filesystem::path(entry.full_path);
                    refresh_assets();
                    break;
                } else if (entry.is_script_library && ctx.selected_node_id != scene::kInvalidNodeId) {
                    attach_script_to_selected(entry.full_path);
                } else if (entry.is_model_asset) {
                    spawn_or_assign_model(ctx, entry.full_path);
                } else if (entry.is_scene_file) {
                    ctx.load_scene(entry.full_path);
                    break;
                } else if (entry.is_audio_file) {
                    spawn_or_assign_audio(ctx, entry.full_path);
                }
            }
        }
    }
    ImGui::EndChild();
}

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

    constexpr std::array<core::ProfilePass, 9> kDisplayOrder{
        core::ProfilePass::EcsStep,
        core::ProfilePass::Physics,
        core::ProfilePass::Animation,
        core::ProfilePass::Audio,
        core::ProfilePass::CullAndPack,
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
        const auto& sp = ctx.pipeline->shadow_pass();
        const std::size_t voices_playing = ctx.runtime ? ctx.runtime->audio_engine().playing_source_count() : 0u;
        const std::size_t voices_loaded = ctx.runtime ? ctx.runtime->audio_engine().loaded_source_count() : 0u;
        char hw_buf[224];
        std::snprintf(hw_buf, sizeof(hw_buf),
                      "Ring SSBO: %.2f MB (3x %zu KB, slice #%zu, align %zu B)  |  Shadow: %dx%d (%.2f MB)  |  Audio Voices: %zu / %zu",
                      static_cast<double>(inst.vram_bytes()) / (1024.0 * 1024.0),
                      inst.ssbo_frame_stride() / 1024u,
                      inst.ring_frame(),
                      inst.ssbo_offset_alignment(),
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

void AssetConsolePanel::draw(EditorContext& ctx) {
    ImGui::Begin("Assets & Console");

    if (ImGui::BeginTabBar("##AssetConsoleTabs")) {
        const auto tab_flags = [&](BottomTab tab) -> ImGuiTabItemFlags {
            return (requested_tab_ == static_cast<int>(tab)) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };

        if (ImGui::BeginTabItem("Asset Browser", nullptr, tab_flags(BottomTab::AssetBrowser))) {
            draw_asset_browser_tab(ctx);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Output Console", nullptr, tab_flags(BottomTab::OutputConsole))) {
            draw_output_console_tab(ctx);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Profiler", nullptr, tab_flags(BottomTab::Profiler))) {
            draw_profiler_tab(ctx);
            ImGui::EndTabItem();
        }
        requested_tab_ = -1;
        ImGui::EndTabBar();
    }

    ImGui::End();
}

}  // namespace irige::editor
