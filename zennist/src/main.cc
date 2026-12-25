#include <zukou.h>

#include <algorithm>
#include <cstring>
#include <cxxopts.hpp>
#include <iostream>
#include <string>

#include <signal.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <cstdio>

#include "config.h"
#include "desk.h"
#include "environment.h"
#include "floor-edge.h"
#include "floor.h"
#include "jpeg-texture.h"
#include "landscape.h"
#include "launcher_icons.h"
#include "log.h"
#include "roof.h"
#include "sphere.h"

namespace {
constexpr char roofModelPath[] = ZENNIST_ASSET_DIR "/roof/zennist_roof.gltf";
constexpr char deskModelPath[] = ZENNIST_ASSET_DIR "/desk/desk.gltf";
}  // namespace

namespace zennist {

enum class Theme {
  Nami,  // waves
  Oka,   // hills
  Kumo   // clouds
};

glm::vec4
RgbColor(float r, float g, float b)
{
  return glm::vec4(r / 255, g / 255, b / 255, 1);
}

class Application final : public zukou::IExpansiveDelegate,
                          public zukou::ISystemDelegate
{
 public:
  DISABLE_MOVE_AND_COPY(Application);
  Application(Theme theme, Config* config)
      : theme_(theme),
        config_(config),
        system_(this),
        space_(&system_, this),
        landscape1_(&system_, &space_),
        landscape2_(&system_, &space_),
        landscape3_(&system_, &space_),
        floor_(&system_, &space_, 3.f),
        floorUnder_(&system_, &space_, 4.5f),
        floorEdge_(&system_, &space_),
        floorEdgeUnder_(&system_, &space_),
        bg_(&system_, &space_, 8),
        roof_(&system_, &space_),
        desk_(&system_, &space_),
        launcher_icons_(&system_, &space_){};

  std::string GetTexturePath(const char* name)
  {
    std::string str = ZENNIST_ASSET_DIR;
    switch (theme_) {
      case Theme::Nami:
        str += "/blue_";
        break;
      case Theme::Oka:
        str += "/green_";
        break;
      case Theme::Kumo:
        str += "/white_";
        break;
      default:
        str += "/blue_";
        break;
    }
    str += name;
    str += ".jpg";
    return str;
  }

  bool Init()
  {
    if (!system_.Init()) return false;
    if (!space_.Init()) return false;
    // the room: the chosen environment's sky and floor (see shaders/)
    zennist::Environment env;
    env.Load();
    env_ = env;
    bool picture = !env.sky_image.empty();
    std::string sky = picture ? env.sky_image : GetTexturePath("sky_shrink");
    if (!bg_.Render(990, glm::mat4(1), sky.c_str())) return false;
    if (!floor_.Render(1.f, glm::translate(glm::mat4(1), glm::vec3(0, 0, 0))))
      return false;
    if (!floorEdge_.Render(
            3.f, glm::translate(glm::mat4(1), glm::vec3(0, .01f, 0))))
      return false;
    Apply(env);
    // No desk: the room is just the sky and the dotted floor.
    // The floor dock is gone: apps live in the top bar and the launcher.

    space_.Commit();

    return true;
  }

  int Run() { return system_.Run(); }

  /** Sets the sky and floor to `env` (after Init's Render calls). */
  void Apply(const zennist::Environment& env)
  {
    bool picture = !env.sky_image.empty();
    if (picture && !bg_.SetPicture(env.sky_image)) {
      ZennistError("Failed to load %s", env.sky_image.c_str());
      picture = false;  // the gradient still comes up
    }
    float b = brightness_;
    bg_.SetSky(picture, env.zenith * b, env.horizon * b, env.below * b, b);
    floor_.SetPattern(env.floor_style, env.floor_base * b, env.floor_mark * b,
        env.spacing, env.mark_size, env.fade_start, env.fade_end);
    floorEdge_.SetColor(env.edge * b);
  }

  /** The room's brightness (1 = as designed). Zen dims it while a window is
   * a theatre screen: it writes the level to $XDG_RUNTIME_DIR/zennist-brightness
   * and sends SIGUSR2. */
  void Dim()
  {
    float level = 1.f;
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime != nullptr) {
      std::string path = std::string(runtime) + "/zennist-brightness";
      if (FILE* fp = fopen(path.c_str(), "r")) {
        if (fscanf(fp, "%f", &level) != 1) level = 1.f;
        fclose(fp);
      }
    }
    if (level < 0.05f) level = 0.05f;
    if (level > 1.f) level = 1.f;
    if (level == brightness_) return;
    brightness_ = level;
    Apply(env_);
    space_.Commit();
    ZennistInfo("room brightness %.2f", level);
  }

  /** The room changes in the objects already shown, never new ones: the
   * headset draws objects in the order they were made, and the room must
   * stay first, behind every window's see-through edges. */
  void Reload()
  {
    zennist::Environment env;
    env.Load();
    env_ = env;
    Apply(env);
    space_.Commit();
    bg_.DropOldPicture();  // after the commit that stopped using it
    ZennistInfo("environment: %s (changed in place)", env.name.c_str());
  }

  zukou::System* system() { return &system_; }

  void Shutdown() override { system_.Terminate(EXIT_SUCCESS); }

  void RayEnter(uint32_t /*serial*/, zukou::VirtualObject* /*virtual_object*/,
      glm::vec3 /*origin*/, glm::vec3 /*direction*/) override
  {}

