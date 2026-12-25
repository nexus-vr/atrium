#pragma once

#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <zwnr/backend.h>

#include "zen/appearance/system.h"
#include "zen/config/config.h"
#include "zen/data-device-manager.h"
#include "zen/input/input-manager.h"
#include "zen/remote.h"
#include "zen/scene.h"
#include "zen/screen/compositor.h"
#include "zen/shell/shell.h"

enum zn_display_system_state {
  ZN_DISPLAY_SYSTEM_SCREEN,
  ZN_DISPLAY_SYSTEM_IMMERSIVE,
};

struct zn_server {
  struct wl_display *display;
  struct wl_event_loop *loop;
  struct wlr_backend *wlr_backend;
  struct zwnr_backend *zwnr_backend;
  struct wlr_renderer *renderer;
  struct wlr_allocator *allocator;

  struct zn_screen_compositor *screen_compositor;

  struct zn_data_device_manager *data_device_manager;
  struct zn_input_manager *input_manager;
  struct zn_remote *remote;
  struct zna_system *appearance_system;
  struct zn_shell *shell;
  struct zn_scene *scene;    // nonnull
  struct zn_config *config;  // nonnull
  struct zn_xr_input *xr_input;  // nonnull after creation

  // lets screenshot tools (grim) capture the monitor
  struct wlr_screencopy_manager_v1 *screencopy_manager;
  struct wlr_virtual_keyboard_manager_v1 *virtual_keyboard_manager;
  // where the monitors are, for apps (xdg_output); as scene->screen_layout
  struct wlr_output_layout *output_layout;
  // X11 apps (Wine, Steam games, older programs); started on first use
  struct wlr_xwayland *xwayland;  // nullable

  enum zn_display_system_state display_system;

  struct wl_event_source *test_frame_timer;  // nullable: only in tests
  struct zn_test_input *test_input;  // nullable: made-up controllers, in tests
  pid_t default_space_app_pid;

  // Atrium's look: false Vanta (dark), true Chalk (light); window frames
  // follow it (~/.config/zen-desktop/theme, "theme light|dark" on the FIFO)
  bool light_theme;

  // the lock screen is up (zns/shell.h): every window but the lock panel is
  // concealed, gets no focus or pointer, and desktop shortcuts are off
  bool screen_locked;
  // when the user last did anything (keys, pointer, controller buttons, a
  // head movement): CLOCK_MONOTONIC msec, for locking when idle
  int64_t last_activity_msec;
  // something asks to stay awake (a playing video): no idle lock. Apps via
  // the idle-inhibit protocol (counted while their surface exists), and the
  // system via logind idle inhibitors ("idle-inhibit 1|0" from the bar)
  struct wlr_idle_inhibit_manager_v1 *idle_inhibit_manager;
  int idle_inhibitors;
  bool idle_inhibited_by_system;
  struct wl_listener new_idle_inhibitor_listener;
  // games and 3D apps: raw mouse movement (relative pointer) and pointer
  // lock/confine; while the focused app holds a lock the mouse stops moving
  // the ray or cursor and only feeds the app
  struct wlr_relative_pointer_manager_v1 *relative_pointer_manager;
  struct wlr_pointer_constraints_v1 *pointer_constraints;
  struct wlr_pointer_constraint_v1 *active_constraint;
  struct wl_listener new_pointer_constraint_listener;
  struct wl_listener active_constraint_destroy_listener;

  char *socket;

  struct wl_listener new_input_listener;
  struct wl_listener new_virtual_keyboard_listener;
  struct wl_listener xwayland_ready_listener;
  struct wl_listener xwayland_new_surface_listener;
  struct wl_listener new_output_listener;
  struct wl_listener new_virtual_object_listener;

  struct {
    struct wl_signal
        display_system_changed;  // (enum zn_display_system_state *)
  } events;

  int exit_code;
  bool exitted;
};

struct zn_server *zn_server_get_singleton(void);

int64_t zn_server_now_msec(void);

/** The user did something: restarts the idle clock. */
void zn_server_note_activity(void);

/** True while an app or the system asks to keep the session awake */
bool zn_server_idle_inhibited(void);

/** Activate the pointer constraint of the surface under the pointer (if any)
 * and deactivate the previous one */
void zn_server_update_pointer_constraint(void);

/** True while the app under the pointer has locked it (mouse look) */
bool zn_server_pointer_locked(void);

void zn_server_change_display_system(
    struct zn_server *self, enum zn_display_system_state display_system);

/** returns exit code */
int zn_server_run(struct zn_server *self);

void zn_server_terminate(struct zn_server *self, int exit_code);

struct zn_server *zn_server_create(struct wl_display *display);

void zn_server_destroy_resources(struct zn_server *self);

void zn_server_destroy(struct zn_server *self);
