#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <wayland-server-core.h>

#include "zen/view.h"

struct zns_view;

/**
 * The launcher ("Home"): a regular app (app id HOME_APP_ID) that the shell
 * treats specially in VR. It appears right in front of the user without the
 * glass panel or bar, and while it is open every other window moves back into
 * the distance. They return when it closes.
 *
 * Also animates windows from one position to another.
 */
#define ZNS_HOME_APP_ID "dev.atrium.Home"
#define ZNS_BAR_APP_ID "dev.atrium.Bar"
#define ZNS_ASSISTANT_APP_ID "dev.atrium.Atrium"
// other agents' panels: dev.atrium.Agent.<name>, docked beside Atrium
#define ZNS_AGENT_APP_ID_PREFIX "dev.atrium.Agent."

struct zns_node;

struct zns_home {
  struct zns_view *view;  // nullable: the launcher, while it is shown in VR
  // nullable: the window in theatre (an app gone fullscreen); the others
  // stay stepped back while it is
  struct zns_view *theatre;
  struct wl_event_source *animation_timer;

  // The top bar goes with the user, not the room: it sits on a sphere around
  // (a smoothed copy of) their head, at the height they chose, and glides
  // back in front of them when they look well away from it.
  struct {
    float yaw;        // which way from the user (0: -z, counterclockwise)
    float elevation;  // radians above (+) or below (-) eye level
    bool has_anchor;
    vec3 anchor;      // the user's head, smoothed
    bool following;   // gliding back in front of the user
    uint64_t last_msec;
    bool dragging;      // held with the grip: sliding up or down
    float drag_pitch;   // the controller's pitch when it took hold
    float drag_elevation;

    // the agents' orbs ride on the bar (each session starts so); carried
    // away by its move bar one is an ordinary window, and dropped back by
    // its spot it rides on the bar again (state per view: zns_view::dock)
    uint32_t dock_orders;  // handed out as agents open

    // a bar menu that wants the stage (the Agents menu) is open: the orbs
    // and windows step back; menu_push eases 0 -> 1 with it
    bool menu_open;
    float menu_push;

    // "Auto-hide the Dock": it fades away, with the orbs on it, a moment
    // after the user looked at it or used it last
    float shown;  // 0: not there, 1: there
    float orbs_shown;  // the overview needs their place: they fade out for it
    uint64_t wanted_msec;
  } bar;
};

void zns_home_init(struct zns_home *self, struct wl_event_loop *loop);

void zns_home_fini(struct zns_home *self);

/** Where the user is and which way they face, flattened to the floor. */
void zns_home_get_viewer(vec3 head, vec3 forward);

/** A window's pose around the eyes, facing them: which way (0: -z,
 * counterclockwise) and how high above eye level (radians). */
void zns_home_get_pose_around(vec3 eyes, float yaw, float elevation,
    float distance, vec3 center, versor rotation);

bool zns_home_is_launcher(struct zn_view *view);

/** A bar menu opened or closed: everything but the bar steps back meanwhile. */
void zns_home_set_menu(struct zns_home *self, bool open);

/** The windows are back from the overview: all but `except` (nullable) step
 * back again, if there is something in front that they made room for. */
void zns_home_restage(struct zns_home *self, struct zns_view *except);

/** Whether the view is the top bar (app id ZNS_BAR_APP_ID). */
bool zns_home_is_bar(struct zn_view *view);

/** Whether the view is an agent's panel: Atrium (ZNS_ASSISTANT_APP_ID) or
 * another agent (ZNS_AGENT_APP_ID_PREFIX...). */
bool zns_home_is_assistant(struct zn_view *view);

/** Gives a newly mapped agent panel its place in the dock. */
void zns_home_dock_new_agent(struct zns_home *self, struct zns_view *view);

/** Puts the top bar straight in front of the user, at its chosen height. */
void zns_home_place_bar(struct zns_view *bar);

/** Every head pose: the bar keeps up with the user (see zns_home::bar). */
void zns_home_follow_head(struct zns_home *self);

/**
 * The grip went down with the controller aimed along the ray: if that's at
 * the bar, the controller now moves it up and down (true).
 */
bool zns_home_bar_grab(struct zns_home *self, vec3 origin, vec3 direction);

/** The held controller now points this way. */
void zns_home_bar_drag(struct zns_home *self, vec3 direction);

/** The grip let go of the bar. */
void zns_home_bar_release(struct zns_home *self);

/** Starts sliding the bar up and down with a ray pointing this way. */
void zns_home_bar_drag_begin(struct zns_home *self, vec3 direction);

/** Whether the window is Atrium riding on the bar (the bar places it). */
bool zns_home_is_docked(struct zns_view *view);

/** Whether it is the bar, or rides on it, and the bar has faded away: it
 * isn't drawn, and the ray goes through. */
bool zns_home_is_faded(struct zns_view *view);

/** The bar is there at once: the headset was taken off. */
void zns_home_show_bar(struct zns_home *self);

/** Atrium's window is being carried (true) or was let go. Let go near its
 * spot on the bar, it rides on the bar again; elsewhere it stays there. */
void zns_home_orb_hold(struct zns_view *view, bool held);

/** Moves the bar to this height (radians from eye level, clamped). */
void zns_home_bar_set_elevation(struct zns_home *self, float elevation);

/** The bar's height, in radians from eye level. */
float zns_home_bar_get_elevation(struct zns_home *self);

/** Half the bar's height as seen from the eyes (radians): 54 px at its
 * scale and distance. */
#define ZNS_BAR_HALF_ANGLE 0.0277f

/** Shows the launcher in front of the user and moves other windows back. */
void zns_home_place(struct zns_home *self, struct zns_view *launcher);

/** Called for every zns_view going away; restores windows if it's Home. */
/** A press somewhere: one off the open Apps tray (and off the bar) closes
 * the tray. target is nullable (pointing at nothing). */
void zns_home_click_away(struct zns_home *self, struct zns_node *target);

void zns_home_handle_view_destroy(struct zns_home *self, struct zns_view *view);

/**
 * Glides a window so its top-left corner ends at corner, turning to
 * rotation on the way (tiling: the app may take its new size midway).
 */
void zns_home_animate_corner(struct zns_home *self, struct zns_view *view,
    vec3 corner, versor rotation, uint32_t duration_ms);

/** Glides the window's center to `to` over `duration_ms`. */
void zns_home_animate(struct zns_home *self, struct zns_view *view, vec3 to,
    uint32_t duration_ms);

/** The user took hold of the window: it stays wherever they put it. */
void zns_home_release_view(struct zns_view *view);

/** It fades in: it is there again, or wants to be noticed. (Nothing glides or
 * fades if the user turned animations off.) */
void zns_home_play_appear(struct zns_view *view);

/** Its pose, or the one it is gliding to. */
void zns_home_get_goal(struct zns_view *view, vec3 center, versor rotation,
    float *pixel_per_meter);

/** Glides the window to a whole new pose: moving, turning and scaling. */
void zns_home_animate_pose(struct zns_home *self, struct zns_view *view,
    vec3 center, versor rotation, float pixel_per_meter, uint32_t duration_ms);

/** Where the window belongs: the end of its glide, or its own place while it
 * is stepped back or in the overview. */
void zns_home_get_rest(struct zns_view *view, vec3 center, versor rotation,
    float *pixel_per_meter);

/**
 * Theatre (fullscreen in VR) on or off for `view`: it becomes a big curved
 * screen out in front of the user and the other windows step back behind
 * it; off, everything returns to where it was.
 */
void zns_home_set_theatre(
    struct zns_home *self, struct zns_view *view, bool theatre);
