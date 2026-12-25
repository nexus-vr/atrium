#pragma once

#include <cglm/vec3.h>
#include <stdbool.h>

/**
 * Where each app's window was last (by app id), so it reopens there, like a
 * window you left on the left wall stays on the left wall. Kept in
 * ~/.local/state/zen/window-places across sessions.
 */

/** The window of `app_id` is at `center` now (cheap; called often). */
void zns_places_note(const char *app_id, vec3 center);

/** Write the places out if they changed (at most every few seconds unless
 * `now`). */
void zns_places_save(bool now);

/** Where `app_id` was last; false if it has no place yet. */
bool zns_places_recall(const char *app_id, vec3 center);
