// Minimal Hyprland queries (used for "don't pop up over a fullscreen window").
#pragma once

#include <QByteArray>
#include <QObject>
#include <functional>

namespace sakshi::hypr {

// True when running under Hyprland (it exports HYPRLAND_INSTANCE_SIGNATURE).
bool available();

// How the focused window fills the screen. Hyprland's "fullscreen" is a bit-flag state:
// 0 none, 1 maximized (fullscreen mode "maximized", e.g. SUPER+F), 2 fullscreen, 3 both.
enum class FullscreenState { None, Maximized, Fullscreen };

// `hyprctl activewindow -j` output -> state; junk or no focused window -> None.
FullscreenState parseActiveWindowState(const QByteArray &json);

// Asynchronously runs `hyprctl activewindow -j` and reports the focused window's state.
// Reports None if hyprctl is missing, slow (>1.5 s) or returns junk.
void queryActiveFullscreen(QObject *context, std::function<void(FullscreenState)> done);

} // namespace sakshi::hypr
