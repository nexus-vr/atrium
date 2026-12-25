#pragma once

#include <glm/glm.hpp>
#include <string>

namespace zennist {

/** The room around the user: a sky (an equirectangular picture, or a
 * gradient) and a floor pattern. One lives in each folder
 * <environments>/<name>/ as env.toml (+ the sky picture); the chosen name is
 * in ~/.config/zen-desktop/environment. Colours are sRGB, 0..1. */
struct Environment {
  std::string name = "vanta";
  std::string sky_image;  // absolute path; empty: the gradient below
  glm::vec3 zenith = glm::vec3(0.f);       // #000000
  glm::vec3 horizon = glm::vec3(0.090f);   // #171717
  glm::vec3 below = glm::vec3(0.039f);     // #0a0a0a

  int floor_style = 1;  // 0: none, 1: dots, 2: grid lines
  glm::vec3 floor_base = glm::vec3(0.039f);  // #0a0a0a
  glm::vec3 floor_mark = glm::vec3(0.149f);  // #262626
  float spacing = 0.125f;                    // between dots / lines (m)
  float mark_size = 0.009f;                  // dot radius / line half width
  float fade_start = 1.2f;                   // the pattern fades out ...
  float fade_end = 3.0f;                     // ... by here (m from centre)
  glm::vec3 edge = glm::vec3(0.1674f);  // the floor's rim (linear 5/255)

  /** Reads the chosen environment; on any problem keeps the defaults
   * (Vanta), so the room always comes up. */
  void Load();

  static std::string ChosenName();
};

}  // namespace zennist
