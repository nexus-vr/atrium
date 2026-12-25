#include "zns/places.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define PLACES_MAX 96
#define PLACES_APP_ID_MAX 128
#define PLACES_SAVE_INTERVAL_SEC 5
#define PLACES_MOVED 0.02f  // meters: smaller moves aren't worth a write

struct zns_place {
  char app_id[PLACES_APP_ID_MAX];
  vec3 center;
  time_t used;  // when it was last noted, to drop the oldest when full
};

static struct zns_place places[PLACES_MAX];
static int place_count = 0;
static bool loaded = false;
static bool dirty = false;
static time_t last_save = 0;

static void
zns_places_path(char *path, size_t size)
{
  const char *state = getenv("XDG_STATE_HOME");
  const char *home = getenv("HOME");
  if (state && state[0]) {
    snprintf(path, size, "%s/zen/window-places", state);
  } else {
    snprintf(path, size, "%s/.local/state/zen/window-places", home ? home : "/tmp");
  }
}

static void
zns_places_load(void)
{
  if (loaded) return;
  loaded = true;
  char path[4096];
  zns_places_path(path, sizeof path);
  FILE *file = fopen(path, "r");
  if (file == NULL) return;
  char app_id[PLACES_APP_ID_MAX];
  float x, y, z;
  long used;
  while (place_count < PLACES_MAX &&
         fscanf(file, "%127s %f %f %f %ld", app_id, &x, &y, &z, &used) == 5) {
    struct zns_place *place = &places[place_count++];
    strncpy(place->app_id, app_id, PLACES_APP_ID_MAX - 1);
    place->center[0] = x;
    place->center[1] = y;
    place->center[2] = z;
    place->used = (time_t)used;
  }
  fclose(file);
}

static struct zns_place *
zns_places_find(const char *app_id)
{
  for (int i = 0; i < place_count; i++) {
    if (strcmp(places[i].app_id, app_id) == 0) return &places[i];
  }
  return NULL;
}

void
zns_places_note(const char *app_id, vec3 center)
{
  // app ids with spaces can't be stored in the simple file format
  if (app_id == NULL || app_id[0] == '\0' || strchr(app_id, ' ') ||
      strlen(app_id) >= PLACES_APP_ID_MAX) {
    return;
  }
  zns_places_load();
  struct zns_place *place = zns_places_find(app_id);
  if (place == NULL) {
    if (place_count < PLACES_MAX) {
      place = &places[place_count++];
    } else {  // full: the one unused the longest goes
      place = &places[0];
      for (int i = 1; i < place_count; i++) {
        if (places[i].used < place->used) place = &places[i];
      }
    }
    memset(place, 0, sizeof *place);
    strncpy(place->app_id, app_id, PLACES_APP_ID_MAX - 1);
    glm_vec3_copy(center, place->center);
    place->used = time(NULL);
    dirty = true;
    return;
  }
  if (glm_vec3_distance(place->center, center) > PLACES_MOVED) {
    glm_vec3_copy(center, place->center);
    place->used = time(NULL);
    dirty = true;
  }
}

void
zns_places_save(bool now)
{
  if (!dirty) return;
  time_t t = time(NULL);
  if (!now && t - last_save < PLACES_SAVE_INTERVAL_SEC) return;
  char path[4096], tmp[4200];
  zns_places_path(path, sizeof path);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *file = fopen(tmp, "w");
  if (file == NULL) return;
  for (int i = 0; i < place_count; i++) {
    fprintf(file, "%s %.3f %.3f %.3f %ld\n", places[i].app_id, places[i].center[0],
        places[i].center[1], places[i].center[2], (long)places[i].used);
  }
  fclose(file);
  rename(tmp, path);
  dirty = false;
  last_save = t;
}

bool
zns_places_recall(const char *app_id, vec3 center)
{
  if (app_id == NULL || app_id[0] == '\0') return false;
  zns_places_load();
  struct zns_place *place = zns_places_find(app_id);
  if (place == NULL) return false;
  glm_vec3_copy(place->center, center);
  return true;
}
