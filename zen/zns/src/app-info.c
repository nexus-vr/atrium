#include "zns/app-info.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <wayland-util.h>
#include <zen-common.h>

struct zns_app_info_entry {
  struct zns_app_info info;
  char *app_id;
  struct wl_list link;
};

typedef bool (*zns_app_info_visit)(const char *directory, void *data);

/** Each folder of the XDG data path, the user's own first, until `visit`
 * returns true. */
static bool
zns_app_info_for_each_data_dir(zns_app_info_visit visit, void *data)
{
  const char *own = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  const char *shared = getenv("XDG_DATA_DIRS");
  char path[4096], directory[1024];
  if (own && own[0])
    snprintf(path, sizeof path, "%s", own);
  else
    snprintf(path, sizeof path, "%s/.local/share", home ? home : "");
  size_t length = strlen(path);
  snprintf(path + length, sizeof path - length, ":%s:/var/lib/snapd/desktop",
      shared && shared[0] ? shared : "/usr/local/share:/usr/share");

  for (const char *at = path; *at;) {
    size_t end = strcspn(at, ":");
    snprintf(directory, sizeof directory, "%.*s", (int)end, at);
    if (end > 0 && visit(directory, data)) return true;
    at += end + (at[end] == ':');
  }
  return false;
}

/** An entry of the main group of a .desktop file. */
struct zns_app_info_file {
  char name[128], icon[512], wm_class[128];
};

static bool
zns_app_info_read_file(const char *path, struct zns_app_info_file *found)
{
  FILE *file = fopen(path, "r");
  if (file == NULL) return false;
  const struct {
    const char *key;
    char *value;
    size_t size;
  } keys[] = {
      {"Name=", found->name, sizeof found->name},
      {"Icon=", found->icon, sizeof found->icon},
      {"StartupWMClass=", found->wm_class, sizeof found->wm_class},
  };
  memset(found, 0, sizeof *found);
  char line[1024];
  bool main_group = false;
  while (fgets(line, sizeof line, file)) {
    line[strcspn(line, "\r\n")] = '\0';
    if (line[0] == '[') {
      if (main_group) break;  // its actions follow
      main_group = strcmp(line, "[Desktop Entry]") == 0;
    }
    for (size_t i = 0; main_group && i < sizeof keys / sizeof keys[0]; i++) {
      size_t length = strlen(keys[i].key);
      if (strncmp(line, keys[i].key, length) == 0)
        snprintf(keys[i].value, keys[i].size, "%s", line + length);
    }
  }
  fclose(file);
  return true;
}

struct zns_app_info_search {
  const char *app_id;
  struct zns_app_info_file *found;
};

static bool
zns_app_info_find_named(const char *directory, void *data)
{
  struct zns_app_info_search *self = data;
  char path[2048];
  snprintf(path, sizeof path, "%s/applications/%s.desktop", directory,
      self->app_id);
  if (zns_app_info_read_file(path, self->found)) return true;
  char *name = path + strlen(directory) + strlen("/applications/");
  for (char *c = name; *c; c++) {
    if (*c >= 'A' && *c <= 'Z') *c += 'a' - 'A';
  }
  return zns_app_info_read_file(path, self->found);
}

/** Some name themselves by StartupWMClass, or by the last part of the file's
 * name (org.gnome.Nautilus: X11 windows of "Nautilus"). */
static bool
zns_app_info_find_class(const char *directory, void *data)
{
  struct zns_app_info_search *self = data;
  char path[2048];
  snprintf(path, sizeof path, "%s/applications", directory);
  DIR *dir = opendir(path);
  if (dir == NULL) return false;
  bool found = false;
  struct dirent *entry;
  while (!found && (entry = readdir(dir))) {
    size_t length = strlen(entry->d_name);
    if (length < 9 || strcmp(entry->d_name + length - 8, ".desktop") != 0)
      continue;
    char stem[256];
    snprintf(stem, sizeof stem, "%.*s", (int)(length - 8), entry->d_name);
    const char *last = strrchr(stem, '.');
    snprintf(path, sizeof path, "%s/applications/%s", directory, entry->d_name);
    found = zns_app_info_read_file(path, self->found) &&
            (strcasecmp(self->found->wm_class, self->app_id) == 0 ||
                (last && strcasecmp(last + 1, self->app_id) == 0));
  }
  closedir(dir);
  return found;
}

struct zns_app_info_icon {
  const char *name;
  char path[2048];
};

static bool
zns_app_info_find_icon(const char *directory, void *data)
{
  static const char *const themes[] = {"Yaru", "hicolor", "Adwaita"};
  static const char *const sizes[] = {
      "scalable", "256x256", "128x128", "96x96", "64x64", "48x48", "512x512"};
  static const char *const types[] = {"svg", "png"};
  struct zns_app_info_icon *self = data;
  for (size_t i = 0; i < sizeof themes / sizeof themes[0]; i++) {
    for (size_t j = 0; j < sizeof sizes / sizeof sizes[0]; j++) {
      for (size_t k = 0; k < sizeof types / sizeof types[0]; k++) {
        snprintf(self->path, sizeof self->path, "%s/icons/%s/%s/apps/%s.%s",
            directory, themes[i], sizes[j], self->name, types[k]);
        if (access(self->path, R_OK) == 0) return true;
      }
    }
  }
  for (size_t k = 0; k < sizeof types / sizeof types[0]; k++) {
    snprintf(self->path, sizeof self->path, "%s/pixmaps/%s.%s", directory,
        self->name, types[k]);
    if (access(self->path, R_OK) == 0) return true;
  }
  return false;
}

static cairo_surface_t *
zns_app_info_load_icon(const char *name)
{
  struct zns_app_info_icon icon = {.name = name};
  if (name[0] == '/')
    snprintf(icon.path, sizeof icon.path, "%s", name);
  else if (name[0] == '\0' ||
           !zns_app_info_for_each_data_dir(zns_app_info_find_icon, &icon))
    return NULL;

  cairo_surface_t *surface = cairo_image_surface_create(
      CAIRO_FORMAT_ARGB32, ZNS_APP_ICON_PIXELS, ZNS_APP_ICON_PIXELS);
  cairo_t *cr = cairo_create(surface);
  bool drawn = zn_cairo_stamp_svg_on_surface(
      cr, icon.path, 0, 0, ZNS_APP_ICON_PIXELS, ZNS_APP_ICON_PIXELS);
  cairo_destroy(cr);
  if (drawn) return surface;
  cairo_surface_destroy(surface);
  return NULL;
}

const struct zns_app_info *
zns_app_info_get(const char *app_id)
{
  static struct wl_list known = {&known, &known};
  static const struct zns_app_info none = {0};
  if (app_id == NULL || app_id[0] == '\0' || strchr(app_id, '/')) return &none;

  struct zns_app_info_entry *entry;
  wl_list_for_each (entry, &known, link) {
    if (strcmp(entry->app_id, app_id) == 0) return &entry->info;
  }
  entry = zalloc(sizeof *entry);
  if (entry == NULL) return &none;
  entry->app_id = strdup(app_id);
  struct zns_app_info_file file;
  struct zns_app_info_search search = {app_id, &file};
  if (zns_app_info_for_each_data_dir(zns_app_info_find_named, &search) ||
      zns_app_info_for_each_data_dir(zns_app_info_find_class, &search)) {
    if (file.name[0]) entry->info.name = strdup(file.name);
    entry->info.icon = zns_app_info_load_icon(file.icon);
  }
  wl_list_insert(&known, &entry->link);
  return &entry->info;
}
