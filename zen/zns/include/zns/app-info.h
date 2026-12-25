#pragma once

#include <cairo.h>

#define ZNS_APP_ICON_PIXELS 64

/** What an app calls itself, and its icon. */
struct zns_app_info {
  char *name;             // nullable
  cairo_surface_t *icon;  // nullable; square, ZNS_APP_ICON_PIXELS wide
};

/** From the app's .desktop file; looked up once for each app id (nullable),
 * and never freed. */
const struct zns_app_info *zns_app_info_get(const char *app_id);
