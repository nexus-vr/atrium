#pragma once

#include <stdbool.h>
#include <wayland-server-core.h>

struct timespec;
struct wlr_surface;
struct wlr_xwayland;

// For protocols written by hand:

/** A global whose resources only answer requests: `implementation`'s. */
void zn_protocol_add_global(struct wl_display *display,
    const struct wl_interface *interface, int version,
    const void *implementation);

/** @return NULL if there is no memory for it; the client is told */
struct wl_resource *zn_protocol_create_resource(struct wl_client *client,
    const struct wl_interface *interface, int version, uint32_t id,
    const void *implementation, void *data, wl_resource_destroy_func_t destroy);

/** The request "destroy" of any resource. */
void zn_protocol_handle_destroy(
    struct wl_client *client, struct wl_resource *resource);

// The parts of zn_protocols_init_picture, each a protocol of its own.

void zn_single_pixel_init(struct wl_display *display);

void zn_presentation_init(struct wl_display *display);

/** What is on it now was seen at that time. */
void zn_presentation_send_shown(
    struct wlr_surface *surface, struct timespec *when);

void zn_commit_gate_init(struct wl_display *display);

/** What is on it now was seen. */
void zn_commit_gate_note_shown(struct wlr_surface *surface);

/** After a frame: the next pictures of what was shown, if they waited for it. */
void zn_commit_gate_go_on(void);

void zn_fractional_scale_init(struct wl_display *display);

/** Tells the app how many pixels for each of its own are worth drawing. */
void zn_fractional_scale_send(struct wlr_surface *surface, float scale);

void zn_fixes_init(struct wl_display *display);

void zn_bell_init(struct wl_display *display);

/** Also when X11 apps ring it. */
void zn_bell_watch_x11(struct wlr_xwayland *xwayland);

void zn_gtk_shell_init(struct wl_display *display);

/** What GTK 3 says of a dialog (GTK 4 has xdg_wm_dialog_v1). */
bool zn_gtk_surface_is_modal(struct wlr_surface *surface);

/** Where a screen reader finds a GTK 4 window on D-Bus: false if unknown. */
bool zn_gtk_surface_get_a11y(
    struct wlr_surface *surface, const char **name, const char **path);

void zn_idle_notify_init(struct wl_display *display);

/** The user did something. */
void zn_idle_notify_activity(void);

void zn_toplevel_tag_init(struct wl_display *display);

/** The app's own name for a window ("settings"), always the same; nullable */
const char *zn_toplevel_tag_get(struct wlr_surface *surface);

void zn_toplevel_drag_init(struct wl_display *display);
