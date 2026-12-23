#pragma once

// The GL state TechKi's drawing inside the game's frame changes, saved first and put back afterwards: the game caches
// its own GL state. Render thread only.

#include <GLES3/gl3.h>

namespace lamium::game {

/**
 * Whether what was made in this context is still there: after the game was away in the background a new context can
 * have the old one's address. Asked by a program of ours: `at` is where it has `uniform`.
 */
inline bool stillThere(GLuint program, const char *uniform, GLint at) {
  return glIsProgram(program) && glGetUniformLocation(program, uniform) == at;
}

/** Forgets the errors so far. Not without end: a lost context can report the same one forever. */
inline void clearErrors() {
  for (int i = 0; i < 32 && glGetError() != GL_NO_ERROR; i++) {
  }
}

/** Put back at the latest when it goes out of scope. */
struct SavedState {
  GLint program, vao, arrayBuf, activeTex, tex0, sampler0, drawFbo, readFbo, rbo, viewport[4];
  GLint blendSrcRgb, blendDstRgb, blendSrcA, blendDstA, blendEqRgb, blendEqA, depthFunc, unpackAlign, unpackBuf,
      unpackRow, unpackSkipPx, unpackSkipRows, cullMode, frontFace;
  GLboolean blend, depthTest, cull, scissor, stencil, dither, polyOffset, alphaCoverage, sampleCoverage, rasterDiscard,
      depthMask, colorMask[4];
  GLfloat clearColor[4], clearDepth;
  bool saved = false;

  SavedState() = default;
  SavedState(const SavedState &) = delete;
  SavedState &operator=(const SavedState &) = delete;
  ~SavedState() { restore(); }

  void save() {
    saved = true;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuf);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0);
    glGetIntegerv(GL_SAMPLER_BINDING, &sampler0);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &rbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
    glGetIntegerv(GL_FRONT_FACE, &frontFace);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuf);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRow);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPx);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
    blend = glIsEnabled(GL_BLEND);
    depthTest = glIsEnabled(GL_DEPTH_TEST);
    cull = glIsEnabled(GL_CULL_FACE);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    stencil = glIsEnabled(GL_STENCIL_TEST);
    dither = glIsEnabled(GL_DITHER);
    polyOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    alphaCoverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    sampleCoverage = glIsEnabled(GL_SAMPLE_COVERAGE);
    rasterDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
  }

  static void set(GLenum cap, GLboolean on) { on ? glEnable(cap) : glDisable(cap); }

  void restore() {
    if (!saved) return;
    saved = false;
    glUseProgram(GLuint(program));
    glBindVertexArray(GLuint(vao));
    glBindBuffer(GL_ARRAY_BUFFER, GLuint(arrayBuf));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, GLuint(tex0));
    glBindSampler(0, GLuint(sampler0));
    glActiveTexture(GLenum(activeTex));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(drawFbo));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(readFbo));
    glBindRenderbuffer(GL_RENDERBUFFER, GLuint(rbo));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBlendFuncSeparate(GLenum(blendSrcRgb), GLenum(blendDstRgb), GLenum(blendSrcA), GLenum(blendDstA));
    glBlendEquationSeparate(GLenum(blendEqRgb), GLenum(blendEqA));
    glDepthFunc(GLenum(depthFunc));
    glCullFace(GLenum(cullMode));
    glFrontFace(GLenum(frontFace));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpackBuf));
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRow);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPx);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
    set(GL_BLEND, blend);
    set(GL_DEPTH_TEST, depthTest);
    set(GL_CULL_FACE, cull);
    set(GL_SCISSOR_TEST, scissor);
    set(GL_STENCIL_TEST, stencil);
    set(GL_DITHER, dither);
    set(GL_POLYGON_OFFSET_FILL, polyOffset);
    set(GL_SAMPLE_ALPHA_TO_COVERAGE, alphaCoverage);
    set(GL_SAMPLE_COVERAGE, sampleCoverage);
    set(GL_RASTERIZER_DISCARD, rasterDiscard);
    glDepthMask(depthMask);
    glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    glClearDepthf(clearDepth);
  }
};

} // namespace lamium::game
