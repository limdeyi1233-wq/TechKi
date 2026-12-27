#include "game/GhostGL.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

#include "game/CameraProbe.h"
#include "game/EntityBoxes.h"
#include "game/GameScreen.h"
#include "game/GlState.h"
#include "game/Hooks.h"
#include "game/Overlay.h"
#include "render/GhostMesh.h"

namespace lamium::game::ghostgl {

namespace {

using Clock = std::chrono::steady_clock;
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using SwapDamageFn = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint *, EGLint);

void *gOrigSwap = nullptr, *gOrigSwapDamage = nullptr; // the real functions, set before the detours can run
bool gInstalled = false;                                 // worker thread
int gHookedSlots = 0;                                    // import slots pointed at the detours

std::mutex gMutex;
std::shared_ptr<const Scene> gScene;
View gView;
std::shared_ptr<const HelperMesh> gHelpers;
View gHelperView;
std::shared_ptr<const ShapeMesh> gShapes;
View gShapeView;
float gBoxWidth = 0;
View gBoxView;
std::shared_ptr<const Mesh> gEntities;
View gEntityView;
std::vector<std::shared_ptr<const Mesh>> gExtras;
View gExtraView;
std::string gStatus = "3D：未启动";
std::atomic<std::int64_t> gLastDrawMs{0};
std::atomic<std::int64_t> gLastIdleMs{0}; // a frame with nothing to draw
std::atomic<std::uint64_t> gFrames{0};

std::int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

void setStatus(std::string s) {
  std::lock_guard lock(gMutex);
  gStatus = std::move(s);
}

// ---- render thread ----

constexpr const char *kMeshVs = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aLocal;
layout(location = 2) in vec2 aTile;
layout(location = 3) in float aShade;
layout(location = 4) in vec2 aEdge;
layout(location = 5) in vec2 aSize;
uniform mat4 uMvp;
out vec2 vLocal;
out vec2 vTile;
out float vShade;
out vec2 vEdge;
out vec2 vSize;
void main() {
  gl_Position = uMvp * vec4(aPos, 1.0);
  vLocal = aLocal;
  vTile = aTile;
  vShade = aShade;
  vEdge = aEdge;
  vSize = aSize;
}
)";

constexpr const char *kMeshFs = R"(#version 300 es
precision highp float;
uniform sampler2D uTex;
uniform vec2 uTileSize;
uniform float uOutline;
uniform float uTint;
uniform float uSolid; // > 0.5: into the depth only, every pixel (the blocks already built)
uniform float uFill;  // > 0.5: only the clear parts of the texture, a see-through light blue (premultiplied)
in vec2 vLocal;
in vec2 vTile;
in float vShade;
in vec2 vEdge;
in vec2 vSize;
out vec4 oColor;
void main() {
  vec2 l = clamp(vLocal, vec2(0.001), vec2(0.999));
  vec4 c = texture(uTex, vTile + l * uTileSize);
  vec2 fw = max(fwidth(vEdge), vec2(1e-5)); // blocks per pixel along the quad's edges
  if (uSolid > 0.5) {
    oColor = vec4(0.0);
    return;
  }
  if (uFill > 0.5) {
    if (c.a >= 0.5) discard;
    oColor = vec4(vec3(0.55, 0.85, 1.0) * vShade, 1.0) * 0.4;
    return;
  }
  if (c.a < 0.5) discard;
  vec3 rgb = c.rgb * vShade;
  rgb = mix(rgb, vec3(0.55, 0.85, 1.0) * (0.45 + 0.6 * dot(rgb, vec3(0.3, 0.59, 0.11))), uTint);
  if (uOutline > 0.5) { // about a pixel wide whatever the distance, soft at its sides; gone when the block is tiny
    vec2 px = min(vEdge, vSize - vEdge) / fw;
    float width = clamp(0.025 / max(fw.x, fw.y), 1.0, 3.0);
    float line = 1.0 - smoothstep(width - 0.5, width + 0.5, min(px.x, px.y));
    line *= 1.0 - smoothstep(0.08, 0.25, max(fw.x, fw.y));
    rgb = uTint > 0.0 ? mix(rgb, vec3(0.35, 0.75, 1.0), 0.85 * line) : rgb * (1.0 - 0.6 * line); // light blue / dark
  }
  oColor = vec4(rgb, 1.0);
}
)";

constexpr const char *kCompVs = R"(#version 300 es
out vec2 vUv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char *kCompFs = R"(#version 300 es
precision mediump float;
uniform sampler2D uScene;
uniform float uAlpha;
uniform vec4 uKey; // w > 0.5: only the pixels of this colour, drawn as uOut
uniform vec4 uOut;
in vec2 vUv;
out vec4 oColor;
void main() {
  vec4 c = texture(uScene, vUv);
  if (uKey.w > 1.5) { // its own opacity per pixel
    if (c.a < 0.004) discard;
    oColor = c;
    return;
  }
  if (uKey.w > 0.5) {
    if (c.a < 0.5 || distance(c.rgb, uKey.rgb) > 0.2) discard;
    oColor = uOut;
    return;
  }
  // Edges drawn with several samples cover part of the pixel: that much of the block's colour.
  if (c.a < 0.004) discard;
  oColor = vec4(min(c.rgb / c.a, vec3(1.0)), uAlpha * c.a);
}
)";

constexpr const char *kHelpVs = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;
uniform mat4 uMvp;
out vec2 vUv;
out vec4 vColor;
void main() {
  gl_Position = uMvp * vec4(aPos, 1.0);
  vUv = aUv;
  vColor = aColor;
}
)";

constexpr const char *kHelpFs = R"(#version 300 es
precision mediump float;
uniform sampler2D uFont;
in vec2 vUv;
in vec4 vColor;
out vec4 oColor;
void main() {
  if (texture(uFont, vUv).a < 0.5) discard;
  oColor = vec4(vColor.rgb, 1.0);
}
)";

constexpr const char *kShapeVs = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aEdge;
layout(location = 2) in vec4 aColor;
uniform mat4 uMvp;
out vec2 vEdge;
out vec4 vColor;
void main() {
  gl_Position = uMvp * vec4(aPos, 1.0);
  vEdge = aEdge;
  vColor = aColor;
}
)";

constexpr const char *kShapeFs = R"(#version 300 es
precision highp float;
in vec2 vEdge;
in vec4 vColor;
out vec4 oColor;
void main() {
  // Distance to the nearest block edge, in pixels: a line about 1.5 pixels wide.
  vec2 g = abs(fract(vEdge + 0.5) - 0.5) / max(fwidth(vEdge), vec2(1e-5));
  float line = clamp(1.6 - min(g.x, g.y), 0.0, 1.0);
  float a = max(line * 0.95, vColor.a);
  if (a < 0.004) discard;
  vec3 rgb = mix(vColor.rgb, vColor.rgb * 0.55 + 0.45, line * 0.35);
  oColor = vec4(rgb, a);
}
)";

constexpr const char *kLineVs = R"(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec4 aColor;
layout(location = 2) in vec2 aSide;
out vec4 vColor;
out vec2 vSide;
void main() {
  gl_Position = vec4(aPos, 0.0, 1.0);
  vColor = aColor;
  vSide = aSide;
}
)";

