#pragma once

#include <cglm/types.h>
#include <wlr/types/wlr_surface.h>

#include "zen/appearance/view.h"
#include "zen/view-frame.h"

struct zn_view;
struct zn_board;
struct zn_picture;
struct zn_xdg_toplevel;

struct zn_view_interface {
  /** surface_x, surface_y can be NULL */
  struct wlr_surface *(*get_wlr_surface_at)(struct zn_view *view,
      double view_sx, double view_sy, double *surface_x, double *surface_y);
  void (*get_window_geom)(struct zn_view *view, struct wlr_box *box);
  uint32_t (*get_current_configure_serial)(struct zn_view *view);
  uint32_t (*set_size)(struct zn_view *view, double width, double height);
  uint32_t (*set_maximized)(struct zn_view *view, bool maximized);
  /** tells the app it fills the screen (or no longer does); nullable */
  uint32_t (*set_fullscreen)(struct zn_view *view, bool fullscreen);
  void (*set_activated)(struct zn_view *view, bool activated);
  uint32_t (*schedule_configure)(struct zn_view *view);
  void (*close_popups)(struct zn_view *view);
  void (*for_each_popup_surface)(struct zn_view *view,
      wlr_surface_iterator_func_t iterator, void *user_data);
  /** nullable return */
  const char *(*get_app_id)(struct zn_view *view);
  /** nullable return */
  const char *(*get_title)(struct zn_view *view);
  /** the smallest size the app accepts, in pixels; 0 = no limit. nullable */
  void (*get_min_size)(struct zn_view *view, uint32_t *width, uint32_t *height);
  void (*close)(struct zn_view *view);
  /** the window this one is a dialog of; nullable, nullable return */
  struct wlr_surface *(*get_parent)(struct zn_view *view);
};

/** lifetime of given wlr_surface must be longer than zn_view */
/**
 * Floating windows bend a little around a vertical axis in front of them,
 * like a curved monitor: their sides come towards you. The radius of that
 * bend, in meters (bigger = flatter). zna draws it, zns hit-tests it.
 */
#define ZN_VIEW_CURVE_RADIUS 3.0f

struct zn_view {
  void *user_data;
  struct wlr_surface *surface;  // nonnull

  const struct zn_view_interface *impl;

  struct wl_list link;        // zn_scene::view_list
  struct wl_list board_link;  // zn_board::view_list

  struct zn_board *board;  // nullable
  double x, y;

  // controlled by `zn_view_update_z_index`, called from zn_board
  // 1 is the backmost
  uint32_t z_index;

  // view-local coordinate
  struct wlr_fbox prev_surface_fbox;

  struct zn_picture *picture;  // nonnull: all that the app shows in it
  int viewers;       // programs that show it elsewhere (zen-frames)
  int menu_viewers;  // of those: with its menus, which then open inside of it
  uint32_t frames;   // be private: gone by since it opened
  float next_scale;  // be private: its picture's, if that is still so later

  struct {
    bool maximized;
    uint32_t changed_serial;
    struct wlr_fbox reset_box;
  } maximize_status;

  struct {
    bool resizing;
    uint32_t edges;
    uint32_t last_serial;
  } resize_status;

  /**
   * Fullscreen in VR is "theatre": the window becomes a big screen out in
   * the room (zns decides where). The pose it had before is kept here and
   * comes back when the app leaves fullscreen. The new pose is applied again
   * when the app commits its new size, so it stays centred, not grown from
   * its top-left corner.
   */
  struct {
    bool active;
    uint32_t serial;  // configure that carries the size change; 0 = none
    double width, height;  // the size asked for
    int settle_commits;    // commits seen since; gives up waiting after a few
    vec3 center;
    versor rotation;
    float pixel_per_meter;
    float bend_radius;
    struct wlr_fbox reset_box;
    vec3 reset_center;
    versor reset_rotation;
    float reset_pixel_per_meter;
    float reset_bend_radius;
  } fullscreen;

  struct {
    vec2 size;
    mat4 transform;  // translation and rotation only
  } geometry;

