#pragma once

// TechKi's own menu panel, opened by the floating ball: drawn with the launcher's overlay draw commands and driven by
// raw touches. A dark window with the pages down the left and the settings in grouped cards on the right (check boxes,
// drop-down lists, − value + steppers). Kept free of the launcher's headers so the layout and the gestures can be
// tested on a computer.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lamium::ui {

enum class Kind { Toggle, SliderInt, SliderFloat, Text, Button, Choice };
enum class Op { Truthy, Equals, NotEquals };

/** An entry shows only while another setting is on (Truthy), or equals / differs from a value. */
struct Condition {
  std::string key;
  Op op = Op::Truthy;
  std::string value;
};

struct Item {
  std::string tab, section, key, title, hint;
  Kind kind = Kind::Button;
  std::string value, min, max;      // min and max: a slider's range
  std::vector<std::string> options; // a choice's labels; its value is the index
  std::vector<Condition> shownWhen;
  bool advanced = false; // 不常用的：「显示全部设置」开着才出来
};

struct Tab {
  std::string id, title, description;
};

enum class Shape { Text, RectFilled, Line, Triangle };

/** One overlay draw command: text sits on its baseline at (x, y); a rectangle is x, y, w, h with corner radius x3; a
 *  line goes from (x, y) by the offset (w, h) at width size; a triangle's corners are (x, y), (w, h), (x3, y3). */
struct Draw {
  Shape type = Shape::RectFilled;
  float x = 0, y = 0, w = 0, h = 0, x3 = 0, y3 = 0;
  std::uint32_t color = 0;
  float size = 0;
  std::string text;
};

/** A setting changed in the panel (as the launcher's menu sends it); a button pressed has an empty value. */
struct Change {
  std::string key, value;
};

/** Where a touch does something, for tests. */
struct HitBox {
  std::string what, key; // what: tab, close, launcher, toggle, button, option, dropdown, popup, slider, minus, plus,
                         // field, ok, cancel, del, clear
  int arg = 0;
  float x = 0, y = 0, w = 0, h = 0;
};

/** Width of one character (UTF-8) at a text size, from the font the text is drawn with. */
using CharMeasure = float (*)(std::string_view ch, float size);
/** Measures with the real font from now on (null: the rough rule below). */
void setCharMeasure(CharMeasure fn);
/** Width of text: the real font's once set, else roughly (a CJK character as wide as the size, ASCII a bit over half). */
float textWidth(std::string_view text, float size);
/** Lines no wider than width, broken between characters and at newlines; past maxLines the last ends in "…". */
std::vector<std::string> wrapText(std::string_view text, float size, float width, std::size_t maxLines);
/** A step of 1, 2 or 5 times a power of ten, near range / parts. */
double niceStep(double range, double parts);
/** A slider value as the menu takes it: an integer, or a decimal with no trailing zeros. */
std::string formatNumber(double v, double step, bool integer);

/**
 * Whose each finger is, TechKi's or the game's, from when it goes down until it is lifted: the game must hear of every
 * one it knows being lifted, wherever that is, or it goes on walking or digging.
 */
class Fingers {
public:
  /** One touch event; on: for a finger going down, whether it is on something of TechKi's. False: it is the game's. */
  bool take(int action, int pointerId, bool on);

private:
  std::uint32_t mOurs = 0; // a bit each
};

class Panel {
public:
  // Android's MotionEvent actions and key codes, as the launcher passes them on.
  static constexpr int kDown = 0, kUp = 1, kMove = 2, kCancel = 3, kPointerDown = 5, kPointerUp = 6;
  static constexpr int kKeyBack = 4, kKeyEnter = 66, kKeyDel = 67, kKeyEscape = 111;

  /** New entries (the page, the scroll positions and an edit in progress stay where they can). */
  void setContent(std::vector<Tab> tabs, std::vector<Item> items);
  void setTitle(std::string title, std::string subtitle) {
    mTitle = std::move(title);
    mSubtitle = std::move(subtitle);
  }
  [[nodiscard]] bool isOpen() const { return mOpen; }
  void setOpen(bool open);
  /** Bigger or smaller than the size picked for the screen (1: as picked). */
  void setScale(float scale);
  void toggle() { setOpen(!mOpen); }

  /** A touch in screen pixels. True when the panel takes it; the game gets the rest. */
  bool touch(int action, int pointerId, float x, float y);
  /** Text from the keyboard while a value is being typed. True when taken. */
  bool textInput(std::string_view text);
  /** A key while a value is being typed (delete, enter, back). True when taken. */
  bool key(int keyCode, unsigned int unicodeChar, bool down);
  /** The whole text typed so far, from the system's input method (cut to the longest a value may be). */
  void setEditText(std::string_view text);
  /** Enter on the input method: as 「确定」. */
  void finishEdit() { commitEdit(); }
  /** Goes up each time a value box is tapped: the input method is (re)opened. */
  [[nodiscard]] unsigned keyboardAsks() const { return mKeyboardAsks; }

  std::vector<Change> takeChanges();
  /** The "启动器菜单" button was pressed (once). */
  bool takeLauncherMenu();
  [[nodiscard]] bool editing() const { return !mEditKey.empty(); }
  [[nodiscard]] const std::string &editKey() const { return mEditKey; }
  [[nodiscard]] const std::string &editText() const { return mEditText; }
  [[nodiscard]] const std::string &dropKey() const { return mDropKey; }
  [[nodiscard]] const std::string &tab() const { return mTab; }
  void setTab(std::string id);
  /** showAll：不常用的（advanced）也列出来；hintsAlways：每项的说明一直显示（不然只显示刚点过的那一项的）。 */
  void setView(bool showAll, bool hintsAlways) {
    mShowAll = showAll;
    mHintsAlways = hintsAlways;
  }
  [[nodiscard]] const Item *find(std::string_view key) const;
  [[nodiscard]] bool shown(const Item &item) const;

