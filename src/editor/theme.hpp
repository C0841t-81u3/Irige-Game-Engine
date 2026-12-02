#pragma once

#include <imgui.h>

namespace irige::editor {

namespace theme {

inline constexpr ImVec4 kAccentBlue      {0.278f, 0.549f, 0.749f, 1.00f};  // #478CBF Godot-inspired slate blue
inline constexpr ImVec4 kAccentBlueHover {0.357f, 0.639f, 0.851f, 1.00f};
inline constexpr ImVec4 kAccentBlueActive{0.220f, 0.467f, 0.659f, 1.00f};

inline constexpr ImVec4 kSuccessGreen    {0.286f, 0.722f, 0.459f, 1.00f};
inline constexpr ImVec4 kWarnAmber       {0.890f, 0.659f, 0.251f, 1.00f};
inline constexpr ImVec4 kErrorRed        {0.878f, 0.325f, 0.325f, 1.00f};
inline constexpr ImVec4 kTextPrimary     {0.890f, 0.914f, 0.949f, 1.00f};
inline constexpr ImVec4 kTextMuted       {0.569f, 0.620f, 0.698f, 1.00f};

}  // namespace theme

/// Applies the dark Godot-inspired slate/blue theme and configures clean editor typography.
void apply_godot_theme(float dpi_scale = 1.0f) noexcept;

}  // namespace irige::editor
