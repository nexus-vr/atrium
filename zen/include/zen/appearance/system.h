#pragma once

#include <wayland-server-core.h>

#include "zen/renderer/session.h"

struct zna_system;

/**
 * @param session is nullable. If not null, the session is owned and destroyed
 * by the zna_system
 */
void zna_system_set_current_session(
    struct zna_system *self, struct znr_session *session);

void zna_system_setup_keybindings(struct zna_system *self);

/** @return the current session, or NULL when no headset is connected */
struct znr_session *zna_system_get_current_session(struct zna_system *self);

/**
 * `created` is notified after a new current session is set; `destroyed` after
 * the current session has been destroyed. Both carry no data.
 */
void zna_system_add_session_listeners(struct zna_system *self,
    struct wl_listener *created, struct wl_listener *destroyed);

struct zna_system *zna_system_create(struct wl_display *display);

void zna_system_destroy(struct zna_system *self);
