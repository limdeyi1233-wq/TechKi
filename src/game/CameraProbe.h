// Hooks LevelRendererPlayer::frameUpdate and reads the camera it holds each frame.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace lamium::game {

struct CameraState {
  bool valid = false;
  float position[3]{};
  float right[3]{}, up[3]{}, forward[3]{};
  float aspect = 0, fov = 0, zNear = 0, zFar = 0;
  std::uint64_t frame = 0;
  // Where the player is: the eyes (the camera's place, but for the third person) and the soles of the feet. While the
  // soul is out of the body: the soul's place.
  float eyes[3]{};
  float feet = 0;
};

/** Installs the hook once the game library is loaded. Safe to call repeatedly; returns true when installed. */
bool installCameraProbe(std::string &status);

/** Latest camera; valid == false until a camera has been found. */
CameraState latestCamera();

/**
 * How far a place is from the eyes of the one who plays on this device (the body's, wherever the soul is), in blocks.
 * Negative: not known at the moment, no picture was drawn for a second (a world or dimension is being loaded). 0: this
 * device's player could not be found at all so far, there is no telling. Any thread.
 */
float fromOwnEyes(const float (&place)[3]);

/** The camera of n frames before the latest (the latest when that one is not kept): frames are prepared ahead. */
CameraState cameraFramesAgo(int n);

struct CameraProbeInfo {
  bool installed = false;
  bool inWorld = false;
  bool cameraFound = false;
  std::uint64_t frames = 0;
  std::uint64_t scans = 0;
};

CameraProbeInfo cameraProbeInfo();

/** "投影候选：1=70.0°✓  2=130.0°": the perspective matrices found and which one is used; empty if none. */
std::string cameraProjectionCandidates();

/** Which projection matrix to use: -1 = automatic, otherwise its number minus one. */
void setProjectionChoice(int index);

/** One-line status for the overlay. */
std::string cameraProbeStatus();

/** When no camera was found: what the looser scans saw, a few short lines for the overlay. */
std::vector<std::string> cameraProbeDiagnostics();

/** Writes the renderer object's memory and what was found to a text file, for working out offsets. */
bool dumpCameraProbe(const std::filesystem::path &file, std::string &error);

} // namespace lamium::game
