#pragma once

#include "desktop.h"
#include "dialogs.h"
#include "node.h"
#include "panels.h"
#include "zen/view.h"

/**
 * A 2D app window floating on its own in VR.
 *
 * The ray hits the window directly. Hits are translated to the window's
 * position on its 2D board, so the regular cursor code delivers pointer
 * events, focus and drags exactly as it does on the monitor.
 */
enum zns_view_part {
  ZNS_VIEW_PART_NONE = 0,
  ZNS_VIEW_PART_CONTENT,  // the app itself: pointer events go to the app
  ZNS_VIEW_PART_PANEL,    // the glass edge around the app
  ZNS_VIEW_PART_BAR,      // the window bar: grab it to move the window
  ZNS_VIEW_PART_CLOSE,    // the round button left of the bar: closes it
  ZNS_VIEW_PART_RESIZE,   // just outside an edge or corner: drag to resize
  ZNS_VIEW_PART_ASK,      // the round button right of the bar: ask Hermes about it
  ZNS_VIEW_PART_LOCK,     // the round button right of that: pin the window
  ZNS_VIEW_PART_MINIMIZE,  // round buttons beside close
  ZNS_VIEW_PART_MAXIMIZE,
  ZNS_VIEW_PART_ABOVE,  // there while it is kept above the others: ends that
};

/** In front of the windows that would cover it, for as long as it is in use or
 * kept above (zns/desktop.h). It looks as big as before. */
struct zns_view_lift {
  bool on;
  vec3 center;  // its own place, and pixels per meter there
  float pixel_per_meter;
};

struct zns_view {
  struct zn_view *zn_view;  // nonnull

  enum zns_view_part hover_part;  // where the ray is on this window
  enum zns_view_part press_part;  // where the current button press began
  uint32_t hover_edges;  // on RESIZE: which (enum wlr_edges), and how far from
  float hover_at;        // the window's left or top
  int64_t bar_pressed_msec;  // for a double press on the bar

  struct zns_node *node;  // nonnull

  bool is_launcher;  // the Home app (see zns/home.h)
  bool is_bar;       // the top bar (see zns/home.h)
  // the window's own area in its surface, pixels (the rest is its shadow).
  // When it changes, its top-left corner stays put, or what is opposite to
  // these edges (enum wlr_edges) until then: they are, or were, dragged
  struct wlr_box area;
  uint32_t growing;
  int64_t growing_until;
  float shrunk;  // off the wall, until its app has drawn it in its old size
  bool held;         // the ray carries or resizes it
  uint32_t resizing;  // ... by these edges (enum wlr_edges)
  uint64_t focused_at;  // when it last had focus (zns/window-list.c), 0 never
  // ... and when it last came in front by that: not if it only has it because
  // the ray is on it (zns/focus.h)
  uint64_t raised_at;
  bool attention;  // it is ready, or its app calls, and the user is elsewhere
  // does its app still answer? (zns/alive.h)
  struct {
    int64_t asked_msec;  // since then it hasn't; 0: it has
    bool answers;        // it did, at least once
    bool stuck;          // not for too long: the user was told, then
    int64_t told_msec;
  } alive;
  // the controller's ray is on it now; else when it last left (unix time, 0
  // never): "this" in a spoken request (zns/window-list.c)
  bool pointed;
  double pointed_left;

  // moved back while the launcher is open; returns to rest_center
  bool pushed;
  vec3 rest_center;

  struct {
    bool active;
    vec3 from, to;
    uint64_t start_msec;
    uint32_t duration_ms;
    // a tile glide: from/to are the top-left corner (so an app taking its
    // new size midway doesn't throw it off), and it turns as it goes
    bool corner;
    versor turn_from, turn_to;
    // a whole-pose glide (the overview): from/to are centers, and it turns
    // and grows or shrinks (pixels per meter) as it goes
    bool pose;
    float ppm_from, ppm_to;
  } animation;

  struct zns_view_lift lift;
  bool comes_up;  // it was just used: in front of the others at the next chance
  bool above;     // "always on top": in front of them whichever is used