constexpr const char *kLineFs = R"(#version 300 es
precision highp float;
in vec4 vColor;
in vec2 vSide;
out vec4 oColor;
void main() { oColor = vec4(vColor.rgb, vColor.a * clamp(vSide.y + 0.5 - abs(vSide.x), 0.0, 1.0)); }
)";

struct LineVertex {
  float pos[2]; // on the screen, -1..1
  std::uint8_t color[4];
  float side[2]; // pixels from the middle of the line, and half its width: smooth edges
};

/** Vertices and indices on the GPU. No room for them there: empty (drawing from them is not allowed), tried again later. */
struct Buffers {
  GLuint vao = 0, vbo = 0, ibo = 0;
  bool noRoom = false;
  Clock::time_point retryAt{};
};

/** The buffers of one textured mesh. */
struct MeshSlot {
  Buffers buf;
  const Mesh *mesh = nullptr; // uploaded (kept alive by meshKeep)
  std::shared_ptr<const Mesh> meshKeep;
};

/** An atlas on the GPU. */
struct AtlasSlot {
  GLuint tex = 0;
  const Atlas *atlas = nullptr; // uploaded (kept alive by atlasKeep)
  std::shared_ptr<const Atlas> atlasKeep;
  int mipLevels = 0;
};

using FramebufferTexture2DMultisampleFn = void(GL_APIENTRY *)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
using RenderbufferStorageMultisampleFn = void(GL_APIENTRY *)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);

struct GL {
  EGLContext ctx = EGL_NO_CONTEXT;
  bool failed = false;
  int fails = 0;
  Clock::time_point retryAt{};
  GLuint prog = 0, comp = 0, emptyVao = 0;
  GLint uMvp = -1, uTex = -1, uTileSize = -1, uOutline = -1, uTint = -1, uSolid = -1, uFill = -1, uScene = -1, uAlpha = -1,
        uKey = -1, uOut = -1;
  GLuint fbo = 0, colorTex = 0, depthRb = 0;
  int fbW = 0, fbH = 0;
  // Smooth: the blocks drawn with several samples a pixel. With GL_EXT_multisampled_render_to_texture straight into
  // colorTex (the samples stay in the GPU's tile memory), else into renderbuffers copied into colorTex.
  bool msChecked = false, msBroken = false, msImplicit = false;
  int msSamples = 0, msW = 0, msH = 0;
  GLuint msFbo = 0, msColorRb = 0, msDepthRb = 0;
  FramebufferTexture2DMultisampleFn fbTexMs = nullptr;
  RenderbufferStorageMultisampleFn rbStorageMs = nullptr;
  std::shared_ptr<const Scene> scene; // the ghost blocks: these pieces have each a slot, in their order
  std::vector<MeshSlot> ghosts;
  MeshSlot entities;
  std::array<MeshSlot, kMaxExtraMeshes> extras;
  AtlasSlot ghostTex, entityTex;
  std::array<AtlasSlot, kMaxExtraMeshes> extraTex;
  // The helpers.
  GLuint help = 0, fontTex = 0;
  Buffers helpBuf;
  GLint uHelpMvp = -1, uFont = -1;
  const HelperMesh *helpers = nullptr;
  std::shared_ptr<const HelperMesh> helpersKeep;
  const Atlas *font = nullptr;
  std::shared_ptr<const Atlas> fontKeep;
  // The shapes.
  GLuint shape = 0;
  Buffers shapeBuf;
  GLint uShapeMvp = -1;
  const ShapeMesh *shapes = nullptr;
  std::shared_ptr<const ShapeMesh> shapesKeep;
  // The entities' boxes.
  GLuint line = 0, lineVao = 0, lineVbo = 0;
};
GL gGL;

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