  /**
   * In VR each window floats on its own instead of being drawn on a board.
   * Once `placed`, the window's 3D geometry comes from here; its 2D position
   * on its board (x, y) is still used for the monitor and for input routing.
   */
  struct {
    bool placed;
    vec3 center;            // world position of the window's center
    versor rotation;        // the window's front (+z) faces the user
    float pixel_per_meter;  // how big one surface pixel is in the world
    vec2 size;              // last applied size in meters
    bool chromeless;  // no glass panel and no window bar (e.g. the launcher)
    bool concealed;   // hidden behind the lock screen: not drawn, not hit
    bool minimized;   // the user put it away (zns/desktop.h)
    bool away;        // on a workspace that isn't shown (zns/desktop.h)
    bool hidden;      // left out of the picture for a moment (a private
                      // window while a progress screenshot is taken); still
                      // in the layout, so nothing moves
    float bend_radius;  // > 0: bend this much (meters), even when chromeless
    bool bar_highlighted;   // the ray is on (or carrying by) the window bar
    bool close_highlighted;   // the ray is on the close button
    bool ask_highlighted;     // ... on the AI button
    bool no_ask;              // no AI button (Zen's own panels)
    bool docked;              // an agent's orb on the bar: no resize handle
    bool resize_highlighted;  // the ray is on (or dragging) the resize handle
    bool hovered;             // the ray is on the window (any part of it)
    bool locked;              // pinned by the user: nothing may move it
    bool lock_highlighted;    // the ray is on the lock button
    bool agent_highlighted;   // an AI is acting on this window (focus ring)
    float appear;             // 0 -> 1 while a new window fades in; else 1
    int64_t appear_start_msec;
    float flash;              // 1 -> 0 after the app's bell rang
    int64_t flash_start_msec;
    vec2 mark;                // where an AI just clicked, surface pixels
    float mark_progress;      // 0 -> 1 while its ring plays; < 0: none
    int64_t mark_start_msec;
    struct zn_view_frame frame;  // its buttons, edges and title
    uint32_t title_drawn;        // the picture of the title is of this one...
    float title_width;           // ... and so wide, meters
  } floating;

  struct {
    struct wl_signal destroy;  // (NULL)
    // the client asked to be moved (title bar drag) while floating in VR
    struct wl_signal floating_move_request;  // (NULL)
    // the app asked to fill the screen, or to leave it (bool *fullscreen)
    struct wl_signal fullscreen_request;
  } events;

  struct wl_listener board_destroy_listener;
  struct wl_listener commit_listener;

  struct zna_view *_appearance;  // be private
  uint32_t appearance_damage;
  // updates go to the headset at most once a frame (zn_view_commit_appearance)
  struct wl_event_source *appearance_timer;
  struct wl_event_source *appear_timer;  // drives the fade-in of a new window
  struct wl_event_source *mark_timer;    // drives the ring where an AI clicked
  int64_t last_appearance_commit_msec;
};

/** Not in the room now: not drawn, not hit, not in the layout. */
static inline bool
zn_view_is_absent(struct zn_view *self)
{
  return self->floating.concealed || self->floating.minimized ||
         self->floating.away;
}

/** Fades the window in, as a newly opened one (it came back to the room). */
void zn_view_play_appear(struct zn_view *self);

void zn_view_update_z_index(struct zn_view *self, uint32_t z_index);

void zn_view_commit_appearance(struct zn_view *self);

/**
 * A frame of the headset (or the monitor) has gone by.
 * @return whether the app may draw its next picture: not faster than the
 * headset takes them, and only now and then while the window isn't shown
 */
bool zn_view_handle_frame(struct zn_view *self);

/**
 * How many of the window's pixels there are in each degree of what the user
 * sees. The more, the smaller it looks.
 * @return 0 if it isn't placed or no headset says where the user is
 */
float zn_view_get_pixels_per_degree(struct zn_view *self);

void zn_view_get_surface_fbox(struct zn_view *self, struct wlr_fbox *fbox);