  // laid out in the overview (zns/overview.h); where it rests otherwise
  struct {
    bool in;
    int cell, depth;  // in which cell, behind how many others there
    // shown there meanwhile: out of sight again unless it is picked
    bool was_minimized, was_away;
    bool was_lifted;
    vec3 center;
    versor rotation;
    float pixel_per_meter;
  } overview;

  // dragged out of the tiling grid: floats on its own until tiling is
  // turned on again (zns/tiling.h)
  bool untiled;

  int workspace;  // zns/desktop.h, from 0
  bool sticky;    // on every workspace

  // maximized or snapped to a part of the wall (zns/desktop.h), and where
  // and how big it was before
  struct {
    enum zns_snap where;
    vec3 corner;  // top left
    versor rotation;
    float pixel_per_meter;
    double width, height;
    bool was_untiled, was_tiled;
    // its scale at the wall's distance: when it comes in front of others or
    // goes behind them it is drawn finer or coarser, so it looks the same
    float wall_pixel_per_meter;
  } snap;

  // an agent's orb (Atrium or another agent, see zns/home.h): docked on the
  // bar unless carried away by its move bar; agents sit right, left, right...
  // of Atrium in the order they opened
  struct {
    bool undocked;
    bool held;   // being carried: the bar doesn't place it meanwhile
    int side;    // +1 right of Atrium, -1 left, 0 Atrium itself
    uint32_t order;
  } dock;

  // a dialog: how it sits in front of its window (zns/dialogs.h)
  struct {
    struct zns_view *of;      // nullable: that window, if we were told so
    struct zn_view *window;   // the one it was placed for (only compared)
    vec3 offset;   // to its center, in that window's space and pixels
    versor turn;   // from that window's direction to its own
    float scale;   // its pixels per meter, as a share of that window's
  } dialog;

  // one of Atrium's own windows that keeps up with something (zns/panels.h):
  // what it was placed for
  struct {
    bool moved;              // the user carried it: it stays there
    vec3 eyes;               // where the user's eyes were
    vec3 aim;                // the lower edge of the window typed in, or which
                             // way they looked, or a spot on the desk's way
    struct zn_view *window;  // that window (only compared)
    float bar;               // how high the bar was
    bool forward;            // the desk came nearer: the room is empty
    float raise;             // a notification: this much higher, over a question
  } panel;

  struct wl_list link;  // zn_shell::view_list

  struct {
    struct wl_signal destroy;  // (NULL)
  } events;

  struct wl_listener commit_listener;
  struct wl_listener zn_view_destroy_listener;
  struct wl_listener floating_move_request_listener;
  struct wl_listener fullscreen_request_listener;
};

/** The window's ID in zen-windows.json and control words. */
unsigned long zns_view_get_id(struct zns_view *self);

/** What its app calls itself; "" if it doesn't say. */
const char *zns_view_get_app_id(struct zns_view *self);

/** Its app's process. */
int zns_view_get_pid(struct zn_view *view);

/** From the middle of the window to the top-left corner of its own area
 * (without its shadow): meters in its space, y up. */
void zns_view_get_corner(struct zns_view *self, vec3 corner);

/**
 * Pins the window (or frees it): while locked, nothing moves it, not a drag,
 * a resize, tiling, the launcher stepping windows back, spinning the
 * workspace, nor an AI.
 */
void zns_view_set_locked(struct zns_view *self, bool locked);

/**
 * Puts the window in front of the user (where the headset is looking), beside
 * the windows that are there. Those stay where they are.
 */
void zns_view_place_in_front(struct zns_view *self);

/** Pixels per meter for a new window of this size (pixels). */
float zns_view_get_density(float width, float height);

/** Angles from the eyes (radians, up positive) a newly placed window keeps
 * to because of the bar: its bottom edge above `above` (the bar is low),
 * its top edge under `below` (the bar is high); the other is infinite.
 * False when there is no bar. */
bool zns_view_bar_limits(vec3 head, float *above, float *below);

/** Whether the ray (world coordinates) hits the window's picture, and how far
 * away. */
bool zns_view_is_hit(
    struct zns_view *self, vec3 origin, vec3 direction, float *distance);

/** Remember where this app's window is, so it reopens there (zns/places.h). */
void zns_view_note_place(struct zns_view *self);

struct zns_view *zns_view_create(struct zn_view *zn_view);

void zns_view_destroy(struct zns_view *self);
