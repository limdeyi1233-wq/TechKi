#pragma once

// TechKi's own screen drawing: the HUD, the floating buttons and the menu panel drawn with OpenGL into the game's
// frame (from GhostGL's frame-swap hook) in the phone's own fonts. It takes the place of the launcher's overlay, so
// TechKi needs no entry in the launcher's module list.

#include <EGL/egl.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "render/Canvas.h"

namespace lamium::game::overlay {

/** Layers, drawn in this order: the HUD, what belongs to a screen of the game, the floating buttons and the menu. */
constexpr int kLayerHud = 0, kLayerTip = 1, kLayerUi = 2, kLayers = 3;

/** Worker: finds the phone's fonts (a Latin one, one with Chinese). False when none with Chinese was found. */
bool loadFonts(std::string &status);

/** Width of one character (UTF-8) / of text in the loaded fonts (roughly before they are loaded). */
float charWidth(std::string_view ch, float size);
float textWidth(std::string_view utf8, float size);

/** What a layer shows from the next frame on. */
void submit(int layer, std::vector<render::Cmd> cmds);

/** A picture for Image commands: RGBA, premultiplied, w × h. */
void registerImage(const std::string &id, const std::uint8_t *rgba, int w, int h);

/** Render thread, from the frame-swap hook: draws the layers over the finished frame. */
void drawInFrame(EGLDisplay dpy, EGLSurface surf);

/** The game's frame in pixels (0 before the first frame). */
int width();
int height();
/** Frames drawn so far. */
std::uint64_t frames();
/** The drawing could not start (a shader would not build). */
bool failed();
/** One line for the debug text. */
std::string status();

} // namespace lamium::game::overlay
