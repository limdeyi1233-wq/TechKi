#include "ui/Panel.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>

namespace lamium::ui {
namespace {

// A near-black window, grey controls, one blue for what is on.
constexpr std::uint32_t kBg = 0xFB141414u, kLine = 0xFF272727u, kTabOn = 0xFF2A2A2Au, kTabDown = 0xFF222222u,
                        kAccent = 0xFF2D8CF0u, kText = 0xFFEDEDEDu, kDim = 0xFF8E8E8Eu, kLabel = 0xFF8A8A8Au,
                        kCard = 0xFF1B1B1Bu, kCardBorder = 0xFF282828u, kRowDown = 0xFF242424u, kCtl = 0xFF2B2B2Bu,
                        kCtlDown = 0xFF3B3B3Bu, kBox = 0xFF1F1F1Fu, kBoxBorder = 0xFF353535u, kCheckOff = 0xFF5C5C5Cu,
                        kSegOn = 0xFF3A3A3Au, kPopup = 0xFF232323u, kPopupBorder = 0xFF3A3A3Au, kShade = 0x66000000u,
                        kWhite = 0xFFFFFFFFu, kBar = 0x55FFFFFFu;

constexpr std::size_t kMaxEdit = 120; // bytes

std::size_t charLen(unsigned char c) {
  return c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
}

std::atomic<CharMeasure> gMeasure{nullptr};

float charWidth(std::string_view ch, float size) {
  if (const auto fn = gMeasure.load(std::memory_order_relaxed)) return fn(ch, size);
  return !ch.empty() && static_cast<unsigned char>(ch[0]) < 0x80 ? size * 0.55f : size;
}

std::optional<double> number(const std::string &s) {
  if (s.empty()) return std::nullopt;
  char *end = nullptr;
  const double v = std::strtod(s.c_str(), &end);
  if (end != s.c_str() + s.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

bool isInteger(std::string_view s) {
  if (!s.empty() && s[0] == '-') s.remove_prefix(1);
  return !s.empty() && s.size() <= 9 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool truthy(std::string_view v) { return v == "true" || v == "1"; }

bool isSlider(Kind k) { return k == Kind::SliderInt || k == Kind::SliderFloat; }

void popChar(std::string &s) {
  while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
  if (!s.empty()) s.pop_back();
}

void appendUtf8(std::string &s, unsigned int cp) {
  if (cp < 0x80) {
    s += char(cp);
  } else if (cp < 0x800) {
    s += char(0xC0 | (cp >> 6));
    s += char(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    s += char(0xE0 | (cp >> 12));
    s += char(0x80 | ((cp >> 6) & 0x3F));
    s += char(0x80 | (cp & 0x3F));
  } else {
    s += char(0xF0 | (cp >> 18));
    s += char(0x80 | ((cp >> 12) & 0x3F));
    s += char(0x80 | ((cp >> 6) & 0x3F));
    s += char(0x80 | (cp & 0x3F));
  }
}

void rect(std::vector<Draw> &out, float x, float y, float w, float h, std::uint32_t color, float radius) {
  Draw d;
  d.type = Shape::RectFilled;
  d.x = x;
  d.y = y;
  d.w = w;
  d.h = h;
  d.x3 = radius;
  d.color = color;
  out.push_back(std::move(d));
}

/** A rectangle with a border of width b. */
void framed(std::vector<Draw> &out, float x, float y, float w, float h, std::uint32_t fill, std::uint32_t border,
            float radius, float b) {
  rect(out, x, y, w, h, border, radius);
  rect(out, x + b, y + b, w - 2 * b, h - 2 * b, fill, std::max(0.0f, radius - b));
}

void text(std::vector<Draw> &out, float x, float baseline, std::string s, std::uint32_t color, float size) {
  if (s.empty()) return;
  Draw d;
  d.type = Shape::Text;
  d.x = x;
  d.y = baseline;
  d.text = std::move(s);
  d.color = color;
  d.size = size;
  out.push_back(std::move(d));
}

void line(std::vector<Draw> &out, float x0, float y0, float x1, float y1, std::uint32_t color, float width) {
  Draw d;
  d.type = Shape::Line;
  d.x = x0;
  d.y = y0;
  d.w = x1 - x0;
  d.h = y1 - y0;
  d.color = color;
  d.size = width;
  out.push_back(std::move(d));
}

void triangle(std::vector<Draw> &out, float ax, float ay, float bx, float by, float cx, float cy, std::uint32_t color) {
  Draw d;
  d.type = Shape::Triangle;
  d.x = ax;
  d.y = ay;
  d.w = bx;
  d.h = by;
  d.x3 = cx;
  d.y3 = cy;
  d.color = color;
  out.push_back(std::move(d));
}

std::string firstLine(std::string_view s, float size, float width) {
  const auto lines = wrapText(s, size, std::max(width, size), 1);
  return lines.empty() ? std::string() : lines.front();
}

/** Text centred in a box, made smaller (then cut short) when it does not fit. */
void label(std::vector<Draw> &out, float x, float y, float w, float h, const std::string &s, std::uint32_t color,
           float size) {
  const float room = std::max(1.0f, w - size * 0.8f);
  const float tw = textWidth(s, size);
  if (tw > room) size = std::max(size * 0.78f, size * room / tw);
  const std::string fit = textWidth(s, size) > room ? firstLine(s, size, room) : s;
  text(out, x + (w - textWidth(fit, size)) / 2, y + h / 2 + size * 0.36f, fit, color, size);
}

/** The end of the text that fits in width, for a value being typed. */
std::string tail(std::string s, float size, float width) {
  while (textWidth(s, size) > width && s.size() > 1) s.erase(0, charLen(static_cast<unsigned char>(s[0])));
  return s;
}

void checkBox(std::vector<Draw> &out, float x, float y, float s, bool on, float u) {
  if (on) {
    rect(out, x, y, s, s, kAccent, 7 * u);
    line(out, x + s * 0.25f, y + s * 0.52f, x + s * 0.43f, y + s * 0.70f, kWhite, 3.2f * u);
    line(out, x + s * 0.43f, y + s * 0.70f, x + s * 0.76f, y + s * 0.32f, kWhite, 3.2f * u);
  } else {
    framed(out, x, y, s, s, kCard, kCheckOff, 7 * u, 2.2f * u);
  }
}

} // namespace

void setCharMeasure(CharMeasure fn) { gMeasure.store(fn); }

float textWidth(std::string_view s, float size) {
  float w = 0;
  for (std::size_t i = 0; i < s.size();) {
    const std::size_t n = std::min(charLen(static_cast<unsigned char>(s[i])), s.size() - i);
    w += charWidth(s.substr(i, n), size);
    i += n;
  }
  return w;
}

std::vector<std::string> wrapText(std::string_view s, float size, float width, std::size_t maxLines) {
  std::vector<std::string> lines;
  if (maxLines == 0) return lines;
  std::string cur;
  float w = 0;
  bool cut = false;
  for (std::size_t i = 0; i < s.size();) {
    const auto first = static_cast<unsigned char>(s[i]);
    const std::size_t n = std::min(charLen(first), s.size() - i);
    const std::string_view ch = s.substr(i, n);
    i += n;
    if (ch == "\n") {
      lines.push_back(std::move(cur));
      cur.clear();
      w = 0;
    } else {
      const float cw = charWidth(ch, size);
      if (w + cw > width && !cur.empty()) {
        lines.push_back(std::move(cur));
        cur.clear();
        w = 0;
        if (ch == " ") continue; // no space at the start of a line
      }
      cur += ch;
      w += cw;
    }
    if (lines.size() > maxLines) {
      cut = true;
      break;
    }
  }
  if (!cut && !cur.empty()) lines.push_back(std::move(cur));
  if (lines.size() > maxLines) {
    cut = true;
    lines.resize(maxLines);
  }
  if (cut) {
    auto &last = lines.back();
    while (!last.empty() && textWidth(last + "…", size) > width) popChar(last);
    last += "…";
  }
  return lines;
}

double niceStep(double range, double parts) {
  const double raw = range / parts;
  if (!(raw > 0) || !std::isfinite(raw)) return 1;
  const double p = std::pow(10.0, std::floor(std::log10(raw)));
  const double m = raw / p;
  return (m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10) * p;
}

std::string formatNumber(double v, double step, bool integer) {
  if (integer) return std::to_string(std::llround(v));
  const int decimals = std::clamp(int(std::ceil(-std::log10(step) - 1e-9)), 0, 4);
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
  std::string s = buf;
  if (s.find('.') != std::string::npos) {
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
  }
  if (s == "-0") s = "0";
  return s;
}

void Panel::setContent(std::vector<Tab> tabs, std::vector<Item> items) {
  mTabs = std::move(tabs);
  mItems = std::move(items);
  if (std::none_of(mTabs.begin(), mTabs.end(), [&](const Tab &t) { return t.id == mTab; }))
    mTab = mTabs.empty() ? std::string() : mTabs.front().id;
  if (editing()) {
    const Item *it = find(mEditKey);
    if (!it || (it->kind != Kind::Text && !isSlider(it->kind)) || it->tab != mTab) stopEdit();
  }
  if (!mDropKey.empty()) {
    const Item *it = find(mDropKey);
    if (!it || it->kind != Kind::Choice || it->tab != mTab) mDropKey.clear();
  }
}

void Panel::setOpen(bool open) {
  if (mOpen == open) return;
  mOpen = open;
  if (!open) {
    stopEdit();
    mDropKey.clear();
    mPointer = -1;
    mScrolling = mSliding = mHasDownArea = false;
    mSlideKey.clear();
  }
}

void Panel::setTab(std::string id) {
  if (id == mTab) return;
  stopEdit();
  mDropKey.clear();
  mTab = std::move(id);
}

const Item *Panel::find(std::string_view key) const {
  for (const auto &it : mItems)
    if (it.key == key) return &it;
  return nullptr;
}

bool Panel::shown(const Item &item) const {
  for (const auto &c : item.shownWhen) {
    const Item *o = find(c.key);
    const std::string &v = o ? o->value : std::string();
    const bool ok = c.op == Op::Truthy ? truthy(v) : c.op == Op::Equals ? v == c.value : v != c.value;
    if (!ok) return false;
  }
  return true;
}

std::vector<Change> Panel::takeChanges() { return std::exchange(mChanges, {}); }

bool Panel::takeLauncherMenu() { return std::exchange(mLauncherMenu, false); }

bool Panel::touch(int action, int pointerId, float x, float y) {
  if (!mOpen) return false;
  const int a = action & 0xff;
  const bool inside =
      x >= mPanel[0] && y >= mPanel[1] && x <= mPanel[0] + mPanel[2] && y <= mPanel[1] + mPanel[3];
  if (a == kDown || a == kPointerDown) {
    if (a == kPointerDown && mPointer >= 0) {
      // A second finger counts only when typing with two thumbs: the key held goes in now, the new one is followed.
      if (!mHasDownArea || mDownArea.hit != Hit::Key || mRepeated || mScrolling) return inside;
      const Area held = mDownArea;
      press(held, x);
    }
    mPointer = -1;
    const Area *hit = nullptr;
    for (auto it = mAreas.rbegin(); it != mAreas.rend(); ++it)
      if (it->contains(x, y)) {
        hit = &*it;
        break;
      }
    if (!mDropKey.empty() && (!hit || hit->hit != Hit::Popup)) {
      mDropKey.clear(); // a touch beside an open list only closes it
      return inside;
    }
    if (!inside && !hit) return false;
    mPointer = pointerId;
    mDownX = x;
    mDownY = mLastY = y;
    mDownTime = mNow;
    mScrolling = mSliding = mRepeated = false;
    mHasDownArea = hit != nullptr;
    if (hit) mDownArea = *hit;
    return true;
  }
  if (mPointer < 0 || pointerId != mPointer) return inside;
  if (a == kMove) {
    const float slop = 14 * mUnit, dx = x - mDownX, dy = y - mDownY;
    const bool inPopup = mHasDownArea && mDownArea.hit == Hit::Popup;
    if (!mScrolling && !mSliding && !mRepeated) {
      const bool inView = mDownX >= mView[0] && mDownY >= mView[1] && mDownX <= mView[0] + mView[2] + 30 * mUnit &&
                          mDownY <= mView[1] + mView[3];
      if (mHasDownArea && mDownArea.hit == Hit::Slider && std::abs(dx) > slop && std::abs(dx) > std::abs(dy)) {
        mSliding = true;
        mSlideKey = mDownArea.key;
      } else if (((inView && !editing()) || inPopup) && std::abs(dy) > slop) { // the keyboard does not scroll
        mScrolling = true;
        mLastY = mDownY + (dy > 0 ? slop : -slop); // what is past the slop scrolls
      }
    }
    if (mSliding) mSlideValue = sliderValue(mDownArea, x);
    if (mScrolling) {
      if (inPopup) {
        mDropScroll = std::clamp(mDropScroll + (mLastY - y), 0.0f, mDropMaxScroll);
      } else {
        float &s = mScroll[mTab];
        s = std::clamp(s + (mLastY - y), 0.0f, mMaxScroll);
      }
      mLastY = y;
    }
    return true;
  }
  if (a == kUp || a == kPointerUp || a == kCancel) {
    if (a != kCancel) {
      if (mSliding) {
        if (const Item *it = find(mSlideKey))
          change(mSlideKey, formatNumber(mSlideValue, sliderStep(*it, true), it->kind == Kind::SliderInt));
      } else if (!mScrolling && !mRepeated && mHasDownArea && mDownArea.contains(x, y, 24 * mUnit)) {
        const Area area = mDownArea;
        press(area, x);
      }
    }
    mPointer = -1;
    mScrolling = mSliding = mHasDownArea = mRepeated = false;
    mSlideKey.clear();
    return true;
  }
  return true;
}

bool Panel::textInput(std::string_view s) {
  if (!editing()) return false;
  for (std::size_t i = 0; i < s.size();) {
    const auto first = static_cast<unsigned char>(s[i]);
    const std::size_t n = std::min(charLen(first), s.size() - i);
    if (first == '\n' || first == '\r') {
      commitEdit();
      return true;
    }
    if (first >= 0x20 && mEditText.size() + n <= kMaxEdit) mEditText.append(s.substr(i, n));
    i += n;
  }
  return true;
}

bool Panel::key(int keyCode, unsigned int unicodeChar, bool down) {
  if (!editing()) return false;
  if (!down) return true;
  switch (keyCode) {
  case kKeyDel: popChar(mEditText); break;
  case kKeyEnter: commitEdit(); break;
  case kKeyBack:
  case kKeyEscape: stopEdit(); break;
  case 0: // text the launcher passes on as characters
    if (unicodeChar >= 0x20 && unicodeChar != 0x7F && mEditText.size() + 4 <= kMaxEdit)
      appendUtf8(mEditText, unicodeChar);
    break;
  default: break;
  }
  return true;
}

void Panel::change(const std::string &key, std::string value) {
  for (auto &it : mItems)
    if (it.key == key) it.value = value; // shown at once; the next content confirms it
  mChanges.push_back({key, std::move(value)});
}

void Panel::commitEdit() {
  if (!editing()) return;
  const std::string key = mEditKey, value = mEditText;
  stopEdit();
  change(key, value);
}

void Panel::stopEdit() {
  mEditKey.clear();
  mEditText.clear();
  mShift = false;
}

void Panel::typeKey(const Area &a) {
  if (!editing()) return;
  if (a.arg == kArgShift) {
    mShift = !mShift;
  } else if (a.arg == kArgErase) {
    popChar(mEditText);
  } else {
    std::string s = a.key;
    if (mShift)
      for (char &c : s)
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (mEditText.size() + s.size() <= kMaxEdit) mEditText += s;
  }
}

double Panel::sliderStep(const Item &it, bool fine) const {
  if (it.kind != Kind::SliderFloat) return 1;
  const double lo = number(it.min).value_or(0), hi = number(it.max).value_or(1);
  return niceStep(hi - lo, fine ? 100 : 20);
}

double Panel::sliderValue(const Area &a, float x) const {
  const Item *it = find(a.key);
  if (!it) return 0;
  const double lo = number(it->min).value_or(0), hi = number(it->max).value_or(1);
  const double t = a.x1 > a.x0 ? std::clamp(double(x - a.x0) / double(a.x1 - a.x0), 0.0, 1.0) : 0.0;
  const double step = sliderStep(*it, true);
  const double v = lo + std::round((hi - lo) * t / step) * step;
  return std::clamp(v, std::min(lo, hi), std::max(lo, hi));
}

void Panel::press(const Area &a, float x) {
  switch (a.hit) {
  case Hit::Tab: setTab(a.key); break;
  case Hit::Close: setOpen(false); break;
  case Hit::Launcher:
    mLauncherMenu = true;
    setOpen(false);
    break;
  case Hit::Toggle:
    if (const Item *it = find(a.key)) change(a.key, truthy(it->value) ? "false" : "true");
    break;
  case Hit::Button: mChanges.push_back({a.key, ""}); break;
  case Hit::Option: change(a.key, std::to_string(a.arg)); break;
  case Hit::Dropdown:
    mDropKey = mDropKey == a.key ? std::string() : a.key;
    mDropScroll = 0;
    if (const Item *it = find(a.key); it && !mDropKey.empty()) // start with the chosen one in view
      mDropScroll = 54 * mUnit * float(std::max(0, std::atoi(it->value.c_str()) - 2));
    break;
  case Hit::Popup:
    change(a.key, std::to_string(a.arg));
    mDropKey.clear();
    break;
  case Hit::Slider:
    if (const Item *it = find(a.key))
      change(a.key, formatNumber(sliderValue(a, x), sliderStep(*it, true), it->kind == Kind::SliderInt));
    break;
  case Hit::Minus:
  case Hit::Plus: {
    const Item *it = find(a.key);
    if (!it) break;
    const int sign = a.hit == Hit::Plus ? 1 : -1;
    if (it->kind == Kind::Text) {
      if (const auto v = number(it->value)) change(a.key, std::to_string(std::llround(*v) + sign));
      break;
    }
    const double lo = number(it->min).value_or(0), hi = number(it->max).value_or(1);
    const double step = sliderStep(*it, false), fine = sliderStep(*it, true);
    double v = number(it->value).value_or(lo);
    const double snapped = std::round(v / step) * step;
    v = std::abs(snapped - v) < fine * 0.01 ? snapped + sign * step
                                             : (sign > 0 ? std::ceil(v / step) : std::floor(v / step)) * step;
    v = std::clamp(v, std::min(lo, hi), std::max(lo, hi));
    change(a.key, formatNumber(v, fine, it->kind == Kind::SliderInt));
    break;
  }
  case Hit::Field:
    if (mEditKey != a.key) {
      const Item *it = find(a.key);
      mEditKey = a.key;
      mEditText = it ? it->value : std::string();
    }
    break;
  case Hit::EditOk: commitEdit(); break;
  case Hit::EditCancel: stopEdit(); break;
  case Hit::EditClear: mEditText.clear(); break;
  case Hit::Key: typeKey(a); break;
  }
}

bool Panel::pressed(Hit hit, const std::string &key, int arg) const {
  return mPointer >= 0 && mHasDownArea && !mScrolling && !mSliding && mDownArea.hit == hit && mDownArea.key == key &&
         mDownArea.arg == arg;
}

/** − value + : the value box is typed into when tapped. */
void Panel::stepper(std::vector<Draw> &out, std::vector<Area> &areas, const Item &it, float x, float y,
                    const std::string &value) {
  const float u = mUnit, bw = 54 * u, vw = 112 * u, h = 50 * u, g = 8 * u, s = 9 * u;
  rect(out, x, y, bw, h, pressed(Hit::Minus, it.key) ? kCtlDown : kCtl, 10 * u);
  line(out, x + bw / 2 - s, y + h / 2, x + bw / 2 + s, y + h / 2, kText, 2.4f * u);
  areas.push_back({x, y, bw, h, Hit::Minus, it.key});
  const float vx = x + bw + g, px = vx + vw + g;
  const bool edit = mEditKey == it.key;
  framed(out, vx, y, vw, h, kBox, edit ? kAccent : kBoxBorder, 10 * u, (edit ? 2.2f : 1.2f) * u);
  const float fs = 23 * u;
  label(out, vx, y, vw, h, edit ? tail(mEditText + "|", fs, vw - 16 * u) : value, kText, fs);
  areas.push_back({vx, y, vw, h, Hit::Field, it.key});
  rect(out, px, y, bw, h, pressed(Hit::Plus, it.key) ? kCtlDown : kCtl, 10 * u);
  line(out, px + bw / 2 - s, y + h / 2, px + bw / 2 + s, y + h / 2, kText, 2.4f * u);
  line(out, px + bw / 2, y + h / 2 - s, px + bw / 2, y + h / 2 + s, kText, 2.4f * u);
  areas.push_back({px, y, bw, h, Hit::Plus, it.key});
}

/** One setting in a card: the title (and its notes) on the left, the control on the right. Returns its height. */
float Panel::layoutRow(std::vector<Draw> &out, std::vector<Area> &areas, const Item &it, float x, float y, float w) {
  const float u = mUnit, pad = 24 * u, vpad = 14 * u, ts = 24 * u, hs = 19 * u, hl = 26 * u, ch = 50 * u;
  const float left = x + pad, right = x + w - pad, room = right - left;
  if (it.kind == Kind::Button) { // a button with notes under it
    const float bw = std::min(textWidth(it.title, 22 * u) + 48 * u, room);
    const auto lines = wrapText(it.hint, hs, room, 5);
    const float h = vpad + ch + 8 * u + float(lines.size()) * hl + vpad;
    rect(out, left, y + vpad, bw, ch, pressed(Hit::Button, it.key) ? kCtlDown : kCtl, 10 * u);
    label(out, left, y + vpad, bw, ch, it.title, kText, 22 * u);
    areas.push_back({left, y + vpad, bw, ch, Hit::Button, it.key});
    float b = y + vpad + ch + 8 * u + hl * 0.72f;
    for (const auto &l : lines) {
      text(out, left, b, l, kDim, hs);
      b += hl;
    }
    return h;
  }

  // The control's size.
  float cw = 0, cht = ch;
  bool segmented = false;
  std::string current;
  if (it.kind == Kind::Choice) {
    const int sel = std::atoi(it.value.c_str());
    if (sel >= 0 && std::size_t(sel) < it.options.size()) current = it.options[std::size_t(sel)];
    float seg = 8 * u;
    for (const auto &o : it.options) seg += textWidth(o, 21 * u) + 36 * u;
    segmented = it.options.size() >= 2 && it.options.size() <= 4 && seg <= room * 0.56f;
    cw = segmented ? seg : std::clamp(textWidth(current, 22 * u) + 80 * u, 150 * u, room * 0.5f);
  }
  const bool numericText = it.kind == Kind::Text && isInteger(it.value);
  switch (it.kind) {
  case Kind::Toggle:
    cw = 34 * u;
    cht = 34 * u;
    break;
  case Kind::SliderInt:
  case Kind::SliderFloat: cw = 2 * 54 * u + 112 * u + 16 * u; break;
  case Kind::Text: cw = numericText ? 2 * 54 * u + 112 * u + 16 * u : std::min(room * 0.5f, 520 * u); break;
  default: break;
  }
  const float titleRoom = room - cw - 24 * u;
  const auto lines = wrapText(it.hint, hs, titleRoom, 5);
  const float block = 30 * u + float(lines.size()) * hl;
  const float extra = isSlider(it.kind) ? 44 * u : 0; // the track under a slider
  const float main = std::max({cht, block, 40 * u}) + 2 * vpad;
  const float h = main + extra;
  if (it.kind == Kind::Toggle && pressed(Hit::Toggle, it.key)) rect(out, x + 2 * u, y, w - 4 * u, h, kRowDown, 10 * u);
  const float tb = lines.empty() ? y + main / 2 + ts * 0.36f : y + (main - block) / 2 + ts * 0.85f;
  text(out, left, tb, firstLine(it.title, ts, titleRoom), kText, ts);
  float b = tb + hl * 1.1f;
  for (const auto &l : lines) {
    text(out, left, b, l, kDim, hs);
    b += hl;
  }
  const float cx = right - cw, cy = y + (main - cht) / 2;
  switch (it.kind) {
  case Kind::Toggle:
    checkBox(out, cx, cy, cw, truthy(it.value), u);
    areas.push_back({x, y, w, h, Hit::Toggle, it.key});
    break;
  case Kind::Choice:
    if (segmented) {
      framed(out, cx, cy, cw, cht, kBox, kBoxBorder, 11 * u, 1.2f * u);
      float sx = cx + 4 * u;
      for (std::size_t i = 0; i < it.options.size(); i++) {
        const float sw = textWidth(it.options[i], 21 * u) + 36 * u;
        const bool on = it.value == std::to_string(i);
        if (on || pressed(Hit::Option, it.key, int(i)))
          rect(out, sx, cy + 4 * u, sw, cht - 8 * u, on ? kSegOn : kRowDown, 8 * u);
        label(out, sx, cy, sw, cht, it.options[i], on ? kText : kDim, 21 * u);
        areas.push_back({sx, cy, sw, cht, Hit::Option, it.key, int(i)});
        sx += sw;
      }
    } else {
      const bool open = mDropKey == it.key;
      rect(out, cx, cy, cw, cht, open || pressed(Hit::Dropdown, it.key) ? kCtlDown : kCtl, 10 * u);
      const float fs = 22 * u;
      text(out, cx + 18 * u, cy + cht / 2 + fs * 0.36f, firstLine(current, fs, cw - 62 * u), kText, fs);
      const float tx = cx + cw - 26 * u, ty = cy + cht / 2;
      if (open)
        triangle(out, tx - 8 * u, ty + 5 * u, tx + 8 * u, ty + 5 * u, tx, ty - 5 * u, kText);
      else
        triangle(out, tx - 8 * u, ty - 5 * u, tx + 8 * u, ty - 5 * u, tx, ty + 5 * u, kText);
      areas.push_back({cx, cy, cw, cht, Hit::Dropdown, it.key});
      if (open) {
        mDropAnchor[0] = cx;
        mDropAnchor[1] = cy;
        mDropAnchor[2] = cw;
        mDropAnchor[3] = cht;
        mDropAnchorSeen = cy >= mView[1] && cy + cht <= mView[1] + mView[3];
      }
    }
    break;
  case Kind::SliderInt:
  case Kind::SliderFloat: {
    const bool integer = it.kind == Kind::SliderInt;
    const double lo = number(it.min).value_or(0), hi = number(it.max).value_or(1);
    double v = number(it.value).value_or(lo);
    if (mSliding && mSlideKey == it.key) v = mSlideValue;
    stepper(out, areas, it, cx, cy, formatNumber(v, sliderStep(it, true), integer));
    const float x0 = left + 10 * u, x1 = right - 10 * u, mid = y + main + extra / 2 - 8 * u;
    const float t = hi != lo ? float(std::clamp((v - lo) / (hi - lo), 0.0, 1.0)) : 0.0f, kd = 26 * u;
    rect(out, x0, mid - 3 * u, x1 - x0, 6 * u, kCtl, 3 * u);
    if (t > 0) rect(out, x0, mid - 3 * u, (x1 - x0) * t, 6 * u, kAccent, 3 * u);
    rect(out, x0 + (x1 - x0) * t - kd / 2, mid - kd / 2, kd, kd, kWhite, kd / 2);
    Area track{x0 - 16 * u, mid - 22 * u, x1 - x0 + 32 * u, 44 * u, Hit::Slider, it.key};
    track.x0 = x0;
    track.x1 = x1;
    areas.push_back(track);
    break;
  }
  case Kind::Text:
    if (numericText) {
      stepper(out, areas, it, cx, cy, it.value);
    } else {
      const bool edit = mEditKey == it.key;
      const float fs = 22 * u;
      framed(out, cx, cy, cw, cht, kBox, edit ? kAccent : kBoxBorder, 10 * u, (edit ? 2.2f : 1.2f) * u);
      const std::string shownText = edit ? tail(mEditText + "|", fs, cw - 32 * u) : firstLine(it.value, fs, cw - 32 * u);
      text(out, cx + 16 * u, cy + cht / 2 + fs * 0.36f, shownText, kText, fs);
      areas.push_back({cx, cy, cw, cht, Hit::Field, it.key});
    }
    break;
  default: break;
  }
  return h;
}

float Panel::layoutContent(std::vector<Draw> &out, std::vector<Area> &areas, float top) {
  const float u = mUnit, x = mView[0], w = mView[2];
  float y = top;
  for (const auto &t : mTabs)
    if (t.id == mTab && !t.description.empty()) {
      for (auto &l : wrapText(t.description, 20 * u, w - 8 * u, 4)) {
        text(out, x + 4 * u, y + 21 * u, std::move(l), kDim, 20 * u);
        y += 29 * u;
      }
      y += 10 * u;
    }
  std::vector<const Item *> shownItems;
  for (const auto &it : mItems)
    if (it.tab == mTab && shown(it)) shownItems.push_back(&it);
  if (shownItems.empty()) {
    text(out, x + 4 * u, y + 30 * u, "这一页现在没有要设置的", kDim, 22 * u);
    return y + 50 * u - top;
  }
  mDropAnchorSeen = false;
  for (std::size_t i = 0; i < shownItems.size();) {
    std::size_t j = i;
    while (j < shownItems.size() && shownItems[j]->section == shownItems[i]->section) j++;
    // The section's name over a card holding its settings, one row each.
    text(out, x + 4 * u, y + 22 * u, shownItems[i]->section, kLabel, 20 * u);
    y += 36 * u;
    const float cardTop = y;
    std::vector<Draw> rows;
    float ry = y;
    for (std::size_t k = i; k < j;) {
      if (k > i) line(rows, x + 24 * u, ry, x + w - 24 * u, ry, kLine, 1.2f * u);
      const Item &it = *shownItems[k];
      if (it.kind == Kind::Button && it.hint.empty()) { // buttons without notes side by side
        const float bh = 50 * u, left = x + 24 * u, right = x + w - 24 * u;
        float bx = left, by = ry + 14 * u;
        for (; k < j && shownItems[k]->kind == Kind::Button && shownItems[k]->hint.empty(); k++) {
          const Item &b = *shownItems[k];
          const float bw = std::min(textWidth(b.title, 22 * u) + 48 * u, right - left);
          if (bx + bw > right && bx > left) {
            bx = left;
            by += bh + 10 * u;
          }
          rect(rows, bx, by, bw, bh, pressed(Hit::Button, b.key) ? kCtlDown : kCtl, 10 * u);
          label(rows, bx, by, bw, bh, b.title, kText, 22 * u);
          areas.push_back({bx, by, bw, bh, Hit::Button, b.key});
          bx += bw + 12 * u;
        }
        ry = by + bh + 14 * u;
        continue;
      }
      ry += layoutRow(rows, areas, it, x, ry, w);
      k++;
    }
    framed(out, x, cardTop, w, ry - cardTop, kCard, kCardBorder, 14 * u, 1.2f * u);
    for (auto &d : rows) out.push_back(std::move(d));
    y = ry + 22 * u;
    i = j;
  }
  return y - top;
}

/** The open drop-down list, under (or over) its button; scrolls when long. */
void Panel::layoutPopup(std::vector<Draw> &out) {
  const Item *it = mDropKey.empty() ? nullptr : find(mDropKey);
  if (!it || !mDropAnchorSeen || it->options.empty()) {
    mDropKey.clear();
    return;
  }
  const float u = mUnit, rh = 54 * u, fs = 22 * u;
  const float ax = mDropAnchor[0], ay = mDropAnchor[1], aw = mDropAnchor[2], ah = mDropAnchor[3];
  float pw = aw;
  for (const auto &o : it->options) pw = std::max(pw, textWidth(o, fs) + 76 * u);
  pw = std::min(pw, mView[2]);
  const float px = std::clamp(ax + aw - pw, mView[0], mView[0] + mView[2] - pw);
  const float top = mPanel[1] + 16 * u, bottom = mPanel[1] + mPanel[3] - 16 * u;
  const float below = bottom - (ay + ah + 6 * u), above = ay - 6 * u - top;
  const float full = float(it->options.size()) * rh + 12 * u;
  const bool down = below >= std::min(full, 330 * u) || below >= above;
  const float ph = std::max(rh + 12 * u, std::min(full, down ? below : above));
  const float py = down ? ay + ah + 6 * u : ay - 6 * u - ph;
  mDropMaxScroll = std::max(0.0f, full - ph);
  mDropScroll = std::clamp(mDropScroll, 0.0f, mDropMaxScroll);
  rect(out, px - 6 * u, py - 2 * u, pw + 12 * u, ph + 12 * u, kShade, 16 * u);
  framed(out, px, py, pw, ph, kPopup, kPopupBorder, 12 * u, 1.2f * u);
  const int sel = std::atoi(it->value.c_str());
  for (std::size_t i = 0; i < it->options.size(); i++) {
    const float oy = py + 6 * u + float(i) * rh - mDropScroll;
    if (oy < py + 2 * u || oy + rh > py + ph - 2 * u) continue;
    const bool on = int(i) == sel;
    if (pressed(Hit::Popup, it->key, int(i))) rect(out, px + 6 * u, oy, pw - 12 * u, rh, kCtlDown, 8 * u);
    text(out, px + 20 * u, oy + rh / 2 + fs * 0.36f, firstLine(it->options[i], fs, pw - 70 * u), on ? kAccent : kText,
         fs);
    if (on) {
      const float cx = px + pw - 36 * u, cy = oy + rh / 2;
      line(out, cx - 9 * u, cy, cx - 3 * u, cy + 7 * u, kAccent, 3 * u);
      line(out, cx - 3 * u, cy + 7 * u, cx + 10 * u, cy - 8 * u, kAccent, 3 * u);
    }
    mAreas.push_back({px, oy, pw, rh, Hit::Popup, it->key, int(i)});
  }
  if (mDropMaxScroll > 0) {
    const float thumb = std::max(30 * u, ph * ph / full);
    rect(out, px + pw - 9 * u, py + (ph - thumb) * mDropScroll / mDropMaxScroll, 4 * u, thumb, kBar, 2 * u);
  }
}

/** While a value is typed: what is typed and its buttons at the top, over the keyboard. */
void Panel::layoutEditBar(std::vector<Draw> &out, float x, float y, float w, float h) {
  const Item *it = find(mEditKey);
  if (!it) return;
  const float u = mUnit, bh = h - 20 * u, by = y + 10 * u, g = 10 * u, bw = 100 * u;
  framed(out, x, y, w, h, kCard, kAccent, 12 * u, 1.6f * u);
  const float fs = 22 * u;
  const float titleW = std::min(textWidth(it->title, fs), 240 * u);
  text(out, x + 18 * u, by + bh / 2 + fs * 0.36f, firstLine(it->title, fs, titleW), kDim, fs);
  const float bx0 = x + w - 12 * u - 3 * bw - 2 * g;
  const float fx = x + 18 * u + titleW + 16 * u, fw = std::max(60 * u, bx0 - g - fx);
  framed(out, fx, by, fw, bh, kBox, kBoxBorder, 10 * u, 1.2f * u);
  text(out, fx + 14 * u, by + bh / 2 + fs * 0.36f, tail(mEditText + "|", fs, fw - 28 * u), kWhite, fs);
  static constexpr const char *kLabels[] = {"清空", "取消", "确定"};
  static constexpr Hit kHits[] = {Hit::EditClear, Hit::EditCancel, Hit::EditOk};
  for (int i = 0; i < 3; i++) {
    const float bx = bx0 + float(i) * (bw + g);
    rect(out, bx, by, bw, bh, i == 2 ? kAccent : pressed(kHits[i], mEditKey) ? kCtlDown : kCtl, 10 * u);
    label(out, bx, by, bw, bh, kLabels[i], kText, 21 * u);
    mAreas.push_back({bx, by, bw, bh, kHits[i], mEditKey});
  }
}

/** The panel's own keyboard: common words (there is no Chinese input of its own), digits, letters, a few signs. */
void Panel::layoutKeyboard(std::vector<Draw> &out, float x, float y, float w, float h) {
  const float u = mUnit, g = 10 * u, kw = (w - 9 * g) / 10;
  const float kh = std::max(24 * u, std::min(kw * 0.78f, (h - 4 * u - 5 * g) / 6));
  const float fs = std::min(kh * 0.42f, 30 * u);
  const auto keyBox = [&](float kx, float ky, float kwid, const std::string &type, int arg, bool lit) {
    rect(out, kx, ky, kwid, kh, lit ? kAccent : pressed(Hit::Key, type, arg) ? kCtlDown : kCtl, 10 * u);
    mAreas.push_back({kx, ky, kwid, kh, Hit::Key, type, arg});
  };
  float ky = y + 4 * u;
  // Words, as wide as they need, while they fit.
  static constexpr const char *kWords[] = {"选区", "结构", "建筑", "房子", "机器", "农场", "刷怪塔",
                                           "仓库", "红石", "自动", "备份",  "新"};
  float kx = x;
  for (const char *word : kWords) {
    const float cw = std::max(kw, textWidth(word, fs) + 44 * u);
    if (kx + cw > x + w + 0.5f) break;
    framed(out, kx, ky, cw, kh, pressed(Hit::Key, word) ? kCtlDown : kBox, kBoxBorder, 10 * u, 1.2f * u);
    label(out, kx, ky, cw, kh, word, kText, fs);
    mAreas.push_back({kx, ky, cw, kh, Hit::Key, word, kArgText});
    kx += cw + g;
  }
  const auto row = [&](std::string_view keys, float from) {
    ky += kh + g;
    for (std::size_t i = 0; i < keys.size(); i++) {
      const float kx2 = from + float(i) * (kw + g);
      std::string s(1, keys[i]);
      keyBox(kx2, ky, kw, s, kArgText, false);
      if (mShift && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 'a' + 'A');
      label(out, kx2, ky, kw, kh, s, kText, fs);
    }
  };
  row("1234567890", x);
  row("qwertyuiop", x);
  row("asdfghjkl", x + (kw + g) / 2);
  // Capitals, z…m, erase.
  const float wide = kw * 1.5f + g / 2, s = std::min(kh, wide) * 0.2f;
  row("zxcvbnm", x + wide + g);
  keyBox(x, ky, wide, "shift", kArgShift, mShift);
  float cx = x + wide / 2, cy = ky + kh / 2;
  line(out, cx, cy - s * 1.2f, cx - s * 1.1f, cy, kText, 2.4f * u);
  line(out, cx, cy - s * 1.2f, cx + s * 1.1f, cy, kText, 2.4f * u);
  line(out, cx, cy - s * 1.2f, cx, cy + s * 1.2f, kText, 2.4f * u);
  const float ex = x + w - wide;
  keyBox(ex, ky, wide, "erase", kArgErase, false);
  cx = ex + wide / 2;
  const float l = cx - s * 1.6f, m = cx - s * 0.7f, r = cx + s * 1.5f, t = cy - s, b = cy + s;
  line(out, l, cy, m, t, kText, 2.2f * u);
  line(out, m, t, r, t, kText, 2.2f * u);
  line(out, r, t, r, b, kText, 2.2f * u);
  line(out, r, b, m, b, kText, 2.2f * u);
  line(out, m, b, l, cy, kText, 2.2f * u);
  const float xc = (m + r) / 2 + s * 0.1f, xs = s * 0.42f;
  line(out, xc - xs, cy - xs, xc + xs, cy + xs, kText, 2.2f * u);
  line(out, xc - xs, cy + xs, xc + xs, cy - xs, kText, 2.2f * u);
  // Signs and the space bar.
  row("-_.", x);
  const float sx = x + 3 * (kw + g), spw = 4 * kw + 3 * g;
  keyBox(sx, ky, spw, " ", kArgText, false);
  label(out, sx, ky, spw, kh, "空格", kDim, fs * 0.9f);
  ky -= kh + g;
  row("()#", sx + spw + g);
}

void Panel::setScale(float scale) { mScale = std::isfinite(scale) ? std::clamp(scale, 0.4f, 2.0f) : 1.0f; }

std::vector<Draw> Panel::frame(float W, float H, double now) {
  std::vector<Draw> out;
  mNow = now;
  mAreas.clear();
  if (!mOpen || W <= 0 || H <= 0) return out;
  // Holding − or + steps on, and holding the keyboard's erase key erases on.
  if (mPointer >= 0 && mHasDownArea && !mScrolling && !mSliding &&
      (mDownArea.hit == Hit::Minus || mDownArea.hit == Hit::Plus ||
       (mDownArea.hit == Hit::Key && mDownArea.arg == kArgErase)) &&
      now - mDownTime > 0.45) {
    if (!mRepeated) mNextRepeat = now;
    for (int n = 0; now >= mNextRepeat && n < 4; n++) {
      const Area area = mDownArea;
      press(area, 0);
      mNextRepeat += 0.08;
      mRepeated = true;
    }
    if (now >= mNextRepeat) mNextRepeat = now + 0.08;
  }

  // A window over the game, not the whole screen: at most 86 % wide and 88 % high, smaller on big screens.
  const float u = mUnit = std::clamp(std::min(H / 1080.0f, W / 1700.0f) * 0.82f * mScale, 0.4f, 2.5f);
  const float pw = std::min(W * 0.86f, 1500 * u), ph = std::min(H * 0.88f, 1000 * u);
  const float px = (W - pw) / 2, py = (H - ph) / 2;
  mPanel[0] = px;
  mPanel[1] = py;
  mPanel[2] = pw;
  mPanel[3] = ph;
  rect(out, px, py, pw, ph, kBg, 24 * u);

  // Left: the name, the pages, the launcher's menu at the bottom.
  const float sw = std::clamp(pw * 0.17f, 250 * u, 330 * u);
  const float ts = 32 * u;
  text(out, px + 30 * u, py + 62 * u, mTitle, kText, ts);
  text(out, px + 30 * u + textWidth(mTitle, ts) + 12 * u, py + 62 * u, mSubtitle, kDim, 19 * u);
  const float lbh = 50 * u, lby = py + ph - 20 * u - lbh;
  const float ty0 = py + 100 * u;
  const float th =
      mTabs.empty() ? 0 : std::clamp((lby - 14 * u - ty0) / float(mTabs.size()), 30 * u, 70 * u);
  for (std::size_t i = 0; i < mTabs.size(); i++) {
    const auto &t = mTabs[i];
    const float ty = ty0 + float(i) * th;
    const bool on = t.id == mTab;
    if (on || pressed(Hit::Tab, t.id)) rect(out, px + 20 * u, ty + 3 * u, sw - 40 * u, th - 6 * u, on ? kTabOn : kTabDown, 12 * u);
    if (on) rect(out, px + 26 * u, ty + th * 0.3f, 4 * u, th * 0.4f, kAccent, 2 * u);
    const float fs = std::min(24 * u, th * 0.44f);
    text(out, px + 42 * u, ty + th / 2 + fs * 0.36f, firstLine(t.title, fs, sw - 70 * u), on ? kText : kDim, fs);
    mAreas.push_back({px + 10 * u, ty, sw - 20 * u, th, Hit::Tab, t.id});
  }
  rect(out, px + 20 * u, lby, sw - 40 * u, lbh, pressed(Hit::Launcher, "") ? kCtlDown : kCtl, 10 * u);
  label(out, px + 20 * u, lby, sw - 40 * u, lbh, "启动器菜单", kDim, 20 * u);
  mAreas.push_back({px + 20 * u, lby, sw - 40 * u, lbh, Hit::Launcher, ""});
  line(out, px + sw, py, px + sw, py + ph, kLine, 1.5f * u);

  // Top right: the page's name and the close cross.
  const float hh = 92 * u;
  std::string tabTitle;
  for (const auto &t : mTabs)
    if (t.id == mTab) tabTitle = t.title;
  const float cs = 64 * u, cx = px + pw - 24 * u - cs, cy = py + (hh - cs) / 2;
  text(out, px + sw + 40 * u, py + hh / 2 + 30 * u * 0.36f, firstLine(tabTitle, 30 * u, cx - px - sw - 60 * u), kText,
       30 * u);
  if (pressed(Hit::Close, "")) rect(out, cx, cy, cs, cs, kCtl, cs / 2);
  const float k = 13 * u, mx = cx + cs / 2, my = cy + cs / 2;
  line(out, mx - k, my - k, mx + k, my + k, kText, 2.6f * u);
  line(out, mx - k, my + k, mx + k, my - k, kText, 2.6f * u);
  mAreas.push_back({cx, cy, cs, cs, Hit::Close, ""});
  line(out, px + sw, py + hh, px + pw, py + hh, kLine, 1.5f * u);

  // The page, scrolled; whatever leaves the viewport is not drawn. Typing puts its bar on top and the panel's
  // keyboard in the page's place (no system keyboard over the game).
  const float barH = editing() ? 76 * u : 0;
  mView[0] = px + sw + 40 * u;
  mView[1] = py + hh + 16 * u + (barH > 0 ? barH + 12 * u : 0);
  mView[2] = pw - sw - 80 * u;
  mView[3] = py + ph - 16 * u - mView[1];
  if (editing()) {
    layoutEditBar(out, mView[0], py + hh + 14 * u, mView[2], barH);
    layoutKeyboard(out, mView[0], mView[1], mView[2], mView[3]);
    layoutPopup(out);
    return out;
  }
  float &scroll = mScroll[mTab];
  std::vector<Draw> body;
  std::vector<Area> areas;
  float contentH = layoutContent(body, areas, mView[1] + 4 * u - scroll);
  mMaxScroll = std::max(0.0f, contentH + 8 * u - mView[3]);
  if (scroll > mMaxScroll || scroll < 0) {
    scroll = std::clamp(scroll, 0.0f, mMaxScroll);
    body.clear();
    areas.clear();
    contentH = layoutContent(body, areas, mView[1] + 4 * u - scroll);
  }
  const float top = mView[1], bottom = mView[1] + mView[3];
  for (auto &d : body) {
    float a = d.y, b = d.y + d.h;
    if (d.type == Shape::Text) {
      a = d.y - d.size * 0.9f;
      b = d.y + d.size * 0.25f;
    } else if (d.type == Shape::Line) {
      a = std::min(d.y, d.y + d.h);
      b = std::max(d.y, d.y + d.h);
    } else if (d.type == Shape::Triangle) {
      a = std::min({d.y, d.h, d.y3});
      b = std::max({d.y, d.h, d.y3});
    }
    if (d.type == Shape::RectFilled && d.h > 120 * u && b > top && a < bottom) { // a card: cut at the edges
      d.y = std::max(a, top);
      d.h = std::min(b, bottom) - d.y;
      out.push_back(std::move(d));
    } else if (a >= top - 0.5f && b <= bottom + 0.5f) {
      out.push_back(std::move(d));
    }
  }
  for (auto &ar : areas) {
    const float a = std::max(ar.y, top), b = std::min(ar.y + ar.h, bottom);
    if (b - a < 4 * u) continue;
    ar.h = b - a;
    ar.y = a;
    mAreas.push_back(std::move(ar));
  }
  if (mMaxScroll > 0) {
    const float vh = mView[3], thumb = std::max(40 * u, vh * vh / (vh + mMaxScroll));
    rect(out, px + pw - 18 * u, top + (vh - thumb) * scroll / mMaxScroll, 5 * u, thumb, kBar, 2.5f * u);
  }
  layoutPopup(out);
  return out;
}

std::vector<HitBox> Panel::hitBoxes() const {
  static constexpr const char *kNames[] = {"tab",    "close",  "launcher", "toggle", "button", "option",
                                           "dropdown", "popup", "slider",  "minus",  "plus",   "field",
                                           "ok",     "cancel", "clear",    "key"};
  std::vector<HitBox> out;
  for (const auto &a : mAreas) out.push_back({kNames[int(a.hit)], a.key, a.arg, a.x, a.y, a.w, a.h});
  return out;
}

// ---- the floating buttons ----

namespace {

/** The ball's grass block, in the ball's own 100×100 picture (the circle: centre 50, 50, radius 46). */
struct BallPoly {
  std::uint32_t color;
  float pts[8];
};
constexpr BallPoly kBallPolys[] = {
    {0xFF79C05Au, {50, 23, 75, 36.5f, 50, 50, 25, 36.5f}},         // top
    {0xFF8F5F3Fu, {25, 36.5f, 50, 50, 50, 78, 25, 64.5f}},         // left
    {0xFF6C4630u, {50, 50, 75, 36.5f, 75, 64.5f, 50, 78}},         // right
    {0xFF5DA03Eu, {25.6f, 37.4f, 50, 50.6f, 50, 58, 25.6f, 44.8f}}, // grass down the sides
    {0xFF4A8530u, {50, 50.6f, 74.4f, 37.4f, 74.4f, 44.8f, 50, 58}},
    {0xFF5DA03Eu, {25.6f, 44.8f, 29, 46.6f, 29, 49.5f, 25.6f, 47.7f}},
    {0xFF5DA03Eu, {36, 50.4f, 39.4f, 52.2f, 39.4f, 55.6f, 36, 53.8f}},
    {0xFF4A8530u, {58, 53.7f, 61.4f, 51.9f, 61.4f, 55.3f, 58, 57.1f}},
    {0xFF4A8530u, {68, 48.3f, 71.4f, 46.5f, 71.4f, 49.2f, 68, 51}},
    {0xFFA8D98Cu, {44, 29, 47.5f, 30.9f, 44, 32.8f, 40.5f, 30.9f}}, // light spots on the top
    {0xFFA8D98Cu, {58, 34, 61.5f, 35.9f, 58, 37.8f, 54.5f, 35.9f}},
    {0xFFA8D98Cu, {36, 38, 39.5f, 39.9f, 36, 41.8f, 32.5f, 39.9f}},
    {0xFFA8D98Cu, {52, 42, 55.5f, 43.9f, 52, 45.8f, 48.5f, 43.9f}},
    {0xFF7A4F33u, {31, 56, 34, 57.6f, 34, 60.6f, 31, 59}}, // spots in the dirt
    {0xFF7A4F33u, {41, 63, 44, 64.6f, 44, 67.6f, 41, 66}},
    {0xFF573826u, {62, 63, 65, 61.4f, 65, 64.4f, 62, 66}},
    {0xFF573826u, {55, 69, 58, 67.4f, 58, 70.4f, 55, 72}},
};
constexpr float kBallEdges[][4] = {{50, 23, 75, 36.5f},   {75, 36.5f, 75, 64.5f}, {75, 64.5f, 50, 78},
                                   {50, 78, 25, 64.5f},   {25, 64.5f, 25, 36.5f}, {25, 36.5f, 50, 23},
                                   {25, 36.5f, 50, 50},   {75, 36.5f, 50, 50},    {50, 50, 50, 78}};

void drawBall(std::vector<Draw> &out, float cx, float cy, float d, bool down) {
  const float r = d / 2;
  rect(out, cx - r, cy - r + d * 0.03f, d, d, 0x38000000u, r); // shadow
  rect(out, cx - r, cy - r, d, d, 0xFFD9DEE3u, r);
  const float b = std::max(1.0f, d * 0.02f);
  rect(out, cx - r + b, cy - r + b, d - 2 * b, d - 2 * b, down ? 0xFFE9ECEFu : kWhite, r - b);
  const float k = r / 46;
  const auto X = [&](float v) { return cx + (v - 50) * k; };
  const auto Y = [&](float v) { return cy + (v - 50) * k; };
  for (const auto &p : kBallPolys) {
    triangle(out, X(p.pts[0]), Y(p.pts[1]), X(p.pts[2]), Y(p.pts[3]), X(p.pts[4]), Y(p.pts[5]), p.color);
    triangle(out, X(p.pts[0]), Y(p.pts[1]), X(p.pts[4]), Y(p.pts[5]), X(p.pts[6]), Y(p.pts[7]), p.color);
  }
  for (const auto &e : kBallEdges) line(out, X(e[0]), Y(e[1]), X(e[2]), Y(e[3]), 0xFF2B2B2Bu, std::max(1.0f, 1.2f * k));
}

} // namespace

void Floaters::setScale(float scale) { mScale = std::isfinite(scale) ? std::clamp(scale, 0.4f, 2.5f) : 1.0f; }

float Floaters::ballSize(float W, float H) const {
  return std::clamp(std::min(W, H) * 0.058f * mScale, 32.0f, 260.0f);
}

float Floaters::switchHeight(float W, float H) const {
  return std::clamp(std::min(W, H) * 0.05f * mScale, 30.0f, 200.0f);
}

void Floaters::clampPlace(Floater &f) const {
  if (!(mW > 0) || !(mH > 0)) return;
  const float hw = (f.ball ? ballSize(mW, mH) : switchHeight(mW, mH) * 1.75f) / 2;
  const float hh = (f.ball ? ballSize(mW, mH) : switchHeight(mW, mH)) / 2;
  f.fx = std::clamp(f.fx, std::min(0.5f, hw / mW), std::max(0.5f, 1 - hw / mW));
  f.fy = std::clamp(f.fy, std::min(0.5f, hh / mH), std::max(0.5f, 1 - hh / mH));
}

void Floaters::set(std::vector<Floater> list) {
  for (auto &f : list)
    for (const auto &g : mGrabs)
      if (g.id == f.id && g.dragging)
        if (auto it = std::find_if(mList.begin(), mList.end(), [&](const Floater &o) { return o.id == f.id; });
            it != mList.end()) {
          f.fx = it->fx;
          f.fy = it->fy;
        }
  std::erase_if(mGrabs, [&](const Grab &g) {
    return std::none_of(list.begin(), list.end(), [&](const Floater &f) { return f.id == g.id; });
  });
  mList = std::move(list);
}

bool Floaters::hit(const Floater &f, float x, float y) const {
  const float cx = f.fx * mW, cy = f.fy * mH;
  if (f.ball) return std::hypot(x - cx, y - cy) <= ballSize(mW, mH) * 0.58f;
  const float h = switchHeight(mW, mH), w = h * 1.75f, slop = h * 0.1f;
  return std::abs(x - cx) <= w / 2 + slop && std::abs(y - cy) <= h / 2 + slop;
}

bool Floaters::touch(int action, int pointerId, float x, float y) {
  const auto grab = std::find_if(mGrabs.begin(), mGrabs.end(), [&](const Grab &g) { return g.pointer == pointerId; });
  switch (action) {
  case Panel::kDown:
  case Panel::kPointerDown: {
    if (action == Panel::kDown) mGrabs.clear(); // a new gesture: nothing is still held
    if (!(mW > 0) || !(mH > 0)) return false;
    for (auto it = mList.rbegin(); it != mList.rend(); ++it)
      if (hit(*it, x, y)) {
        mGrabs.push_back({pointerId, it->id, x, y, it->fx, it->fy, false});
        return true;
      }
    return false;
  }
  case Panel::kMove: {
    if (grab == mGrabs.end()) return false;
    const float slop = std::max(10.0f, std::min(mW, mH) * 0.012f);
    if (!grab->dragging && std::hypot(x - grab->downX, y - grab->downY) > slop) grab->dragging = true;
    if (grab->dragging)
      if (auto it = std::find_if(mList.begin(), mList.end(), [&](const Floater &f) { return f.id == grab->id; });
          it != mList.end()) {
        it->fx = grab->fx + (x - grab->downX) / mW;
        it->fy = grab->fy + (y - grab->downY) / mH;
        clampPlace(*it);
      }
    return true;
  }
  case Panel::kUp:
  case Panel::kPointerUp: {
    if (grab == mGrabs.end()) return false;
    auto it = std::find_if(mList.begin(), mList.end(), [&](const Floater &f) { return f.id == grab->id; });
    if (grab->dragging) {
      if (it != mList.end()) mMoved.push_back(*it);
    } else {
      mTaps.push_back(grab->id);
    }
    mGrabs.erase(grab);
    return true;
  }
  case Panel::kCancel: {
    const bool any = !mGrabs.empty();
    for (const auto &g : mGrabs)
      if (g.dragging)
        if (auto it = std::find_if(mList.begin(), mList.end(), [&](const Floater &f) { return f.id == g.id; });
            it != mList.end())
          mMoved.push_back(*it);
    mGrabs.clear();
    return any;
  }
  default: return grab != mGrabs.end();
  }
}

std::vector<std::string> Floaters::takeTaps() { return std::exchange(mTaps, {}); }

std::vector<Floater> Floaters::takeMoved() { return std::exchange(mMoved, {}); }

std::vector<Draw> Floaters::frame(float W, float H) {
  mW = W;
  mH = H;
  std::vector<Draw> out;
  for (auto &f : mList) {
    clampPlace(f);
    const float cx = f.fx * W, cy = f.fy * H;
    const bool down = std::any_of(mGrabs.begin(), mGrabs.end(), [&](const Grab &g) { return g.id == f.id; });
    if (f.ball) {
      drawBall(out, cx, cy, ballSize(W, H), down);
      continue;
    }
    const float h = switchHeight(W, H), w = h * 1.75f, r = h * 0.28f;
    const float x = cx - w / 2, y = cy - h / 2;
    rect(out, x, y + h * 0.05f, w, h, 0x30000000u, r); // shadow
    if (f.lit) {
      rect(out, x, y, w, h, down ? 0xFF4A9EF5u : kAccent, r);
    } else {
      framed(out, x, y, w, h, down ? 0xE0303030u : 0xD01E1E1Eu, 0xE0484848u, r, std::max(1.0f, h * 0.03f));
    }
    label(out, x, y, w, h, f.label, f.lit ? kWhite : 0xFFD6D6D6u, h * 0.4f);
  }
  return out;
}

} // namespace lamium::ui