/**
 * Brings the window's picture up to date and finds its content in it (without
 * client-side shadows, which are outside).
 * @param geometry the content in surface pixels
 * @param box the content in pixels of picture->texture
 * @return false if there is nothing to see yet
 */
bool zn_view_get_content(
    struct zn_view *self, struct wlr_box *geometry, struct wlr_box *box);

/**
 * Saves the window's content as a PNG, a pixel for each surface pixel: what
 * an agent sees at the pixel coordinates it clicks.
 * Returns false if the window has no picture yet or the file can't be written.
 */
bool zn_view_capture_png(struct zn_view *self, const char *path);

void zn_view_get_view_fbox(struct zn_view *self, struct wlr_fbox *fbox);

void zn_view_bring_to_front(struct zn_view *self);

void zn_view_move(
    struct zn_view *self, struct zn_board *board, double x, double y);

void zn_view_set_maximized(struct zn_view *self, bool maximized);

/**
 * Theatre on: the app is told it is fullscreen at width x height pixels, and
 * the window moves to center/rotation at pixel_per_meter, bent around a
 * vertical axis bend_radius meters away. Theatre off (center NULL): back to
 * the size and pose it had before.
 */
void zn_view_set_fullscreen(struct zn_view *self, bool fullscreen,
    vec3 center, versor rotation, float pixel_per_meter, float bend_radius,
    double width, double height);

/**
 * Layout of a floating window's glass panel and window bar. Rectangles are
 * {left, top, right, bottom} in meters from the surface's top-left corner,
 * x to the right and y downward (like surface pixels).
 */
struct zn_view_floating_layout {
  float panel[4];       // glass behind the window, a little larger than it
  float panel_radius;   // rounded corners of the glass
  float panel_margin;   // how far the glass extends past the window
  float bar[4];         // the pill under the window, grabbed to move it
  float bar_hit[4];     // the bar's generous hit area
  float close[4];       // the round close button, left of the bar
  float close_hit[4];
  float ask[4];         // the round AI button, right of the bar: ask about it
  float ask_hit[4];
  float lock[4];        // the round lock button, right of the AI button
  float lock_hit[4];
  float resize[4];      // box around the corner arc you drag to resize
  float resize_hit[4];
  float minimize[4];    // round buttons left of the bar, as close is
  float minimize_hit[4];
  float maximize[4];
  float maximize_hit[4];
  float above[4];       // right of the lock button, while it is kept on top
  float above_hit[4];
  float handle[4];      // what lights up at the edges the ray is on
  float title[4];       // room for the title; it is as wide as its text
};

void zn_view_get_floating_layout(
    struct zn_view *self, struct zn_view_floating_layout *layout);

void zn_view_set_bar_highlighted(struct zn_view *self, bool highlighted);

void zn_view_set_controls_highlighted(
    struct zn_view *self, bool close, bool resize, bool ask, bool lock);

/** Pins the window where it is (its lock button shows it), or frees it. */
void zn_view_set_locked(struct zn_view *self, bool locked);

/** Plays a brief ring at (x, y) surface pixels: where an AI just clicked. */
void zn_view_mark(struct zn_view *self, float x, float y);

/** The window lights up for a moment: a bell one can see. */
void zn_view_flash(struct zn_view *self);

/**
 * How much the floating window bends around a vertical axis in front of it:
 * a radius in meters, 0 = flat. See ZN_VIEW_CURVE_RADIUS and bend_radius.
 */
float zn_view_get_curve_radius(struct zn_view *self);

/** The ray came onto (true) or left the window: its controls show up. */
void zn_view_set_hovered(struct zn_view *self, bool hovered);

/** Places the window in VR. Its center keeps `center`, facing `rotation`. */
void zn_view_set_floating_pose(struct zn_view *self, vec3 center,
    versor rotation, float pixel_per_meter);

/** lifetime of given wlr_surface must be longer than zn_view */
struct zn_view *zn_view_create(struct wlr_surface *surface,
    const struct zn_view_interface *impl, void *user_data);

void zn_view_destroy(struct zn_view *self);
