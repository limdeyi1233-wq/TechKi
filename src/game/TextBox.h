#pragma once

// Typing with the input method the user picked in the system's settings: a text box nobody sees (java/techki/
// TextBox.java, loaded from memory) takes the input method's text, and TechKi's menu shows it. The launcher's own
// keyboard call opens the system's "secure" keyboard on some phones, which is what this avoids.

#include <jni.h>
#include <optional>
#include <string>

namespace lamium::game::textbox {

/** Where Java runs (the mod's JavaVM). Before the first show(). */
void setJavaVm(JavaVM *vm);
/** Opens the input method on text. False when the helper cannot be loaded or no activity is found: the caller uses
 *  the launcher's keyboard instead. Any thread but the UI thread. */
bool show(const std::string &text);
/** The text changed on TechKi's side (its delete and clear buttons). */
void set(const std::string &text);
/** Shuts the input method. */
void hide();
/** The whole text, if the input method changed it since the last call. */
std::optional<std::string> takeText();
/** Enter was pressed on the input method (once). */
bool takeDone();
/** One line for the debug text. */
std::string status();

} // namespace lamium::game::textbox