  /** Lays the panel out for a W×H overlay at a time in seconds (holding − or + repeats) and returns what to draw;
   *  touches are matched against this layout. */
  std::vector<Draw> frame(float W, float H, double now = 0);
  [[nodiscard]] std::vector<HitBox> hitBoxes() const;

private:
  enum class Hit { Tab, Close, Launcher, Toggle, Button, Option, Dropdown, Popup, Slider, Minus, Plus, Field, EditOk,
                   EditCancel, EditDel, EditClear };
  struct Area {
    float x, y, w, h;
    Hit hit;
    std::string key; // the entry, or the page's id
    int arg = 0;     // the option
    float x0 = 0, x1 = 0; // a slider's track
    [[nodiscard]] bool contains(float px, float py, float slop = 0) const {
      return px >= x - slop && py >= y - slop && px <= x + w + slop && py <= y + h + slop;
    }
  };

  void press(const Area &a, float x);
  void change(const std::string &key, std::string value);
  void commitEdit();
  void stopEdit();
  double sliderValue(const Area &a, float x) const;
  double sliderStep(const Item &it, bool fine) const;
  float layoutContent(std::vector<Draw> &out, std::vector<Area> &areas, float top);
  float layoutRow(std::vector<Draw> &out, std::vector<Area> &areas, const Item &it, float x, float y, float w);
  void stepper(std::vector<Draw> &out, std::vector<Area> &areas, const Item &it, float x, float y,
               const std::string &value);
  void layoutPopup(std::vector<Draw> &out);
  void layoutEditBar(std::vector<Draw> &out, float x, float y, float w, float h);
  [[nodiscard]] bool pressed(Hit hit, const std::string &key, int arg = 0) const;

  std::vector<Tab> mTabs;
  std::vector<Item> mItems;
  std::string mTitle = "TechKi", mSubtitle, mTab;
  bool mOpen = false;
  std::map<std::string, float> mScroll; // per page
  std::vector<Change> mChanges;
  bool mLauncherMenu = false;
  std::string mEditKey, mEditText;
  bool mShowAll = true, mHintsAlways = true;
  std::string mHintKey; // 刚点过的那一项：显示它的说明
  [[nodiscard]] const std::string &hintOf(const Item &it) const;
  unsigned mKeyboardAsks = 0;
  std::string mDropKey; // the drop-down list open
  float mDropScroll = 0, mDropMaxScroll = 0;
  float mDropAnchor[4]{};
  bool mDropAnchorSeen = false;

  // The last layout.
  std::vector<Area> mAreas;
  float mPanel[4]{}; // x, y, w, h
  float mView[4]{};  // the page's viewport
  float mUnit = 1;
  float mScale = 1;
  float mMaxScroll = 0;
  double mNow = 0;

  // The finger being followed.
  bool handleTouch(int a, int pointerId, float x, float y);
  Fingers mFingers;
  int mPointer = -1;
  float mDownX = 0, mDownY = 0, mLastY = 0;
  double mDownTime = 0, mNextRepeat = 0;
  bool mHasDownArea = false, mRepeated = false;
  Area mDownArea{};
  bool mScrolling = false, mSliding = false;
  std::string mSlideKey; // shown at mSlideValue while dragged
  double mSlideValue = 0;
};

/** A button floating over the game: the round ball that opens the panel, or an on/off switch. */
struct Floater {
  std::string id, label;
  bool ball = false;          // the round ball with the grass block
  bool lit = false;           // a switch that is on
  float fx = 0.5f, fy = 0.5f; // its centre, as fractions of the screen
};

/** The floating buttons: tapped to use, dragged anywhere to move. */
class Floaters {
public:
  /** The buttons to show, in drawing order (the last on top). One being dragged stays where the finger has it. */
  void set(std::vector<Floater> list);
  /** A touch in screen pixels (as the last frame was laid out). True when a button takes it. */
  bool touch(int action, int pointerId, float x, float y);
  /** Buttons tapped since the last call. */
  std::vector<std::string> takeTaps();
  /** Buttons let go after a drag since the last call, at their new places. */
  std::vector<Floater> takeMoved();
  /** What to draw on a W×H screen. */
  std::vector<Draw> frame(float W, float H);
  [[nodiscard]] const std::vector<Floater> &list() const { return mList; }
  /** Bigger or smaller than the size picked for the screen (1: as picked). */
  void setScale(float scale);
  /** The ball's diameter and a switch's height on a W×H screen (a switch is 1.75 times as wide as high). */
  [[nodiscard]] float ballSize(float W, float H) const;
  [[nodiscard]] float switchHeight(float W, float H) const;

private:
  struct Grab {
    int pointer = -1;
    std::string id;
    float downX = 0, downY = 0, fx = 0, fy = 0;
    bool dragging = false;
  };
  [[nodiscard]] bool hit(const Floater &f, float x, float y) const;
  void clampPlace(Floater &f) const;

  std::vector<Floater> mList;
  std::vector<Grab> mGrabs;
  std::vector<std::string> mTaps;
  std::vector<Floater> mMoved;
  float mW = 0, mH = 0;
  float mScale = 1;
};

} // namespace lamium::ui