  void RayLeave(
      uint32_t /*serial*/, zukou::VirtualObject* /*virtual_object*/) override
  {
  }

  void RayMotion(
      uint32_t /*time*/, glm::vec3 /*origin*/, glm::vec3 /*direction*/) override
  {
  }

  void RayButton(uint32_t /*serial*/, uint32_t /*time*/, uint32_t /*button*/,
      bool /*pressed*/) override
  {
  }

  void RayAxisFrame(const zukou::RayAxisEvent& /*event*/) override{};

 private:
  Theme theme_;
  Config* config_;
  zennist::Environment env_;
  float brightness_ = 1.f;

  zukou::System system_;
  zukou::Expansive space_;

  Landscape landscape1_;
  Landscape landscape2_;
  Landscape landscape3_;
  Floor floor_;
  Floor floorUnder_;
  FloorEdge floorEdge_;
  FloorEdge floorEdgeUnder_;
  Sphere bg_;
  Roof roof_;
  Desk desk_;
  LauncherIcons launcher_icons_;
};

}  // namespace zennist

std::string
Lower(std::string& target)
{
  std::string lower_name = target;
  std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
      [](unsigned char c) { return std::tolower(c); });

  return lower_name;
}

bool
Parse(int argc, char* argv[], zennist::Theme* theme)
{
  std::unique_ptr<cxxopts::Options> allocated(
      new cxxopts::Options(argv[0], " - a zen's default desk Expansive"));
  auto& options = *allocated;

  options.add_options()         //
      ("h,help", "Print help")  //
      ("t,theme", "Set theme: Nami(default), Oka, Kumo",
          cxxopts::value<std::string>());

  cxxopts::ParseResult result;
  try {
    result = options.parse(argc, argv);
  } catch (const cxxopts::exceptions::exception& e) {
    std::cerr << "error parsing options: " << e.what() << std::endl;
    std::cerr << std::endl;

    std::cerr << options.help() << std::endl;
    return false;
  }

  if (result.unmatched().size() > 0) {
    std::cerr << "Unmatched options: ";
    for (const auto& option : result.unmatched()) {
      std::cerr << "'" << option << "' ";
    }
    std::cerr << std::endl;
    std::cerr << std::endl;

    std::cerr << options.help() << std::endl;
    return false;
  }

  if (result.count("help")) {
    std::cout << options.help() << std::endl;
    return false;
  }

  *theme = zennist::Theme::Nami;
  if (result.count("t")) {
    auto theme_name = result["t"].as<std::string>();
    auto lower_theme_name = Lower(theme_name);

    if (std::strcmp(lower_theme_name.c_str(), "oka") == 0)
      *theme = zennist::Theme::Oka;
    else if (std::strcmp(lower_theme_name.c_str(), "kumo") == 0)
      *theme = zennist::Theme::Kumo;
    else if (std::strcmp(lower_theme_name.c_str(), "nami") == 0)
      *theme = zennist::Theme::Nami;
    else {
      std::cerr << "Unknown theme is specified.: " << theme_name << std::endl;
      std::cerr << std::endl;

      std::cerr << options.help() << std::endl;
      return false;
    }
  }

  return true;
}

namespace {

/** SIGUSR1 means "the chosen room changed". It is blocked from the start
 * (its default would end zennist, and Zen ends the session with it) and
 * read from a signalfd in the event loop. */
void
BlockReloadSignal()
{
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  sigaddset(&set, SIGUSR2);  // "dim the room" (theatre)
  sigprocmask(SIG_BLOCK, &set, nullptr);
}

/** Says (in $XDG_RUNTIME_DIR/zennist.pid) that this zennist can change
 * rooms, so zen-environment knows SIGUSR1 is safe to send. */
void
AnnounceReload()
{
  const char* runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime == nullptr) return;
  std::string path = std::string(runtime) + "/zennist.pid";
  FILE* fp = fopen(path.c_str(), "w");
  if (fp == nullptr) return;
  fprintf(fp, "%d reload dim\n", (int)getpid());
  fclose(fp);
}

}  // namespace

int
main(int argc, char* argv[])
{
  BlockReloadSignal();

  zennist::Config config;
  zennist::Theme theme;

  if (!Parse(argc, argv, &theme)) return EXIT_FAILURE;

  if (!config.Load()) {
    ZennistError("Failed to load config.");
    return EXIT_FAILURE;
  }

  zennist::Application app(theme, &config);

  if (!app.Init()) return EXIT_FAILURE;

  sigset_t reload_set;
  sigemptyset(&reload_set);
  sigaddset(&reload_set, SIGUSR1);
  sigaddset(&reload_set, SIGUSR2);
  int reload_fd = signalfd(-1, &reload_set, SFD_NONBLOCK | SFD_CLOEXEC);
  if (reload_fd >= 0 && app.system()->WatchFd(reload_fd, [&app, reload_fd]() {
        struct signalfd_siginfo info;
        bool reload = false, dim = false;
        while (read(reload_fd, &info, sizeof info) == sizeof info) {
          if (info.ssi_signo == SIGUSR1) reload = true;
          if (info.ssi_signo == SIGUSR2) dim = true;
        }
        if (reload) app.Reload();
        if (dim) app.Dim();
      })) {
    AnnounceReload();
  }

  return app.Run();
}
