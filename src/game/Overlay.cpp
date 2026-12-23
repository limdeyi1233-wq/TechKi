#include "game/Overlay.h"

#include <GLES3/gl3.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>

#include "game/GameScreen.h"
#include "game/GlState.h"

namespace lamium::game::overlay {

namespace {

struct Image {
  int w = 0, h = 0;
  std::vector<std::uint8_t> rgba;
  std::uint64_t version = 0;
};

std::mutex gMutex;
std::array<std::shared_ptr<const std::vector<render::Cmd>>, kLayers> gLayers;
std::uint64_t gLayersVersion = 1;
std::map<std::string, std::shared_ptr<const Image>> gImages;
std::uint64_t gImagesVersion = 1;
std::string gFontStatus = "字体：未加载";
std::string gGlStatus;

std::atomic<const render::Fonts *> gFonts{nullptr}; // set once, kept for good
std::atomic<int> gW{0}, gH{0};
std::atomic<std::uint64_t> gFrames{0};
std::atomic<bool> gFailed{false};

void setGlStatus(std::string s) {
  std::lock_guard lock(gMutex);
  gGlStatus = std::move(s);
}

// ---- fonts ----

struct Mapped {
  std::shared_ptr<const void> keep;
  const std::uint8_t *data = nullptr;
  std::size_t size = 0;
};

Mapped mapFile(const std::string &path) {
  Mapped m;
  const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return m;
  struct stat st {};
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 12 && st.st_size < (64 << 20)) {
    const std::size_t size = std::size_t(st.st_size);
    void *p = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (p != MAP_FAILED) {
      m.keep = std::shared_ptr<const void>(p, [size](const void *q) { munmap(const_cast<void *>(q), size); });
      m.data = static_cast<const std::uint8_t *>(p);
      m.size = size;
    }
  }
  close(fd);
  return m;
}

bool exists(const std::string &path) {
  struct stat st {};
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string lower(std::string s) {
  for (auto &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

/** Font files in the system's font folders, the likeliest ones with Chinese first. */
std::vector<std::string> scanFonts() {
  std::vector<std::pair<int, std::string>> found;
  for (const char *dir : {"/system/fonts", "/product/fonts", "/system/product/fonts", "/system_ext/fonts"}) {
    DIR *d = opendir(dir);
    if (!d) continue;
    while (const dirent *e = readdir(d)) {
      const std::string name = e->d_name, l = lower(name);
      if (!(l.ends_with(".ttf") || l.ends_with(".otf") || l.ends_with(".ttc"))) continue;
      int score = 0;
      for (const char *k : {"cjk", "sc", "hans", "chinese", "zh", "cn", "gb", "fallback", "misans", "milan", "harmony",
                            "hyqh", "sans"})
        if (l.find(k) != std::string::npos) score -= 2;
      if (l.find("serif") != std::string::npos || l.find("mono") != std::string::npos) score += 6;
      if (l.find("bold") != std::string::npos || l.find("light") != std::string::npos ||
          l.find("thin") != std::string::npos || l.find("italic") != std::string::npos)
        score += 3;
      if (l.find("emoji") != std::string::npos) score += 20;
      found.push_back({score, std::string(dir) + "/" + name});
    }
    closedir(d);
  }
  std::sort(found.begin(), found.end());
  std::vector<std::string> out;
  for (auto &f : found) out.push_back(std::move(f.second));
  return out;
}

bool hasChinese(const Mapped &m) {
  render::Fonts probe;
  return probe.add(nullptr, m.data, m.size) && probe.find(0x4E2D).first >= 0 && probe.find(0x6295).first >= 0;
}

std::string baseName(const std::string &path) { return path.substr(path.rfind('/') + 1); }

} // namespace

bool loadFonts(std::string &status) {
  if (gFonts.load()) {
    std::lock_guard lock(gMutex);
    status = gFontStatus;
    return true;
  }
  auto fonts = std::make_unique<render::Fonts>();
  std::string names;
  for (const char *path : {"/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
                           "/system/fonts/DroidSans.ttf"}) {
    if (!exists(path)) continue;
    const auto m = mapFile(path);
    if (m.data && fonts->add(m.keep, m.data, m.size)) {
      names = baseName(path);
      break;
    }
  }
  std::vector<std::string> cjk = {
      "/system/fonts/NotoSansCJK-Regular.ttc",       "/system/fonts/NotoSansSC-Regular.otf",
      "/system/fonts/NotoSansCJKsc-Regular.otf",     "/system/fonts/NotoSansHans-Regular.otf",
      "/system/fonts/MiSansVF.ttf",                  "/system/fonts/MiLanProVF.ttf",
      "/system/fonts/HarmonyOS_Sans_SC.ttf",         "/system/fonts/HarmonyOS_Sans_SC_Regular.ttf",
      "/system/fonts/SysSans-Hans-Regular.ttf",      "/system/fonts/DroidSansFallbackFull.ttf",
      "/system/fonts/DroidSansFallback.ttf",         "/system/fonts/DroidSansChinese.ttf"};
  bool chinese = false;
  for (int pass = 0; pass < 2 && !chinese; pass++) {
    for (const auto &path : pass == 0 ? cjk : scanFonts()) {
      if (!exists(path)) continue;
      const auto m = mapFile(path);
      if (!m.data || !hasChinese(m)) continue;
      if (fonts->add(m.keep, m.data, m.size)) {
        names += (names.empty() ? "" : " + ") + baseName(path);
        chinese = true;
        break;
      }
    }
  }
  if (fonts->count() == 0) {
    status = "字体：系统里没找到能读的字体";
  } else {
    status = std::string("字体：") + names + (chinese ? "" : "（没有中文字体）");
    gFonts.store(fonts.release()); // kept for good: measured from any thread
  }
  std::lock_guard lock(gMutex);
  gFontStatus = status;
  return chinese;
}

float charWidth(std::string_view ch, float size) {
  if (const auto *f = gFonts.load(std::memory_order_acquire)) {
    std::size_t i = 0;
    return ch.empty() ? 0 : f->advance(render::nextChar(ch, i), size);
  }
  return !ch.empty() && static_cast<unsigned char>(ch[0]) < 0x80 ? size * 0.55f : size;
}

float textWidth(std::string_view utf8, float size) {
  if (const auto *f = gFonts.load(std::memory_order_acquire)) return f->width(utf8, size);
  float w = 0;
  for (std::size_t i = 0; i < utf8.size();) w += render::nextChar(utf8, i) < 0x80 ? size * 0.55f : size;
  return w;
}

void submit(int layer, std::vector<render::Cmd> cmds) {
  if (layer < 0 || layer >= kLayers) return;
  auto p = cmds.empty() ? nullptr : std::make_shared<const std::vector<render::Cmd>>(std::move(cmds));
  std::lock_guard lock(gMutex);
  if (!p && !gLayers[std::size_t(layer)]) return; // still nothing
  gLayers[std::size_t(layer)] = std::move(p);
  gLayersVersion++;
}

void registerImage(const std::string &id, const std::uint8_t *rgba, int w, int h) {
  if (id.empty() || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096) return;
  auto img = std::make_shared<Image>();
  img->w = w;
  img->h = h;
  img->rgba.assign(rgba, rgba + std::size_t(w) * std::size_t(h) * 4);
  std::lock_guard lock(gMutex);
  img->version = ++gImagesVersion;
  gImages[id] = std::move(img);
}

int width() { return gW.load(); }
int height() { return gH.load(); }
std::uint64_t frames() { return gFrames.load(); }
bool failed() { return gFailed.load(); }

std::string status() {
  std::lock_guard lock(gMutex);
  return "界面：" + std::to_string(gW.load()) + "×" + std::to_string(gH.load()) + " 帧 " +
         std::to_string(gFrames.load()) + "  " + gFontStatus + (gGlStatus.empty() ? "" : "  " + gGlStatus);
}

// ---- render thread ----

namespace {

constexpr const char *kVs = R"(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec2 aHalf;
layout(location = 3) in vec2 aShape;
layout(location = 4) in vec4 aColor;
layout(location = 5) in float aMode;
uniform vec2 uScreen;
out vec2 vUv;
out vec2 vHalf;
out vec2 vShape;
out vec4 vColor;
flat out float vMode;
void main() {
  vUv = aUv;
  vHalf = aHalf;
  vShape = aShape;
  vColor = aColor;
  vMode = aMode;
  gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0, 1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0);
}
)";

// Shapes are drawn by their distance to the edge (rounded box; an outline when vShape.y > 0): smooth at any size.
constexpr const char *kFs = R"(#version 300 es
precision highp float;
uniform sampler2D uTex;
in vec2 vUv;
in vec2 vHalf;
in vec2 vShape;
in vec4 vColor;
flat in float vMode;
out vec4 oColor;
void main() {
  if (vMode > 2.5) {
    vec4 t = texture(uTex, vUv);
    oColor = vec4(t.rgb * vColor.rgb, t.a) * vColor.a;
    return;
  }
  float a = vColor.a;
  if (vMode > 1.5) {
    a *= texture(uTex, vUv).r;
  } else if (vMode > 0.5) {
    vec2 q = abs(vUv) - vHalf + vShape.x;
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - vShape.x;
    if (vShape.y > 0.0) d = abs(d + vShape.y * 0.5) - vShape.y * 0.5;
    a *= clamp(0.5 - d, 0.0, 1.0);
  }
  oColor = vec4(vColor.rgb * a, a);
}
)";

struct ImageTex {
  GLuint tex = 0;
  std::uint64_t version = 0;
};

struct GL {
  EGLContext ctx = EGL_NO_CONTEXT;
  bool failed = false;
  int inits = 0; // that did not work: the context may be a lost one, about to be made anew
  std::chrono::steady_clock::time_point initAt{}; // when to try again
  GLuint prog = 0, vao = 0, vbo = 0, atlas = 0;
  GLint uScreen = -1, uTex = -1;
  std::map<std::string, ImageTex> images;
  std::uint64_t builtLayers = 0, builtImages = 0;
  bool builtHudHidden = false;
  bool atlasAll = true; // the whole atlas to upload
};
GL gGL;
std::unique_ptr<render::Canvas> gCanvas;
const render::Fonts *gCanvasFonts = nullptr;
std::vector<render::Vertex> gVerts;
std::vector<render::Batch> gBatches;
std::map<std::string, std::shared_ptr<const Image>> gImageSnap;

GLuint compile(GLenum type, const char *src, std::string &err) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetShaderInfoLog(s, sizeof(log) - 1, nullptr, log);
    err = log;
    glDeleteShader(s);
    return 0;
  }
  return s;
}

