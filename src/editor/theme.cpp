#include "editor/theme.hpp"

#include <algorithm>
#include <filesystem>

namespace irige::editor {

namespace {

void configure_typography(float dpi_scale) noexcept {
    ImGuiIO& io = ImGui::GetIO();
    const float safe_scale = std::clamp(dpi_scale, 1.0f, 2.5f);
    const float font_px = 15.0f * safe_scale;

    // Cross-platform optional system UI sans font with clean built-in fallback
    static const char* kCandidateFonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "/System/Library/Fonts/SFNS.ttf",
    };

    std::error_code ec;
    for (const char* path : kCandidateFonts) {
        if (std::filesystem::exists(path, ec)) {
            if (ImFont* loaded = io.Fonts->AddFontFromFileTTF(path, font_px)) {
                io.FontDefault = loaded;
                return;
            }
        }
    }

    ImFontConfig cfg{};
    cfg.SizePixels = 14.0f * safe_scale;
    io.FontDefault = io.Fonts->AddFontDefault(&cfg);
}

}  // namespace

void apply_godot_theme(float dpi_scale) noexcept {
    configure_typography(dpi_scale);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding     = ImVec2(10.0f, 10.0f);
    style.FramePadding      = ImVec2(8.0f, 5.0f);
    style.CellPadding       = ImVec2(6.0f, 4.0f);
    style.ItemSpacing       = ImVec2(8.0f, 6.0f);
    style.ItemInnerSpacing  = ImVec2(6.0f, 4.0f);
    style.IndentSpacing     = 18.0f;
    style.ScrollbarSize     = 13.0f;
    style.GrabMinSize       = 10.0f;

    style.WindowBorderSize  = 1.0f;
    style.ChildBorderSize   = 1.0f;
    style.PopupBorderSize   = 1.0f;
    style.FrameBorderSize   = 1.0f;
    style.TabBorderSize     = 0.0f;

    style.WindowRounding    = 4.0f;
    style.ChildRounding     = 4.0f;
    style.FrameRounding     = 4.0f;
    style.PopupRounding     = 4.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding      = 3.0f;
    style.TabRounding       = 4.0f;
    style.TabBarBorderSize  = 1.0f;
    style.DockingSeparatorSize = 2.0f;

    ImVec4* c = style.Colors;
    const ImVec4 slate_deep    {0.086f, 0.102f, 0.125f, 1.00f};  // #161A20
    const ImVec4 slate_bg      {0.114f, 0.133f, 0.165f, 1.00f};  // #1D222A
    const ImVec4 slate_panel   {0.137f, 0.161f, 0.200f, 1.00f};  // #232933
    const ImVec4 slate_elev    {0.176f, 0.208f, 0.259f, 1.00f};  // #2D3542
    const ImVec4 slate_hover   {0.220f, 0.263f, 0.329f, 1.00f};  // #384354
    const ImVec4 border_col    {0.204f, 0.239f, 0.298f, 1.00f};  // #343D4C

    c[ImGuiCol_Text]                 = theme::kTextPrimary;
    c[ImGuiCol_TextDisabled]         = theme::kTextMuted;
    c[ImGuiCol_WindowBg]             = slate_bg;
    c[ImGuiCol_ChildBg]              = slate_deep;
    c[ImGuiCol_PopupBg]              = slate_panel;
    c[ImGuiCol_Border]               = border_col;
    c[ImGuiCol_BorderShadow]         = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

    c[ImGuiCol_FrameBg]              = slate_deep;
    c[ImGuiCol_FrameBgHovered]       = slate_elev;
    c[ImGuiCol_FrameBgActive]        = slate_hover;

    c[ImGuiCol_TitleBg]              = slate_deep;
    c[ImGuiCol_TitleBgActive]        = slate_panel;
    c[ImGuiCol_TitleBgCollapsed]     = slate_deep;
    c[ImGuiCol_MenuBarBg]            = slate_deep;

    c[ImGuiCol_ScrollbarBg]          = slate_deep;
    c[ImGuiCol_ScrollbarGrab]        = slate_elev;
    c[ImGuiCol_ScrollbarGrabHovered] = slate_hover;
    c[ImGuiCol_ScrollbarGrabActive]  = theme::kAccentBlue;

    c[ImGuiCol_CheckMark]            = theme::kAccentBlueHover;
    c[ImGuiCol_SliderGrab]           = theme::kAccentBlue;
    c[ImGuiCol_SliderGrabActive]     = theme::kAccentBlueHover;

    c[ImGuiCol_Button]               = slate_elev;
    c[ImGuiCol_ButtonHovered]        = slate_hover;
    c[ImGuiCol_ButtonActive]         = theme::kAccentBlueActive;

    c[ImGuiCol_Header]               = ImVec4(0.278f, 0.549f, 0.749f, 0.28f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.278f, 0.549f, 0.749f, 0.45f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.278f, 0.549f, 0.749f, 0.65f);

    c[ImGuiCol_Separator]            = border_col;
    c[ImGuiCol_SeparatorHovered]     = theme::kAccentBlue;
    c[ImGuiCol_SeparatorActive]      = theme::kAccentBlueHover;

    c[ImGuiCol_ResizeGrip]           = ImVec4(0.278f, 0.549f, 0.749f, 0.25f);
    c[ImGuiCol_ResizeGripHovered]    = ImVec4(0.278f, 0.549f, 0.749f, 0.65f);
    c[ImGuiCol_ResizeGripActive]     = theme::kAccentBlueHover;

    c[ImGuiCol_Tab]                  = slate_deep;
    c[ImGuiCol_TabHovered]           = slate_hover;
    c[ImGuiCol_TabSelected]          = slate_panel;
    c[ImGuiCol_TabSelectedOverline]  = theme::kAccentBlue;
    c[ImGuiCol_TabDimmed]            = slate_deep;
    c[ImGuiCol_TabDimmedSelected]    = slate_bg;
    c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0.278f, 0.549f, 0.749f, 0.45f);

    c[ImGuiCol_DockingPreview]       = ImVec4(0.278f, 0.549f, 0.749f, 0.55f);
    c[ImGuiCol_DockingEmptyBg]       = slate_deep;

    c[ImGuiCol_TextSelectedBg]       = ImVec4(0.278f, 0.549f, 0.749f, 0.35f);
    c[ImGuiCol_NavCursor]            = theme::kAccentBlue;

    const float safe_scale = std::clamp(dpi_scale, 1.0f, 2.5f);
    if (safe_scale > 1.0f) {
        style.ScaleAllSizes(safe_scale);
    }
}

}  // namespace irige::editor
