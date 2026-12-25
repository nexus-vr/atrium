#include "environment.h"

#include <jpeglib.h>
#include <pwd.h>
#include <setjmp.h>
#include <tomlc17.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "log.h"

namespace zennist {

namespace {

std::string
ConfigHome()
{
  const char *xdg = getenv("XDG_CONFIG_HOME");
  if (xdg && *xdg) return xdg;
  const char *home = getenv("HOME");
  if (home == nullptr) {
    struct passwd *pw = getpwuid(getuid());
    home = pw ? pw->pw_dir : "";
  }
  return std::string(home) + "/.config";
}

bool
FileExists(const std::string &path)
{
  return access(path.c_str(), R_OK) == 0;
}

struct ProbeError {
  struct jpeg_error_mgr mgr;
  jmp_buf jump;
};

void
ProbeErrorExit(j_common_ptr cinfo)
{
  longjmp(reinterpret_cast<ProbeError *>(cinfo->err)->jump, 1);
}

/** A JPEG libjpeg can read, of a size the headset takes. */
bool
ProbeJpeg(const std::string &path)
{
  FILE *fp = fopen(path.c_str(), "rb");
  if (fp == nullptr) return false;
  struct jpeg_decompress_struct cinfo;
  static ProbeError err;
  cinfo.err = jpeg_std_error(&err.mgr);
  err.mgr.error_exit = ProbeErrorExit;
  if (setjmp(err.jump)) {
    jpeg_destroy_decompress(&cinfo);
    fclose(fp);
    return false;
  }
  jpeg_create_decompress(&cinfo);
  jpeg_stdio_src(&cinfo, fp);
  jpeg_read_header(&cinfo, TRUE);
  bool ok = cinfo.image_width >= 2 && cinfo.image_width <= 8192 &&
            cinfo.image_height >= 2 && cinfo.image_height <= 4096;
  jpeg_destroy_decompress(&cinfo);
  fclose(fp);
  return ok;
}

bool
ParseHex(const char *s, glm::vec3 *out)
{
  if (s == nullptr) return false;
  if (*s == '#') s++;
  unsigned r, g, b;
  if (strlen(s) != 6 || sscanf(s, "%02x%02x%02x", &r, &g, &b) != 3) return false;
  *out = glm::vec3(r, g, b) / 255.f;
  return true;
}

void
GetColor(toml_datum_t table, const char *key, glm::vec3 *out)
{
  toml_datum_t d = toml_get(table, key);
  if (d.type == TOML_STRING && !ParseHex(d.u.s, out))
    ZennistWarn("environment: bad colour for %s: %s", key, d.u.s);
}

void
GetFloat(toml_datum_t table, const char *key, float *out)
{
  toml_datum_t d = toml_get(table, key);
  if (d.type == TOML_FP64) *out = (float)d.u.fp64;
  if (d.type == TOML_INT64) *out = (float)d.u.int64;
}

}  // namespace

std::string
Environment::ChosenName()
{
  std::string name = "vanta";
  FILE *fp = fopen((ConfigHome() + "/zen-desktop/environment").c_str(), "r");
  if (fp) {
    char line[128] = "";
    if (fgets(line, sizeof line, fp)) {
      line[strcspn(line, " \t\r\n")] = '\0';
      // a plain folder name only
      if (*line && strchr(line, '/') == nullptr && strcmp(line, "..") != 0)
        name = line;
    }
    fclose(fp);
  }
  return name;
}

void
Environment::Load()
{
  name = ChosenName();
  std::string dirs[] = {
      ConfigHome() + "/zen-desktop/environments/" + name,
      std::string(ZENNIST_ENVIRONMENT_DIR) + "/" + name,
  };
  std::string dir;
  for (auto &d : dirs) {
    if (FileExists(d + "/env.toml")) {
      dir = d;
      break;
    }
  }
  if (dir.empty()) {
    ZennistWarn("environment '%s' not found; using Vanta", name.c_str());
    name = "vanta";
    return;
  }

  toml_result_t result = toml_parse_file_ex((dir + "/env.toml").c_str());
  if (!result.ok) {
    ZennistWarn("environment '%s': %s; using Vanta", name.c_str(),
        result.errmsg);
    toml_free(result);
    name = "vanta";
    return;
  }

  toml_datum_t sky = toml_get(result.toptab, "sky");
  if (sky.type == TOML_TABLE) {
    GetColor(sky, "zenith", &zenith);
    GetColor(sky, "horizon", &horizon);
    GetColor(sky, "below", &below);
    toml_datum_t image = toml_get(sky, "image");
    if (image.type == TOML_STRING && *image.u.s) {
      std::string path = image.u.s[0] == '/' ? image.u.s : dir + "/" + image.u.s;
      // a JPEG only: the decoder here reads those
      if (path.size() > 4 &&
          (path.compare(path.size() - 4, 4, ".jpg") == 0 ||
              path.compare(path.size() - 5, 5, ".jpeg") == 0) &&
          ProbeJpeg(path)) {
        sky_image = path;
      } else {
        ZennistWarn("environment '%s': no readable JPEG at %s; using the gradient",
            name.c_str(), path.c_str());
      }
    }
  }

  toml_datum_t floor = toml_get(result.toptab, "floor");
  if (floor.type == TOML_TABLE) {
    toml_datum_t style = toml_get(floor, "style");
    if (style.type == TOML_STRING) {
      if (strcmp(style.u.s, "none") == 0) floor_style = 0;
      else if (strcmp(style.u.s, "dots") == 0) floor_style = 1;
      else if (strcmp(style.u.s, "grid") == 0) floor_style = 2;
    }
    GetColor(floor, "base", &floor_base);
    GetColor(floor, "mark", &floor_mark);
    GetColor(floor, "edge", &edge);
    GetFloat(floor, "spacing", &spacing);
    GetFloat(floor, "size", &mark_size);
    GetFloat(floor, "fade_start", &fade_start);
    GetFloat(floor, "fade_end", &fade_end);
    if (!(spacing > 0.01f)) spacing = 0.125f;
  }

  toml_free(result);
  ZennistInfo("environment: %s%s", name.c_str(),
      sky_image.empty() ? " (gradient sky)" : "");
}

}  // namespace zennist