bool init() {
  if (!gCanvas) gCanvas = std::make_unique<render::Canvas>(2048); // the largest thing here: may fail, so first
  std::string err;
  GLuint v = compile(GL_VERTEX_SHADER, kVs, err);
  GLuint f = v ? compile(GL_FRAGMENT_SHADER, kFs, err) : 0;
  if (!v || !f) {
    if (v) glDeleteShader(v);
    setGlStatus("着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.prog = glCreateProgram();
  glAttachShader(gGL.prog, v);
  glAttachShader(gGL.prog, f);
  glLinkProgram(gGL.prog);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(gGL.prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetProgramInfoLog(gGL.prog, sizeof(log) - 1, nullptr, log);
    setGlStatus(std::string("着色器连接出错 ") + log);
    glDeleteProgram(gGL.prog);
    gGL.prog = 0;
    return false;
  }
  gGL.uScreen = glGetUniformLocation(gGL.prog, "uScreen");
  gGL.uTex = glGetUniformLocation(gGL.prog, "uTex");

  glGenVertexArrays(1, &gGL.vao);
  glGenBuffers(1, &gGL.vbo);
  glBindVertexArray(gGL.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo);
  constexpr GLsizei stride = sizeof(render::Vertex);
  const auto at = [](std::size_t off) { return reinterpret_cast<const void *>(off); };
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, at(offsetof(render::Vertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, at(offsetof(render::Vertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, at(offsetof(render::Vertex, half)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, at(offsetof(render::Vertex, radius))); // radius, stroke
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, at(offsetof(render::Vertex, color)));
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, stride, at(offsetof(render::Vertex, mode)));
  glBindVertexArray(0);

  const int size = gCanvas->atlasSize();
  glGenTextures(1, &gGL.atlas);
  glBindTexture(GL_TEXTURE_2D, gGL.atlas);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, size, size, 0, GL_RED, GL_UNSIGNED_BYTE, gCanvas->atlas().data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  gGL.atlasAll = false;
  gCanvas->takeDirtyRows();
  if (gGL.inits) setGlStatus(""); // what did not work before does now
  return true;
}

GLuint imageTexture(const std::string &id) {
  const auto it = gImageSnap.find(id);
  if (it == gImageSnap.end()) return 0;
  auto &t = gGL.images[id];
  if (t.tex && t.version == it->second->version) return t.tex;
  if (!t.tex) glGenTextures(1, &t.tex);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, it->second->w, it->second->h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               it->second->rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  t.version = it->second->version;
  return t.tex;
}

} // namespace

void drawInFrame(EGLDisplay dpy, EGLSurface surf) {
  EGLint w = 0, h = 0;
  if (!eglQuerySurface(dpy, surf, EGL_WIDTH, &w) || !eglQuerySurface(dpy, surf, EGL_HEIGHT, &h) || w <= 0 || h <= 0)
    return;
  gW = w;
  gH = h;
  std::array<std::shared_ptr<const std::vector<render::Cmd>>, kLayers> layers;
  std::uint64_t layersVersion = 0, imagesVersion = 0;
  {
    std::lock_guard lock(gMutex);
    layers = gLayers;
    layersVersion = gLayersVersion;
    imagesVersion = gImagesVersion;
    if (imagesVersion != gGL.builtImages) gImageSnap = gImages;
  }
  // A chest, the inventory, the pause menu…: the HUD waits until it is closed.
  const bool hudHidden = screen::hideHud();
  if (hudHidden) layers[std::size_t(kLayerHud)].reset();
  if (std::all_of(layers.begin(), layers.end(), [](const auto &l) { return !l || l->empty(); })) return;
  const EGLContext ctx = eglGetCurrentContext();
  if (ctx == EGL_NO_CONTEXT) return;
  // A new context: the old objects went with the old one.
  if (ctx != gGL.ctx || (gGL.prog && !stillThere(gGL.prog, "uScreen", gGL.uScreen))) {
    gGL = GL{};
    gGL.ctx = ctx;
  }
  if (gGL.failed || (gGL.inits && std::chrono::steady_clock::now() < gGL.initAt)) return;
  clearErrors();
  SavedState saved;
  saved.save();
  if (!gGL.prog && !init()) {
    if (++gGL.inits >= 5) gGL.failed = gFailed = true;
    gGL.initAt = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    saved.restore();
    return;
  }
  const auto *fonts = gFonts.load(std::memory_order_acquire);
  if (fonts != gCanvasFonts) {
    gCanvasFonts = fonts;
    gCanvas->setFonts(std::shared_ptr<const render::Fonts>(fonts, [](const render::Fonts *) {}));
    gGL.builtLayers = 0;
  }
  if (layersVersion != gGL.builtLayers || imagesVersion != gGL.builtImages || hudHidden != gGL.builtHudHidden) {
    std::vector<const std::vector<render::Cmd> *> list;
    for (const auto &l : layers) list.push_back(l.get());
    gCanvas->build(list, [](const std::string &id) { return gImageSnap.count(id) > 0; }, gVerts, gBatches);
    glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(gVerts.size() * sizeof(render::Vertex)), gVerts.data(), GL_DYNAMIC_DRAW);
    if (glGetError() == GL_OUT_OF_MEMORY) gBatches.clear(); // nothing there to draw from
    gGL.builtLayers = layersVersion;
    gGL.builtImages = imagesVersion;
    gGL.builtHudHidden = hudHidden;
  }
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  if (const auto [from, to] = gCanvas->takeDirtyRows(); to > from) {
    const int size = gCanvas->atlasSize();
    glBindTexture(GL_TEXTURE_2D, gGL.atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, from, size, to - from, GL_RED, GL_UNSIGNED_BYTE,
                    gCanvas->atlas().data() + std::size_t(from) * std::size_t(size));
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_SAMPLE_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glDepthMask(GL_FALSE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE); // the window's alpha stays as the game left it
  glEnable(GL_BLEND);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUseProgram(gGL.prog);
  glUniform2f(gGL.uScreen, float(w), float(h));
  glUniform1i(gGL.uTex, 0);
  glBindVertexArray(gGL.vao);
  for (const auto &b : gBatches) {
    const GLuint tex = b.image.empty() ? gGL.atlas : imageTexture(b.image);
    if (!tex) continue;
    glBindTexture(GL_TEXTURE_2D, tex);
    glDrawArrays(GL_TRIANGLES, GLint(b.first), GLsizei(b.count));
  }
  glBindVertexArray(0);
  const GLenum err = glGetError();
  saved.restore();
  gFrames++;
  if (err != GL_NO_ERROR && gFrames.load() % 120 == 1) setGlStatus("GL 错误 " + std::to_string(err));
}

} // namespace lamium::game::overlay
