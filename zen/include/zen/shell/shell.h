#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <wayland-server-core.h>

struct zn_shell;
struct zn_scene;
struct zn_ray_grab;
struct wlr_xdg_activation_token_v1;

void zn_shell_rearrange_board(struct zn_shell *self);

/** Always returns the same pointer */
struct zn_ray_grab *zn_shell_get_default_grab(struct zn_shell *self);

struct zn_shell *zn_shell_create(
    struct wl_display *display, struct zn_scene *scene);

/** Keyboard shortcuts of the shell (Super+T: tiling). */
void zn_shell_setup_keybindings(struct zn_shell *self);

/** Runs a control word ("workspace next") as if written to zen-control. */
void zn_shell_command(struct zn_shell *self, const char *line);

/**
 * Turns the whole workspace (every placed window except the top bar, which
 * stays with the user) by angle radians around the vertical line through
 * pivot. Positive turns counterclockwise seen from above (toward the user's
 * left).
 */
void zn_shell_spin(struct zn_shell *self, vec3 pivot, float angle);

/** A new head pose arrived: the top bar keeps up with the user. */
void zn_shell_follow_head(struct zn_shell *self);

/**
 * The grip went down on a controller aimed along this ray (world
 * coordinates). True if it took hold of the top bar: then it moves the bar
 * up and down (zn_shell_drag_bar) instead of spinning the workspace.
 */
bool zn_shell_grab_bar(struct zn_shell *self, vec3 origin, vec3 direction);

void zn_shell_drag_bar(struct zn_shell *self, vec3 direction);

void zn_shell_release_bar(struct zn_shell *self);

struct zn_view;

/** The window with this id (zen-windows.json); NULL if there is none. */
struct zn_view *zn_shell_find_view(struct zn_shell *self, unsigned long id);

/** Whether it ever has the keyboard: the on-screen one types into others. */
bool zn_shell_takes_keyboard(struct zn_view *view);

/** Whether a window that opens gets the keyboard right away. */
bool zn_shell_focuses_new_view(struct zn_view *view);

/** The window that gets the keyboard when `view` should: the dialog that has
 * to be answered first; NULL if it never takes it. */
struct zn_view *zn_shell_choose_focus(
    struct zn_shell *self, struct zn_view *view);

/** Brings back a minimized window, and the user to its workspace. */
void zn_shell_reveal_view(struct zn_shell *self, struct zn_view *view);

/** The app calls for the user, with the token it was handed, or without one
 * (nullable): its window comes in front, unless they type into another. */
void zn_shell_request_activate(struct zn_shell *self, struct zn_view *view,
    struct wlr_xdg_activation_token_v1 *token);

/** It waits for the user, until they use it ("attention"), or no longer. */
void zn_shell_set_attention(
    struct zn_shell *self, struct zn_view *view, bool attention);

/** The app asked (its title bar's buttons, a double click on it). */
void zn_shell_request_maximize(
    struct zn_shell *self, struct zn_view *view, bool maximized);

void zn_shell_request_minimize(struct zn_shell *self, struct zn_view *view);

/** A click on a title bar of the app's own: what Settings says for a middle
 * (BTN_MIDDLE), right or, with BTN_LEFT, double one. */
void zn_shell_click_title(
    struct zn_shell *self, struct zn_view *view, uint32_t button);

/** ... its size, by a press on its own edge (enum wlr_edges). False if the
 * ray isn't what holds it. */
bool zn_shell_request_resize(
    struct zn_shell *self, struct zn_view *view, uint32_t edges);

void zn_shell_destroy(struct zn_shell *self);