GLuint link(const char *vs, const char *fs, std::string &err) {
  GLuint v = compile(GL_VERTEX_SHADER, vs, err);
  if (!v) return 0;
  GLuint f = compile(GL_FRAGMENT_SHADER, fs, err);
  if (!f) {
    glDeleteShader(v);
    return 0;
  }
  GLuint p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetProgramInfoLog(p, sizeof(log) - 1, nullptr, log);
    err = log;
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

bool initComp() {
  if (gGL.comp) return true;
  std::string err;
  gGL.comp = link(kCompVs, kCompFs, err);
  if (!gGL.comp) {
    setStatus("3D：着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.uScene = glGetUniformLocation(gGL.comp, "uScene");
  gGL.uAlpha = glGetUniformLocation(gGL.comp, "uAlpha");
  gGL.uKey = glGetUniformLocation(gGL.comp, "uKey");
  gGL.uOut = glGetUniformLocation(gGL.comp, "uOut");
  glGenVertexArrays(1, &gGL.emptyVao);
  return true;
}

bool initGL() {
  if (!initComp()) return false;
  std::string err;
  gGL.prog = link(kMeshVs, kMeshFs, err);
  if (!gGL.prog) {
    setStatus("3D：着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.uMvp = glGetUniformLocation(gGL.prog, "uMvp");
  gGL.uTex = glGetUniformLocation(gGL.prog, "uTex");
  gGL.uTileSize = glGetUniformLocation(gGL.prog, "uTileSize");
  gGL.uOutline = glGetUniformLocation(gGL.prog, "uOutline");
  gGL.uTint = glGetUniformLocation(gGL.prog, "uTint");
  gGL.uSolid = glGetUniformLocation(gGL.prog, "uSolid");
  gGL.uFill = glGetUniformLocation(gGL.prog, "uFill");
  return true;
}

/** Made and bound; the vertices' attributes are the caller's. */
void initBuffers(Buffers &b) {
  glGenVertexArrays(1, &b.vao);
  glGenBuffers(1, &b.vbo);
  glGenBuffers(1, &b.ibo);
  glBindVertexArray(b.vao);
  glBindBuffer(GL_ARRAY_BUFFER, b.vbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
}

/** Bytes of vertices and the indices into them; nothing for none. */
void bufferData(const Buffers &b, const void *vertices, std::size_t bytes, const std::uint32_t *indices, std::size_t count) {
  glBindVertexArray(b.vao);
  glBindBuffer(GL_ARRAY_BUFFER, b.vbo);
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(count * sizeof(std::uint32_t)), indices, GL_STATIC_DRAW);
}

/** False when the GPU had no memory for something asked for since the errors were cleared. */
bool gotMemory() {
  bool ok = true;
  for (int i = 0; i < 32; i++) {
    const GLenum e = glGetError();
    if (e == GL_NO_ERROR) break;
    if (e == GL_OUT_OF_MEMORY) ok = false;
  }
  return ok;
}

/** A mesh onto the GPU, when it is another one than there or there was no room for it; false when there is none now. */
template <class M>
bool fill(Buffers &b, const M *&there, std::shared_ptr<const M> &keep, const std::shared_ptr<const M> &mesh) {
  const auto now = Clock::now();
  if (there == mesh.get() && !(b.noRoom && now >= b.retryAt)) return !b.noRoom;
  clearErrors();
  bufferData(b, mesh->vertices.data(), mesh->vertices.size() * sizeof(mesh->vertices[0]), mesh->indices.data(), mesh->indices.size());
  there = mesh.get();
  keep = mesh;
  b.noRoom = !gotMemory();
  if (b.noRoom) {
    bufferData(b, nullptr, 0, nullptr, 0);
    b.retryAt = now + std::chrono::seconds(10);
    setStatus("3D：显存不够，有投影画不出来（「显示范围」用「附近」、格数调小）");
  }
  return !b.noRoom;
}

/** Buffers for a mesh slot, made on first use. */
void initSlot(MeshSlot &slot) {
  if (slot.buf.vao) return;
  initBuffers(slot.buf);
  const auto stride = GLsizei(sizeof(Vertex));
  auto attr = [&](GLuint i, GLint n, std::size_t off) {
    glEnableVertexAttribArray(i);
    glVertexAttribPointer(i, n, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(off));
  };
  attr(0, 3, offsetof(Vertex, pos));
  attr(1, 2, offsetof(Vertex, local));
  attr(2, 2, offsetof(Vertex, tile));
  attr(3, 1, offsetof(Vertex, shade));
  attr(4, 2, offsetof(Vertex, edge));
  attr(5, 2, offsetof(Vertex, size));
}

bool initHelpers() {
  if (!initComp()) return false;
  std::string err;
  gGL.help = link(kHelpVs, kHelpFs, err);
  if (!gGL.help) {
    setStatus("3D：辅助着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.uHelpMvp = glGetUniformLocation(gGL.help, "uMvp");
  gGL.uFont = glGetUniformLocation(gGL.help, "uFont");
  initBuffers(gGL.helpBuf);
  const auto stride = GLsizei(sizeof(HelperVertex));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(HelperVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(HelperVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                        reinterpret_cast<const void *>(offsetof(HelperVertex, color)));
  glGenTextures(1, &gGL.fontTex);
  return true;
}

bool initShapes() {
  if (!initComp()) return false;
  std::string err;
  gGL.shape = link(kShapeVs, kShapeFs, err);
  if (!gGL.shape) {
    setStatus("3D：形状着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.uShapeMvp = glGetUniformLocation(gGL.shape, "uMvp");
  initBuffers(gGL.shapeBuf);
  const auto stride = GLsizei(sizeof(ShapeVertex));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(ShapeVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(offsetof(ShapeVertex, edge)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                        reinterpret_cast<const void *>(offsetof(ShapeVertex, color)));
  return true;
}

/** Uploads the atlas (and its smaller levels when it has them); returns the number of smaller levels. */
int uploadTexture(GLuint tex, const Atlas &a) {
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, a.width, a.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, a.rgba.data());
  int levels = 0;
  for (int w = a.width, h = a.height; const auto &level : a.mips) {
    w = std::max(1, w / 2), h = std::max(1, h / 2);
    if (level.size() != std::size_t(w) * std::size_t(h) * 4) break;
    glTexImage2D(GL_TEXTURE_2D, ++levels, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, level.data());
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levels ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return levels;
}

bool ensureTarget(int w, int h) {
  if (gGL.fbo && gGL.fbW == w && gGL.fbH == h) return true;
  if (!gGL.fbo) {
    glGenFramebuffers(1, &gGL.fbo);
    glGenTextures(1, &gGL.colorTex);
    glGenRenderbuffers(1, &gGL.depthRb);
  }
  glBindTexture(GL_TEXTURE_2D, gGL.colorTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindRenderbuffer(GL_RENDERBUFFER, gGL.depthRb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gGL.colorTex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gGL.depthRb);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    setStatus("3D：离屏缓冲不可用");
    return false;
  }
  gGL.fbW = w;
  gGL.fbH = h;
  return true;
}

/** The multisampled buffer for smooth drawing (4 samples); false when the GPU has none (then drawn without). */
bool ensureMsTarget(int w, int h) {
  if (gGL.msBroken || !ensureTarget(w, h)) return false;
  if (gGL.msFbo && gGL.msW == w && gGL.msH == h) return true;
  if (!gGL.msChecked) {
    gGL.msChecked = true;
    GLint most = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &most); // the same number as GL_MAX_SAMPLES_EXT
    gGL.msSamples = std::min(4, int(most));
    const auto *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (ext && std::strstr(ext, "GL_EXT_multisampled_render_to_texture")) {
      gGL.fbTexMs = reinterpret_cast<FramebufferTexture2DMultisampleFn>(
          eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
      gGL.rbStorageMs =
          reinterpret_cast<RenderbufferStorageMultisampleFn>(eglGetProcAddress("glRenderbufferStorageMultisampleEXT"));
    }
    gGL.msImplicit = gGL.fbTexMs && gGL.rbStorageMs;
  }
  if (gGL.msSamples < 2) {
    gGL.msBroken = true;
    return false;
  }
  if (!gGL.msFbo) {
    glGenFramebuffers(1, &gGL.msFbo);
    glGenRenderbuffers(1, &gGL.msDepthRb);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.msFbo);
  auto attach = [&] {
    if (gGL.msImplicit) {
      glBindRenderbuffer(GL_RENDERBUFFER, gGL.msDepthRb);
      gGL.rbStorageMs(GL_RENDERBUFFER, gGL.msSamples, GL_DEPTH_COMPONENT24, w, h);
      gGL.fbTexMs(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gGL.colorTex, 0, gGL.msSamples);
    } else {
      if (!gGL.msColorRb) glGenRenderbuffers(1, &gGL.msColorRb);
      glBindRenderbuffer(GL_RENDERBUFFER, gGL.msColorRb);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, gGL.msSamples, GL_RGBA8, w, h);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, gGL.msColorRb);
      glBindRenderbuffer(GL_RENDERBUFFER, gGL.msDepthRb);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, gGL.msSamples, GL_DEPTH_COMPONENT24, w, h);
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gGL.msDepthRb);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  };
  bool ok = attach();
  if (!ok && gGL.msImplicit) { // the extension's way did not work: the plain one
    gGL.msImplicit = false;
    ok = attach();
  }
  if (!ok) {
    gGL.msBroken = true;
    return false;
  }
  gGL.msW = w;
  gGL.msH = h;
  return true;
}


/** Column-major matrix from the camera, the same projection as the overlay's (render::Projector). */
struct Used { // what the last frame was drawn with, for the debug text
  double fovDeg = 0, aspect = 0;
  const char *aspectFrom = "";
};
Used gUsed;

bool cameraMatrix(const CameraState &cam, const View &view, const double origin[3], int w, int h, float out[16]) {
  const double flip = view.flipForward ? -1.0 : 1.0;
  double f[3] = {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip};
  double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
  if (fl < 1e-9) return false;
  for (double &v : f) v /= fl;
  double r[3] = {-f[2], 0, f[0]}; // forward x world up
  double rl = std::sqrt(r[0] * r[0] + r[2] * r[2]);
  if (rl < 1e-9) {
    r[0] = cam.right[0], r[1] = cam.right[1], r[2] = cam.right[2];
    rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (rl < 1e-9) return false;
  }
  for (double &v : r) v /= rl;
  const double u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
  constexpr double kPi = 3.14159265358979323846;
  double fov;
  bool horizontal = false;
  if (view.gameFov && cam.fov > 0) {
    fov = cam.fov > 3.2f ? cam.fov * kPi / 180.0 : cam.fov;
  } else {
    fov = view.fovY * kPi / 180.0;
    horizontal = view.fovHorizontal;
  }
  fov = std::clamp(fov, 0.02, 3.12);
  // The overlay's aspect, which its outlines line up with; the surface's as a fallback.
  const bool overlayAspect = view.overlayW > 0 && view.overlayH > 0;
  const double aspect = overlayAspect ? double(view.overlayW) / view.overlayH : double(w) / h,
               t = 1.0 / std::tan(fov / 2);
  gUsed = {fov * 180.0 / kPi, aspect, overlayAspect ? "界面" : "画面"};
  const double fx = horizontal ? t : t / aspect, fy = horizontal ? t * aspect : t;
  constexpr double n = 0.05, far = 600.0;
  const double A = (far + n) / (far - n), B = -2 * far * n / (far - n);
  const double e[3] = {cam.position[0] - origin[0], cam.position[1] - origin[1], cam.position[2] - origin[2]};
  auto dotE = [&](const double a[3]) { return a[0] * e[0] + a[1] * e[1] + a[2] * e[2]; };
  const double rows[4][4] = {
      {fx * r[0], fx * r[1], fx * r[2], -fx * dotE(r)},
      {fy * u[0], fy * u[1], fy * u[2], -fy * dotE(u)},
      {A * f[0], A * f[1], A * f[2], -A * dotE(f) + B},
      {f[0], f[1], f[2], -dotE(f)},
  };
  for (int c = 0; c < 4; c++)
    for (int rr = 0; rr < 4; rr++) out[c * 4 + rr] = float(rows[rr][c]);
  return true;
}

/** Prepares drawing our buffer over the finished frame. */
void compositeBegin(int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  glUseProgram(gGL.comp);
  glUniform1i(gGL.uScene, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, gGL.colorTex);
  glBindVertexArray(gGL.emptyVao);
}

/** Our buffer over the finished frame, see-through. */
void composite(float alpha, int w, int h) {
  compositeBegin(w, h);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUniform1f(gGL.uAlpha, std::clamp(alpha, 0.1f, 1.0f));
  glUniform4f(gGL.uKey, 0, 0, 0, 0);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

/** The pixels of our buffer in colour `key` blended over the frame as `out` with the given factors. */
void keyPass(const float key[3], const float out[4], GLenum src, GLenum dst) {
  glBlendFuncSeparate(src, dst, GL_ZERO, GL_ONE);
  glUniform4f(gGL.uKey, key[0], key[1], key[2], 1);
  glUniform4f(gGL.uOut, out[0], out[1], out[2], out[3]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

/** The helpers' kinds of pixels, each changing the game's colour its own way (see HelperMesh). */
void compositeHelpers(std::uint8_t kinds, int w, int h) {
  compositeBegin(w, h);
  static constexpr float kWhite[3] = {1, 1, 1}, kBlue[3] = {0, 0, 1}, kContrast[3] = {1, 0, 1};
  if (kinds & kHelperWhite) {
    static constexpr float out[4] = {1, 1, 1, 1};
    keyPass(kWhite, out, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
  if (kinds & kHelperBlue) { // 20 % blue: c * 0.8 + blue * 0.2
    static constexpr float out[4] = {0, 0, 1, 0.2f};
    keyPass(kBlue, out, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
  if (kinds & kHelperContrast) { // c * 2.5 * (1 - c), in three steps that stay within 0..1
    static constexpr float zero[4] = {0, 0, 0, 1}, one[4] = {1, 1, 1, 1}, quarter[4] = {0.25f, 0.25f, 0.25f, 1};
    keyPass(kContrast, zero, GL_ZERO, GL_ONE_MINUS_DST_COLOR); // c (1 - c)
    keyPass(kContrast, one, GL_DST_COLOR, GL_ONE);             // x 2
    keyPass(kContrast, quarter, GL_DST_COLOR, GL_ONE);         // x 1.25
  }
}

/** One textured mesh to draw this frame. */
struct MeshDraw {
  MeshSlot *slot;
  AtlasSlot *tex;
  std::shared_ptr<const Mesh> mesh;
  const View *view;
  CameraState cam;
  float mvp[16];
};

/** The mesh's buffers and atlas on the GPU (again only when they changed); false when they do not fit there. */
bool upload(MeshSlot &slot, AtlasSlot &tex, const std::shared_ptr<const Mesh> &mesh) {
  initSlot(slot);
  if (!fill(slot.buf, slot.mesh, slot.meshKeep, mesh)) return false;
  if (!tex.tex) glGenTextures(1, &tex.tex);
  if (tex.atlas != mesh->atlas.get()) {
    tex.mipLevels = uploadTexture(tex.tex, *mesh->atlas);
    tex.atlas = mesh->atlas.get();
    tex.atlasKeep = mesh->atlas;
  }
  return true;
}

/** A mesh not shown any more: a big structure's buffers are worth giving back. */
void release(MeshSlot &slot) {
  if (!slot.mesh) return;
  bufferData(slot.buf, nullptr, 0, nullptr, 0);
  slot.buf.noRoom = false;
  slot.mesh = nullptr;
  slot.meshKeep.reset();
}

/** A slot for each piece of the scene: the one that has it already, or one of a piece that is gone; none are left over. */
void arrange(const std::shared_ptr<const Scene> &scene) {
  if (gGL.scene == scene) return;
  std::vector<MeshSlot> slots(scene ? scene->size() : 0), old = std::move(gGL.ghosts);
  for (std::size_t i = 0; i < slots.size(); i++)
    for (auto &s : old)
      if (s.mesh && s.mesh == (*scene)[i].get()) {
        slots[i] = std::exchange(s, {});
        break;
      }
  auto next = old.begin();
  const auto another = [&] { // of the old ones not taken yet
    next = std::find_if(next, old.end(), [](const MeshSlot &s) { return s.buf.vao; });
    return next != old.end();
  };
  for (auto &s : slots)
    if (!s.buf.vao && another()) s = std::exchange(*next, {});
  while (another()) {
    glDeleteVertexArrays(1, &next->buf.vao);
    glDeleteBuffers(1, &next->buf.vbo);
    glDeleteBuffers(1, &next->buf.ibo);
    *next = {};
  }
  gGL.ghosts = std::move(slots);
  gGL.scene = scene;
}

/** False for a new context: the old objects went with the old one, everything is made again. */
bool enterContext(EGLContext ctx) {
  if (ctx == gGL.ctx && (!gGL.comp || stillThere(gGL.comp, "uKey", gGL.uKey))) return true;
  gGL = GL{};
  gGL.ctx = ctx;
  return false;
}

/**
 * Meshes seen with the same opacity, all in one pass: the blocks already built of all of them into the depth first,
 * then their faces (nearest surface only, back faces skipped where the mesh allows), then once over the frame.
 */
bool renderMeshes(std::vector<MeshDraw> &draws, float alpha, bool smooth, int w, int h) {
  if (!gGL.prog && !initGL()) return false;
  std::erase_if(draws, [&](MeshDraw &d) { return !cameraMatrix(d.cam, *d.view, d.mesh->origin, w, h, d.mvp); });
  if (draws.empty() || !ensureTarget(w, h)) return false;
  std::erase_if(draws, [](const MeshDraw &d) { return d.mesh->bounded && render::outOfView(d.mvp, d.mesh->low, d.mesh->high); });
  if (draws.empty()) return true; // nothing of them to be seen
  std::erase_if(draws, [](const MeshDraw &d) { return !upload(*d.slot, *d.tex, d.mesh); });
  if (draws.empty()) return false;

  const bool ms = smooth && ensureMsTarget(w, h); // several samples a pixel: smooth edges
  glBindFramebuffer(GL_FRAMEBUFFER, ms ? gGL.msFbo : gGL.fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_DITHER);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_SAMPLE_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glCullFace(GL_BACK);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClearDepthf(1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUseProgram(gGL.prog);
  glUniform1i(gGL.uTex, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  auto cull = [](const MeshDraw &d) {
    if (d.mesh->frontFaces) {
      glEnable(GL_CULL_FACE);
      glFrontFace(render::determinant(d.mvp) < 0 ? GL_CCW : GL_CW); // a mirroring matrix turns them over
    } else {
      glDisable(GL_CULL_FACE);
    }
  };
  // The blocks already built: only their depth, so the ghosts behind them are hidden (of every mesh: the world is
  // the same).
  glUniform1f(gGL.uSolid, 1);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  for (const auto &d : draws)
    if (const auto occ = std::min<std::size_t>(d.mesh->occluderIndexCount, d.mesh->indices.size())) {
      cull(d);
      glUniformMatrix4fv(gGL.uMvp, 1, GL_FALSE, d.mvp);
      glBindVertexArray(d.slot->buf.vao);
      glDrawElements(GL_TRIANGLES, GLsizei(occ), GL_UNSIGNED_INT, nullptr);
    }
  glUniform1f(gGL.uSolid, 0);
  glUniform1f(gGL.uFill, 0);
  enum class Part { Cutouts, Faces, Fill };
  auto faces = [&](const MeshDraw &d, Part part) {
    const auto &mesh = *d.mesh;
    const auto occ = std::min<std::size_t>(mesh.occluderIndexCount, mesh.indices.size()), hiding = mesh.hiding();
    const auto clear = std::min<std::size_t>(mesh.clearIndexCount, mesh.indices.size() - hiding);
    const auto from = part == Part::Cutouts ? occ : part == Part::Faces ? hiding : mesh.indices.size() - clear;
    const auto count = part == Part::Cutouts ? hiding - occ : part == Part::Faces ? mesh.indices.size() - hiding - clear : clear;
    if (!count) return;
    cull(d);
    glUniformMatrix4fv(gGL.uMvp, 1, GL_FALSE, d.mvp);
    const auto &a = *mesh.atlas;
    glUniform2f(gGL.uTileSize, float(a.tile) / float(a.width), float(a.tile) / float(a.height));
    glUniform1f(gGL.uOutline, d.view->outlines ? 1.0f : 0.0f);
    glUniform1f(gGL.uTint, std::clamp(d.view->tint, 0.0f, 1.0f));
    glBindTexture(GL_TEXTURE_2D, d.tex->tex);
    if (d.tex->mipLevels)
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smooth ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST);
    glBindVertexArray(d.slot->buf.vao);
    glDrawElements(GL_TRIANGLES, GLsizei(count), GL_UNSIGNED_INT, reinterpret_cast<const void *>(from * sizeof(std::uint32_t)));
  };
  for (const auto &d : draws) faces(d, Part::Cutouts); // doors, stairs, panes: with their holes
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  for (const auto &d : draws) faces(d, Part::Faces);
  // Tinted views: the clear parts of glass and the like, a see-through light blue over what is behind (the buffer
  // holds colours times opacity from here on; opaque pixels are the same either way).
  if (std::any_of(draws.begin(), draws.end(), [](const MeshDraw &d) { return d.view->tint > 0 && d.mesh->clearIndexCount; })) {
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glUniform1f(gGL.uFill, 1);
    for (const auto &d : draws)
      if (d.view->tint > 0) faces(d, Part::Fill);
    glUniform1f(gGL.uFill, 0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
  }
  glDisable(GL_CULL_FACE);
  if (ms && !gGL.msImplicit) { // the samples averaged into colorTex
    glBindFramebuffer(GL_READ_FRAMEBUFFER, gGL.msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gGL.fbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  // What is not needed any more: the GPU need not write it out.
  static constexpr GLenum kDone[2] = {GL_DEPTH_ATTACHMENT, GL_COLOR_ATTACHMENT0};
  glBindFramebuffer(GL_FRAMEBUFFER, ms ? gGL.msFbo : gGL.fbo);
  glInvalidateFramebuffer(GL_FRAMEBUFFER, ms && !gGL.msImplicit ? 2 : 1, kDone);

  composite(alpha, w, h);
  return true;
}

bool renderHelpers(const HelperMesh &mesh, const std::shared_ptr<const HelperMesh> &meshPtr, const View &view,
                   const CameraState &cam, int w, int h) {
  if (!gGL.help && !initHelpers()) return false;
  if (!fill(gGL.helpBuf, gGL.helpers, gGL.helpersKeep, meshPtr)) return false;
  if (gGL.font != mesh.font.get()) {
    uploadTexture(gGL.fontTex, *mesh.font);
    gGL.font = mesh.font.get();
    gGL.fontKeep = mesh.font;
  }
  float mvp[16];
  if (!cameraMatrix(cam, view, mesh.origin, w, h, mvp)) return false;
  if (!ensureTarget(w, h)) return false;
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClearDepthf(1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUseProgram(gGL.help);
  glUniformMatrix4fv(gGL.uHelpMvp, 1, GL_FALSE, mvp);
  glUniform1i(gGL.uFont, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindTexture(GL_TEXTURE_2D, gGL.fontTex);
  glBindVertexArray(gGL.helpBuf.vao);
  // The terrain around, as known: hides what is behind it.
  const auto occ = std::min<std::size_t>(mesh.occluderIndexCount, mesh.indices.size());
  if (occ) {
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDrawElements(GL_TRIANGLES, GLsizei(occ), GL_UNSIGNED_INT, nullptr);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  }
  if (mesh.indices.size() > occ)
    glDrawElements(GL_TRIANGLES, GLsizei(mesh.indices.size() - occ), GL_UNSIGNED_INT,
                   reinterpret_cast<const void *>(occ * sizeof(std::uint32_t)));
  compositeHelpers(mesh.kinds, w, h);
  return true;
}

/** The shapes: their nearest surface into our buffer, then over the frame with each pixel's own opacity. */
bool renderShapes(const ShapeMesh &mesh, const std::shared_ptr<const ShapeMesh> &meshPtr, const View &view,
                  const CameraState &cam, int w, int h) {
  if (!gGL.shape && !initShapes()) return false;
  if (!fill(gGL.shapeBuf, gGL.shapes, gGL.shapesKeep, meshPtr)) return false;
  float mvp[16];
  if (!cameraMatrix(cam, view, mesh.origin, w, h, mvp)) return false;
  if (!ensureTarget(w, h)) return false;
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClearDepthf(1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUseProgram(gGL.shape);
  glUniformMatrix4fv(gGL.uShapeMvp, 1, GL_FALSE, mvp);
  glBindVertexArray(gGL.shapeBuf.vao);
  glDrawElements(GL_TRIANGLES, GLsizei(mesh.indices.size()), GL_UNSIGNED_INT, nullptr);
  compositeBegin(w, h);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUniform4f(gGL.uKey, 0, 0, 0, 2);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  return true;
}

/** Lines in the world over the finished frame, `width` pixels wide. */
bool renderLines(const std::vector<entities::Line> &lines, float width, const View &view, const CameraState &cam, int w, int h) {
  if (!initComp()) return false;
  if (!gGL.line) {
    std::string err;
    gGL.line = link(kLineVs, kLineFs, err);
    if (!gGL.line) {
      setStatus("3D：线条着色器出错 " + err.substr(0, 120));
      return false;
    }
    glGenVertexArrays(1, &gGL.lineVao);
    glGenBuffers(1, &gGL.lineVbo);
    glBindVertexArray(gGL.lineVao);
    glBindBuffer(GL_ARRAY_BUFFER, gGL.lineVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, GLsizei(sizeof(LineVertex)), reinterpret_cast<const void *>(offsetof(LineVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, GLsizei(sizeof(LineVertex)),
                          reinterpret_cast<const void *>(offsetof(LineVertex, color)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, GLsizei(sizeof(LineVertex)), reinterpret_cast<const void *>(offsetof(LineVertex, side)));
  }
  const double eye[3] = {cam.position[0], cam.position[1], cam.position[2]};
  float m[16];
  if (!cameraMatrix(cam, view, eye, w, h, m)) return false;
  std::vector<LineVertex> v;
  v.reserve(lines.size() * 6);
  for (const auto &l : lines) {
    const auto clip = [&](const entities::Point &p) {
      const float d[3] = {float(p[0] - eye[0]), float(p[1] - eye[1]), float(p[2] - eye[2])};
      std::array<float, 3> out; // x, y, w
      for (std::size_t i = 0; i < 3; i++) {
        const std::size_t row = i == 2 ? 3 : i;
        out[i] = m[row] * d[0] + m[4 + row] * d[1] + m[8 + row] * d[2] + m[12 + row];
      }
      return out;
    };
    auto a = clip(l.a), b = clip(l.b);
    constexpr float kNear = 0.05f;
    if (a[2] < kNear && b[2] < kNear) continue;
    if (a[2] < kNear || b[2] < kNear) { // only the part in front of the camera
      auto &behind = a[2] < kNear ? a : b;
      const auto &front = a[2] < kNear ? b : a;
      const float t = (kNear - front[2]) / (behind[2] - front[2]);
      for (std::size_t i = 0; i < 3; i++) behind[i] = front[i] + (behind[i] - front[i]) * t;
    }
    // In pixels from the middle of the screen: half the width to each side, and as much past the ends (closed corners).
    const float ax = a[0] / a[2] * float(w) / 2, ay = a[1] / a[2] * float(h) / 2, bx = b[0] / b[2] * float(w) / 2,
                by = b[1] / b[2] * float(h) / 2;
    float dx = bx - ax, dy = by - ay;
    const float length = std::sqrt(dx * dx + dy * dy), half = width / 2, out = half + 0.5f;
    if (!std::isfinite(length)) continue;
    if (length > 1e-3f) dx *= out / length, dy *= out / length;
    else dx = out, dy = 0;
    const auto corner = [&](float x, float y, float side) {
      const std::uint32_t c = l.color; // ARGB
      v.push_back({{x / (float(w) / 2), y / (float(h) / 2)},
                   {std::uint8_t(c >> 16), std::uint8_t(c >> 8), std::uint8_t(c), std::uint8_t(c >> 24)}, {side, half}});
    };
    const float at[4][2] = {{ax - dx - dy, ay - dy + dx}, {ax - dx + dy, ay - dy - dx}, {bx + dx - dy, by + dy + dx}, {bx + dx + dy, by + dy - dx}};
    for (const int i : {0, 1, 2, 2, 1, 3}) corner(at[i][0], at[i][1], i % 2 ? -out : out);
  }
  if (v.empty()) return true;
  compositeBegin(w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUseProgram(gGL.line);
  glBindVertexArray(gGL.lineVao);
  glBindBuffer(GL_ARRAY_BUFFER, gGL.lineVbo);
  clearErrors();
  glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(LineVertex)), v.data(), GL_STREAM_DRAW);
  if (glGetError() != GL_NO_ERROR) return true; // no room: not this frame
  glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size()));
  return true;
}

thread_local bool tInSwap = false;

void drawFrame(EGLDisplay dpy, EGLSurface surf) {
  const auto idle = [] { gLastIdleMs = nowMs(); };
  if (screen::hideHud()) return idle(); // a chest, the inventory, the pause menu… is over the world
  std::shared_ptr<const Scene> scene;
  std::shared_ptr<const HelperMesh> helpers;
  std::shared_ptr<const ShapeMesh> shapes;
  std::shared_ptr<const Mesh> entities;
  std::vector<std::shared_ptr<const Mesh>> extras;
  View view, helperView, shapeView, entityView, extraView, boxView;
  float boxWidth = 0;
  {
    std::lock_guard lock(gMutex);
    extras = gExtras;
    extraView = gExtraView;
    scene = gScene;
    view = gView;
    entities = gEntities;
    entityView = gEntityView;
    helpers = gHelpers;
    helperView = gHelperView;
    shapes = gShapes;
    shapeView = gShapeView;
    boxWidth = gBoxWidth;
    boxView = gBoxView;
  }
  const auto bodies = boxWidth > 0 ? entities::now() : std::vector<entities::Body>{};
  const auto drawable = [](const std::shared_ptr<const Mesh> &m) { return m && m->atlas && !m->atlas->rgba.empty(); };
  const auto hasFaces = [](const std::shared_ptr<const Mesh> &m) { return m->indices.size() > m->hiding(); };
  // Pieces with nothing but blocks already built hide what is behind them in the others: only a scene of these is nothing.
  if (scene && (!std::all_of(scene->begin(), scene->end(), drawable) || std::none_of(scene->begin(), scene->end(), hasFaces)))
    scene.reset();
  if (helpers && (helpers->indices.size() <= helpers->occluderIndexCount || !helpers->font ||
                  helpers->font->rgba.empty()))
    helpers.reset();
  if (shapes && shapes->indices.empty()) shapes.reset();
  if (entities && (entities->indices.empty() || !entities->atlas || entities->atlas->rgba.empty())) entities.reset();
  std::erase_if(extras, [&](const std::shared_ptr<const Mesh> &m) { return !drawable(m) || !hasFaces(m); });
  if (extras.size() > kMaxExtraMeshes) extras.resize(kMaxExtraMeshes);
  const auto unused = [&](const MeshSlot &slot, bool shown) { return slot.mesh && !shown; };
  bool leftover = (gGL.scene && !scene) || unused(gGL.entities, bool(entities));
  for (std::size_t i = 0; i < gGL.extras.size(); i++) leftover |= unused(gGL.extras[i], i < extras.size());
  if (leftover)
    if (const EGLContext ctx = eglGetCurrentContext(); ctx != EGL_NO_CONTEXT) {
      if (enterContext(ctx)) {
        SavedState saved;
        saved.save();
        if (!scene) arrange(nullptr);
        if (!entities) release(gGL.entities);
        for (std::size_t i = extras.size(); i < gGL.extras.size(); i++) release(gGL.extras[i]);
        saved.restore();
      }
    }
  if (!scene && !helpers && !shapes && !entities && extras.empty() && bodies.empty()) return idle();
  if (!scene) view = !extras.empty() ? extraView : helpers ? helperView : shapes ? shapeView : entities ? entityView : boxView;
  const auto cam = cameraFramesAgo(view.lagFrames);
  if (!cam.valid) return idle();
  // Menus: the world is not drawn and its camera stops changing (the last one stays valid).
  static std::uint64_t lastCamFrame = 0;
  static Clock::time_point lastCamChange{};
  const auto now = Clock::now();
  if (cam.frame != lastCamFrame) {
    lastCamFrame = cam.frame;
    lastCamChange = now;
  }
  if (now - lastCamChange > std::chrono::milliseconds(300)) return idle();
  const EGLContext ctx = eglGetCurrentContext();
  if (ctx == EGL_NO_CONTEXT) return;
  EGLint w = 0, h = 0;
  if (!eglQuerySurface(dpy, surf, EGL_WIDTH, &w) || !eglQuerySurface(dpy, surf, EGL_HEIGHT, &h) || w <= 0 || h <= 0)
    return;
  enterContext(ctx);
  if (gGL.failed) { // a lost context perhaps, about to be made anew: a few times more
    if (gGL.fails >= 5 || now < gGL.retryAt) return;
    gGL.failed = false;
  }
  clearErrors();
  SavedState saved;
  saved.save();
  // The ghost blocks, the other projections and the entities: one pass for those seen alike (usually all).
  std::vector<MeshDraw> draws;
  auto add = [&](MeshSlot &slot, AtlasSlot &tex, const std::shared_ptr<const Mesh> &m, const View &v) {
    const auto c = v.lagFrames == view.lagFrames ? cam : cameraFramesAgo(v.lagFrames);
    if (c.valid) draws.push_back({&slot, &tex, m, &v, c, {}});
  };
  if (scene) {
    arrange(scene);
    for (std::size_t i = 0; i < scene->size(); i++) add(gGL.ghosts[i], gGL.ghostTex, (*scene)[i], view);
  }
  for (std::size_t i = 0; i < extras.size(); i++) add(gGL.extras[i], gGL.extraTex[i], extras[i], extraView);
  if (entities) add(gGL.entities, gGL.entityTex, entities, entityView);
  bool ok = true, meshesOk = false;
  while (!draws.empty() && !gGL.failed) {
    const float alpha = std::clamp(draws.front().view->alpha, 0.1f, 1.0f);
    const bool smooth = draws.front().view->smooth;
    std::vector<MeshDraw> batch, rest;
    for (auto &d : draws)
      (std::clamp(d.view->alpha, 0.1f, 1.0f) == alpha && d.view->smooth == smooth ? batch : rest).push_back(d);
    draws = std::move(rest);
    if (renderMeshes(batch, alpha, smooth, w, h)) meshesOk = true;
    else if (!gGL.prog) gGL.failed = true;
  }
  const bool anyMesh = scene || !extras.empty() || entities;
  if (anyMesh) ok = meshesOk;
  if (helpers && !gGL.failed) {
    const auto hcam = helperView.lagFrames == view.lagFrames ? cam : cameraFramesAgo(helperView.lagFrames);
    const bool hok = hcam.valid && renderHelpers(*helpers, helpers, helperView, hcam, w, h);
    if (!hok && !gGL.help) gGL.failed = true;
    ok = anyMesh ? ok : hok;
  }
  if (shapes && !gGL.failed) {
    const auto scam = shapeView.lagFrames == view.lagFrames ? cam : cameraFramesAgo(shapeView.lagFrames);
    const bool sok = scam.valid && renderShapes(*shapes, shapes, shapeView, scam, w, h);
    if (!sok && !gGL.shape) gGL.failed = true;
    ok = anyMesh || helpers ? ok : sok;
  }
  if (!bodies.empty() && !gGL.failed) {
    const auto bcam = boxView.lagFrames == view.lagFrames ? cam : cameraFramesAgo(boxView.lagFrames);
    const float width = boxView.overlayH > 0 ? boxWidth * float(h) / boxView.overlayH : boxWidth;
    const bool bok = bcam.valid && renderLines(entities::lines(bodies, {bcam.position[0], bcam.position[1], bcam.position[2]}),
                                               std::max(1.0f, width), boxView, bcam, w, h);
    if (!bok && !gGL.line) gGL.failed = true;
    ok = anyMesh || helpers || shapes ? ok : bok;
  }
  saved.restore();
  if (gGL.failed) gGL.fails++, gGL.retryAt = now + std::chrono::seconds(1);
  if (ok) {
    gLastDrawMs = nowMs();
    if (gFrames.fetch_add(1) % 30 == 0) {
      char smooth[40] = "关";
      if (view.smooth && gGL.msBroken)
        std::snprintf(smooth, sizeof(smooth), "不支持");
      else if (view.smooth)
        std::snprintf(smooth, sizeof(smooth), "%d×%s", gGL.msSamples, gGL.msImplicit ? "" : "（复制）");
      const auto noRoomFor = [](const MeshSlot &m) { return m.buf.noRoom; };
      const bool noRoom = std::any_of(gGL.ghosts.begin(), gGL.ghosts.end(), noRoomFor) || noRoomFor(gGL.entities) ||
                          gGL.helpBuf.noRoom || gGL.shapeBuf.noRoom ||
                          std::any_of(gGL.extras.begin(), gGL.extras.end(), noRoomFor);
      char buf[440];
      std::snprintf(buf, sizeof(buf),
                    "3D：%s 画面 %d×%d 界面 %.0f×%.0f 游戏视口 %d×%d FOV %.1f° 宽高比 %.3f（%s，游戏 %.3f） 延迟 %d 帧 平滑 %s",
                    noRoom ? "显存不够，有的画不出来" : "正在绘制",
                    w, h, double(view.overlayW), double(view.overlayH), saved.viewport[2], saved.viewport[3],
                    gUsed.fovDeg, gUsed.aspect, gUsed.aspectFrom, double(cam.aspect), view.lagFrames, smooth);
      setStatus(buf);
    }
  }
}

/** All of ours, over the frame about to be shown. */
void drawOurs(EGLDisplay dpy, EGLSurface surf) {
  if (tInSwap) return; // one swap calling the other
  guarded("画投影", [&] { drawFrame(dpy, surf); });
  guarded("画界面", [&] { overlay::drawInFrame(dpy, surf); });
}

EGLBoolean swapDetour(EGLDisplay dpy, EGLSurface surf) {
  void *orig = __atomic_load_n(&gOrigSwap, __ATOMIC_ACQUIRE);
  drawOurs(dpy, surf);
  tInSwap = true;
  const auto r = reinterpret_cast<SwapFn>(orig)(dpy, surf);
  tInSwap = false;
  return r;
}

EGLBoolean swapDamageDetour(EGLDisplay dpy, EGLSurface surf, EGLint *rects, EGLint n) {
  void *orig = __atomic_load_n(&gOrigSwapDamage, __ATOMIC_ACQUIRE);
  drawOurs(dpy, surf);
  tInSwap = true;
  const auto r = reinterpret_cast<SwapDamageFn>(orig)(dpy, surf, rects, n);
  tInSwap = false;
  return r;
}

} // namespace

namespace {

struct Found {
  std::uintptr_t bias = 0;
  const ElfW(Phdr) *phdr = nullptr;
  int phnum = 0;
};

int findGame(dl_phdr_info *info, std::size_t, void *data) {
  if (!info->dlpi_name || !std::string_view(info->dlpi_name).ends_with("libminecraftpe.so")) return 0;
  auto *f = static_cast<Found *>(data);
  f->bias = info->dlpi_addr;
  f->phdr = info->dlpi_phdr;
  f->phnum = info->dlpi_phnum;
  return 1;
}

/**
 * Points the game library's import slots (PLT GOT) for `name` at `detour`: no code is changed, the game's own
 * calls go through the slot. The slot's old value goes to *original first. Returns how many slots changed.
 */
int patchImport(const Found &f, const char *name, void *detour, void **original) {
  const ElfW(Dyn) *dyn = nullptr;
  for (int i = 0; i < f.phnum; i++)
    if (f.phdr[i].p_type == PT_DYNAMIC) dyn = reinterpret_cast<const ElfW(Dyn) *>(f.bias + f.phdr[i].p_vaddr);
  if (!dyn) return 0;
  std::uintptr_t jmprel = 0, symtab = 0, strtab = 0;
  std::size_t pltSize = 0;
  for (auto *d = dyn; d->d_tag != DT_NULL; d++) {
    switch (d->d_tag) {
    case DT_JMPREL: jmprel = d->d_un.d_ptr; break;
    case DT_PLTRELSZ: pltSize = d->d_un.d_val; break;
    case DT_SYMTAB: symtab = d->d_un.d_ptr; break;
    case DT_STRTAB: strtab = d->d_un.d_ptr; break;
    default: break;
    }
  }
  if (!jmprel || !symtab || !strtab || !pltSize) return 0;
  // Android's linker leaves these as link-time addresses.
  auto fix = [&](std::uintptr_t a) { return a < f.bias ? a + f.bias : a; };
  const auto *rel = reinterpret_cast<const ElfW(Rela) *>(fix(jmprel));
  const auto *syms = reinterpret_cast<const ElfW(Sym) *>(fix(symtab));
  const char *strs = reinterpret_cast<const char *>(fix(strtab));
  const std::size_t page = std::size_t(sysconf(_SC_PAGESIZE));
  int patched = 0;
  for (std::size_t i = 0; i < pltSize / sizeof(ElfW(Rela)); i++) {
#if defined(__aarch64__)
    constexpr auto kJumpSlot = R_AARCH64_JUMP_SLOT;
#else
    constexpr auto kJumpSlot = R_X86_64_JUMP_SLOT; // host tests
#endif
    if (ELF64_R_TYPE(rel[i].r_info) != kJumpSlot) continue;
    if (std::strcmp(strs + syms[ELF64_R_SYM(rel[i].r_info)].st_name, name) != 0) continue;
    auto **slot = reinterpret_cast<void **>(f.bias + rel[i].r_offset);
    const auto pageStart = reinterpret_cast<std::uintptr_t>(slot) & ~(page - 1);
    if (mprotect(reinterpret_cast<void *>(pageStart), page, PROT_READ | PROT_WRITE) != 0) continue;
    if (!__atomic_load_n(original, __ATOMIC_ACQUIRE)) __atomic_store_n(original, *slot, __ATOMIC_RELEASE);
    __atomic_store_n(slot, detour, __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void *>(pageStart), page, PROT_READ);
    patched++;
  }
  return patched;
}

} // namespace

bool install(std::string &status) {
  if (gInstalled) return true;
  Found f;
  dl_iterate_phdr(&findGame, &f);
  if (!f.phdr) {
    status = "3D：没找到游戏库";
    return false;
  }
  gInstalled = true;
  const int n = patchImport(f, "eglSwapBuffers", reinterpret_cast<void *>(&swapDetour), &gOrigSwap) +
                patchImport(f, "eglSwapBuffersWithDamageKHR", reinterpret_cast<void *>(&swapDamageDetour),
                            &gOrigSwapDamage);
  gHookedSlots = n;
  status = n ? "3D：已接上，等待画面" : "3D：游戏不经过 eglSwapBuffers，用不了";
  setStatus(status);
  return true;
}

void setHelpers(std::shared_ptr<const HelperMesh> mesh, const View &view) {
  std::lock_guard lock(gMutex);
  gHelpers = std::move(mesh);
  gHelperView = view;
}

void setBoxes(float width, const View &view) {
  std::lock_guard lock(gMutex);
  gBoxWidth = width;
  gBoxView = view;
}

void setShapes(std::shared_ptr<const ShapeMesh> mesh, const View &view) {
  std::lock_guard lock(gMutex);
  gShapes = std::move(mesh);
  gShapeView = view;
}

void setExtraScenes(std::vector<std::shared_ptr<const Mesh>> meshes, const View &view) {
  std::lock_guard lock(gMutex);
  gExtras = std::move(meshes);
  gExtraView = view;
}

void setEntities(std::shared_ptr<const Mesh> mesh, const View &view) {
  std::lock_guard lock(gMutex);
  gEntities = std::move(mesh);
  gEntityView = view;
}

bool installed() { return gInstalled; }

bool swapHooked() { return gHookedSlots > 0; }

void setScene(std::shared_ptr<const Scene> scene, const View &view) {
  std::lock_guard lock(gMutex);
  gScene = std::move(scene);
  gView = view;
}

std::uint64_t frames() { return gFrames.load(); }

bool active() { return gInstalled && nowMs() - gLastDrawMs.load() < 1000; }

bool stuck() { return !active() && nowMs() - gLastIdleMs.load() > 1000; }

std::string status() {
  std::lock_guard lock(gMutex);
  return gStatus + "  帧 " + std::to_string(gFrames.load());
}

} // namespace lamium::game::ghostgl
