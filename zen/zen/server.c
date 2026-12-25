#include "zen/server.h"

#include <fcntl.h>
#include <wlr/xwayland.h>

#include "zen/screen/xwayland.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <zen-common.h>

#include "protocols/picture.h"
#include "zen/appearance/system.h"
#include "zen/config/config-parser.h"
#include "zen/config/config.h"
#include "zen/cursor.h"
#include "zen/protocols.h"
#include "zen/ray.h"
#include "zen/screen-layout.h"
#include "zen/screen/output.h"
#include "zen/test-input.h"
#include "zen/view.h"
#include "zen/virtual-object.h"
#include "zen/wlr/render/glew.h"
#include "zen/hook.h"
#include "zen/xr-input.h"
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include "zen/input/seat.h"
#include "zen/input/x11-drag.h"

static struct zn_server *server_singleton = NULL;

static void
zn_server_handle_new_input(struct wl_listener *listener, void *data)
{
  struct zn_server *self = zn_container_of(listener, self, new_input_listener);
  struct wlr_input_device *wlr_input = data;
  zn_input_manager_handle_new_wlr_input(self->input_manager, wlr_input);
}

static void
zn_server_handle_xwayland_ready(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_server *self =
      zn_container_of(listener, self, xwayland_ready_listener);
  wlr_xwayland_set_seat(self->xwayland, self->input_manager->seat->wlr_seat);
  zn_bell_watch_x11(self->xwayland);
  zn_x11_drag_init(self->xwayland);
  zn_info("Xwayland is ready on DISPLAY=%s", self->xwayland->display_name);
}

static void
zn_server_handle_xwayland_new_surface(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  zn_xwayland_view_create(data);
}

static void
zn_server_handle_new_virtual_keyboard(struct wl_listener *listener, void *data)
{
  struct zn_server *self =
      zn_container_of(listener, self, new_virtual_keyboard_listener);
  struct wlr_virtual_keyboard_v1 *keyboard = data;
  zn_input_manager_handle_new_wlr_input(
      self->input_manager, &keyboard->input_device);
}

static void
zn_server_handle_new_output(struct wl_listener *listener, void *data)
{
  struct zn_server *self = zn_container_of(listener, self, new_output_listener);
  struct wlr_output *wlr_output = data;
  struct zn_output *output;

  zn_debug("New output %p: %s (non-desktop: %d)", (void *)wlr_output,
      wlr_output->name, wlr_output->non_desktop);

  if (wlr_output->non_desktop) {
    zn_debug("Skip non-desktop output");
    // TODO: DRM lease support for VR headsets
    return;
  }

  if (wlr_output_init_render(wlr_output, self->allocator, self->renderer) ==
      false) {
    zn_abort("Failed to initialize output renderer");
    return;
  }

  output = zn_output_create(wlr_output);
  if (output == NULL) {
    zn_error("Failed to create a zn_output");
    zn_terminate(EXIT_FAILURE);
    return;
  }

  zn_scene_new_screen(self->scene, output->screen);

  struct zn_screen *screen;
  wl_list_for_each (screen, &self->scene->screen_layout->screen_list, link) {
    output = screen->user_data;
    wlr_output_layout_add(
        self->output_layout, output->wlr_output, screen->x, screen->y);
  }
}

static void
zn_server_handle_new_virtual_object(struct wl_listener *listener, void *data)
{
  struct zn_server *self =
      zn_container_of(listener, self, new_virtual_object_listener);
  struct zwnr_virtual_object *zwnr_virtual_object = data;

  (void)zn_virtual_object_create(zwnr_virtual_object);
}

int64_t
zn_server_now_msec(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void
zn_server_note_activity(void)
{
  if (server_singleton) server_singleton->last_activity_msec = zn_server_now_msec();
  zn_idle_notify_activity();
}

bool
zn_server_idle_inhibited(void)
{
  struct zn_server *self = server_singleton;
  if (!self) return false;
  if (self->idle_inhibited_by_system) return true;
  if (self->idle_inhibitors == 0) return false;
  // a film counts while you can see it: not minimized, not on another
  // workspace, not behind the lock
  struct wlr_idle_inhibitor_v1 *inhibitor;
  wl_list_for_each (inhibitor, &self->idle_inhibit_manager->inhibitors, link) {
    struct wlr_surface *root = wlr_surface_get_root_surface(inhibitor->surface);
    struct zn_view *view;
    wl_list_for_each (view, &self->scene->view_list, link) {
      if (view->surface == root && !zn_view_is_absent(view)) return true;
    }
  }
  return false;
}

struct zn_idle_inhibitor {
  struct wl_listener destroy_listener;
};

static void
zn_server_handle_idle_inhibitor_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_idle_inhibitor *self =
      zn_container_of(listener, self, destroy_listener);
  if (server_singleton && server_singleton->idle_inhibitors > 0) {
    server_singleton->idle_inhibitors--;
    // the idle countdown starts now, not from before the video
    zn_server_note_activity();
    if (server_singleton->idle_inhibitors == 0)
      zn_info("No app keeps the session awake any more");
  }
  wl_list_remove(&self->destroy_listener.link);
  free(self);
}

static void
zn_server_handle_new_idle_inhibitor(struct wl_listener *listener, void *data)
{
  struct zn_server *self =
      zn_container_of(listener, self, new_idle_inhibitor_listener);
  struct wlr_idle_inhibitor_v1 *inhibitor = data;
  struct zn_idle_inhibitor *tracker = calloc(1, sizeof *tracker);
  if (tracker == NULL) return;
  tracker->destroy_listener.notify = zn_server_handle_idle_inhibitor_destroy;
  wl_signal_add(&inhibitor->events.destroy, &tracker->destroy_listener);
  if (self->idle_inhibitors++ == 0)
    zn_info("An app keeps the session awake (no idle lock)");
}

static void
zn_server_set_active_constraint(
    struct zn_server *self, struct wlr_pointer_constraint_v1 *constraint)
{
  if (self->active_constraint == constraint) return;
  if (self->active_constraint) {
    wl_list_remove(&self->active_constraint_destroy_listener.link);
    wl_list_init(&self->active_constraint_destroy_listener.link);
    wlr_pointer_constraint_v1_send_deactivated(self->active_constraint);
    zn_info("Pointer released by the app");
  }
  self->active_constraint = constraint;
  if (constraint) {
    wl_signal_add(&constraint->events.destroy,
        &self->active_constraint_destroy_listener);
    wlr_pointer_constraint_v1_send_activated(constraint);
    zn_info("Pointer %s by the app", constraint->type ==
        WLR_POINTER_CONSTRAINT_V1_LOCKED ? "locked" : "confined");
  }
}

static void
zn_server_handle_active_constraint_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_server *self =
      zn_container_of(listener, self, active_constraint_destroy_listener);
  wl_list_remove(&self->active_constraint_destroy_listener.link);
  wl_list_init(&self->active_constraint_destroy_listener.link);
  self->active_constraint = NULL;  // gone: nothing to send it
}

void
zn_server_update_pointer_constraint(void)
{
  struct zn_server *self = server_singleton;
  if (!self || !self->pointer_constraints || !self->input_manager) return;
  struct wlr_seat *seat = self->input_manager->seat->wlr_seat;
  struct wlr_surface *surface = seat->pointer_state.focused_surface;
  struct wlr_pointer_constraint_v1 *constraint = NULL;
  // behind the lock screen no app keeps the pointer
  if (surface && !self->screen_locked) {
    constraint = wlr_pointer_constraints_v1_constraint_for_surface(
        self->pointer_constraints, surface, seat);
  }
  zn_server_set_active_constraint(self, constraint);
}

bool
zn_server_pointer_locked(void)
{
  return server_singleton && server_singleton->active_constraint &&
         server_singleton->active_constraint->type ==
             WLR_POINTER_CONSTRAINT_V1_LOCKED;
}

static void
zn_server_handle_new_pointer_constraint(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  UNUSED(data);
  zn_server_update_pointer_constraint();
}

struct zn_server *
zn_server_get_singleton(void)
{
  zn_assert(server_singleton != NULL,
      "zn_server_get_singleton was called before creating zn_server");
  return server_singleton;
}

void
zn_server_change_display_system(
    struct zn_server *self, enum zn_display_system_state display_system)
{
  struct zn_screen *screen;

  if (self->display_system == display_system) return;

  self->display_system = ZN_DISPLAY_SYSTEM_SCREEN;  // enable screen damage

  wl_list_for_each (screen, &self->scene->screen_layout->screen_list, link) {
    zn_screen_damage_whole(screen);
  }

  self->display_system = display_system;

  wl_signal_emit(&self->events.display_system_changed, &self->display_system);
}

/** Tests with no headset: apps are told to draw, as its frames would. */
static int
zn_server_handle_test_frame(void *data)
{
  struct zn_server *self = data;
  struct zn_screen *screen;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  // with a stand-in headset (tests/headset.py) its own frames do
  if (zna_system_get_current_session(self->appearance_system) == NULL) {
    wl_list_for_each (screen, &self->scene->screen_layout->screen_list, link) {
      zn_screen_send_frame_done(screen, &now);
    }
  }
  wl_event_source_timer_update(self->test_frame_timer, 16);
  return 0;
}

/** returns exit code */
int
zn_server_run(struct zn_server *self)
{
  if (!wlr_backend_start(self->wlr_backend)) {
    zn_error("Failed to start backend");
    return EXIT_FAILURE;
  }

  self->default_space_app_pid =
      zn_launch_command(self->config->space_default_app);
  if (self->default_space_app_pid < 0) {
    zn_error("Failed to launch default space app");
    return EXIT_FAILURE;
  }

  // tests (tools/zen-test): laid out as in VR, with no headset; "0": as on the
  // monitor
  const char *test = getenv("ZEN_TEST_IMMERSIVE");
  if (test && strcmp(test, "0") != 0) {
    zn_server_change_display_system(self, ZN_DISPLAY_SYSTEM_IMMERSIVE);
    self->test_frame_timer =
        wl_event_loop_add_timer(self->loop, zn_server_handle_test_frame, self);
    wl_event_source_timer_update(self->test_frame_timer, 16);
    self->test_input = zn_test_input_create();
  }

  // e.g. start the launcher and voice typing in the background
  zn_hook_run("session-start", NULL);

  if (!self->exitted) {
    wl_display_run(self->display);
  }

  return self->exit_code;
}

void
zn_server_terminate(struct zn_server *self, int exit_code)
{
  // FIXME: request session destruction, which results in display system change
  if (self->exitted) return;
  zn_server_change_display_system(self, ZN_DISPLAY_SYSTEM_SCREEN);
  self->exit_code = exit_code;
  self->exitted = true;
  wl_display_terminate(self->display);
}

struct zn_server *
zn_server_create(struct wl_display *display)
{
  struct zn_server *self;
  char socket_name_candidate[16];
  char *xdg;
  int drm_fd = -1;

  if (!zn_assert(server_singleton == NULL,
          "Tried to create zn_server multiple times")) {
    goto err;
  }

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  server_singleton = self;

  {  // the look, as zen-theme last set it
    const char *home = getenv("HOME");
    char path[512], name[16] = "";
    snprintf(path, sizeof path, "%s/.config/zen-desktop/theme", home ? home : "");
    FILE *file = fopen(path, "r");
    if (file) {
      if (fscanf(file, "%15s", name) != 1) name[0] = '\0';
      fclose(file);
    }
    self->light_theme = strcmp(name, "chalk") == 0;
  }

  toml_result_t config_result = zn_config_get_toml_result();
  self->config =
      zn_config_create(config_result.ok ? &config_result.toptab : NULL);
  toml_free(config_result);
  if (self->config == NULL) {
    zn_error("Failed to create a config object");
    goto err_free;
  }

  self->display = display;
  self->exit_code = EXIT_FAILURE;
  self->exitted = false;
  self->loop = wl_display_get_event_loop(display);
  self->display_system = ZN_DISPLAY_SYSTEM_SCREEN;

  wl_signal_init(&self->events.display_system_changed);

  self->zwnr_backend = zwnr_backend_create(self->display);
  if (self->zwnr_backend == NULL) {
    zn_error("Failed to create a zwnr_backend");
    goto err_config;
  }

  self->wlr_backend = wlr_backend_autocreate(self->display);
  if (self->wlr_backend == NULL) {
    zn_error("Failed to create a wlr_backend");
    goto err_zwnr_backend;
  }

  drm_fd = wlr_backend_get_drm_fd(self->wlr_backend);
  if (drm_fd < 0 && getenv("ZEN_TEST_IMMERSIVE"))  // headless: draws on the GPU
    drm_fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
  if (drm_fd < 0) {
    zn_error("Failed to get drm fd");
    goto err_wlr_backend;
  }

  self->renderer = wlr_glew_renderer_create_with_drm_fd(drm_fd);
  if (self->renderer == NULL) {
    zn_error("Failed to create renderer");
    goto err_wlr_backend;
  }

  if (wlr_renderer_init_wl_display(self->renderer, self->display) == false) {
    zn_error("Failed to initialize renderer with wl_display");
    goto err_renderer;
  }

  self->allocator = wlr_allocator_autocreate(self->wlr_backend, self->renderer);
  if (self->allocator == NULL) {
    zn_error("Failed to create allocator");
    goto err_renderer;
  }

  self->screen_compositor =
      zn_screen_compositor_create(self->display, self->renderer);
  if (self->screen_compositor == NULL) {
    zn_error("Failed to create zn_screen_compositor");
    goto err_allocator;
  }

  self->appearance_system = zna_system_create(self->display);
  if (self->appearance_system == NULL) {
    zn_error("Failed to create a zna_system");
    goto err_screen_compositor;
  }

  self->scene = zn_scene_create();
  if (self->scene == NULL) {
    zn_error("Failed to create a zn_scene");
    goto err_appearance;
  }

  self->remote = zn_remote_create(self->display);
  if (self->remote == NULL) {
    zn_error("Failed to create a zn_remote");
    goto err_scene;
  }

  for (int i = 1; i <= 32; i++) {
    sprintf(socket_name_candidate, "wayland-%d", i);
    if (wl_display_add_socket(self->display, socket_name_candidate) >= 0) {
      self->socket = strdup(socket_name_candidate);
      break;
    }
  }

  if (self->socket == NULL) {
    zn_error("Failed to open wayland socket");
    goto err_remote;
  }

  setenv("WAYLAND_DISPLAY", self->socket, true);
  xdg = getenv("XDG_RUNTIME_DIR");
  zn_debug("WAYLAND_DISPLAY=%s", self->socket);
  zn_debug("XDG_RUNTIME_DIR=%s", xdg);

  self->shell = zn_shell_create(self->display, self->scene);
  if (self->shell == NULL) {
    zn_error("Failed to create zn_shell");
    goto err_socket;
  }

  zn_scene_initialize_boards(self->scene, self->config->board_initial_count);

  zn_ray_set_default_grab(
      self->scene->ray, zn_shell_get_default_grab(self->shell));

  self->input_manager = zn_input_manager_create(self->display);
  if (self->input_manager == NULL) {
    zn_error("Failed to create input manager");
    goto err_shell;
  }

  self->data_device_manager = zn_data_device_manager_create(self->display);
  if (self->data_device_manager == NULL) {
    zn_error("Failed to create data device manager");
    goto err_input_manager;
  }

  self->screencopy_manager = wlr_screencopy_manager_v1_create(self->display);
  if (self->screencopy_manager == NULL) {
    zn_warn("Failed to create a screencopy manager; screenshots disabled");
  }

  self->relative_pointer_manager =
      wlr_relative_pointer_manager_v1_create(self->display);
  self->pointer_constraints = wlr_pointer_constraints_v1_create(self->display);
  wl_list_init(&self->active_constraint_destroy_listener.link);
  self->active_constraint_destroy_listener.notify =
      zn_server_handle_active_constraint_destroy;
  if (self->pointer_constraints) {
    self->new_pointer_constraint_listener.notify =
        zn_server_handle_new_pointer_constraint;
    wl_signal_add(&self->pointer_constraints->events.new_constraint,
        &self->new_pointer_constraint_listener);
  }

  self->idle_inhibit_manager = wlr_idle_inhibit_v1_create(self->display);
  if (self->idle_inhibit_manager == NULL) {
    zn_warn("Failed to create an idle inhibit manager");
  } else {
    self->new_idle_inhibitor_listener.notify =
        zn_server_handle_new_idle_inhibitor;
    wl_signal_add(&self->idle_inhibit_manager->events.new_inhibitor,
        &self->new_idle_inhibitor_listener);
  }

  self->virtual_keyboard_manager =
      wlr_virtual_keyboard_manager_v1_create(self->display);
  if (self->virtual_keyboard_manager == NULL) {
    zn_warn("Failed to create a virtual keyboard manager; no voice typing");
  } else {
    self->new_virtual_keyboard_listener.notify =
        zn_server_handle_new_virtual_keyboard;
    wl_signal_add(&self->virtual_keyboard_manager->events.new_virtual_keyboard,
        &self->new_virtual_keyboard_listener);
  }

  self->output_layout = wlr_output_layout_create();
  if (self->output_layout == NULL) {
    zn_error("Failed to create an output layout");
    goto err_data_device_manager;
  }

  zn_protocols_init_picture(self);
  zn_protocols_init_windows(self);
  zn_protocols_init_input(self);

  // lazy: Xwayland starts when the first X11 app connects
  self->xwayland = wlr_xwayland_create(
      self->display, self->screen_compositor->compositor, true);
  if (self->xwayland == NULL) {
    zn_warn("Failed to start Xwayland; X11 apps won't open");
  } else {
    self->xwayland_ready_listener.notify = zn_server_handle_xwayland_ready;
    wl_signal_add(&self->xwayland->events.ready, &self->xwayland_ready_listener);
    self->xwayland_new_surface_listener.notify =
        zn_server_handle_xwayland_new_surface;
    wl_signal_add(&self->xwayland->events.new_surface,
        &self->xwayland_new_surface_listener);
    setenv("DISPLAY", self->xwayland->display_name, true);
    zn_info("X11 apps: DISPLAY=%s", self->xwayland->display_name);
  }

  self->xr_input = zn_xr_input_create();
  if (self->xr_input == NULL) {
    zn_error("Failed to create XR input");
    goto err_data_device_manager;
  }

  zn_scene_setup_keybindings(self->scene);
  zn_shell_setup_keybindings(self->shell);
  zna_system_setup_keybindings(self->appearance_system);

  self->new_input_listener.notify = zn_server_handle_new_input;
  wl_signal_add(
      &self->wlr_backend->events.new_input, &self->new_input_listener);

  self->new_output_listener.notify = zn_server_handle_new_output;
  wl_signal_add(
      &self->wlr_backend->events.new_output, &self->new_output_listener);

  self->new_virtual_object_listener.notify =
      zn_server_handle_new_virtual_object;
  wl_signal_add(&self->zwnr_backend->events.new_virtual_object,
      &self->new_virtual_object_listener);

  zwnr_backend_activate(self->zwnr_backend);

  return self;

err_data_device_manager:
  zn_data_device_manager_destroy(self->data_device_manager);

err_input_manager:
  zn_input_manager_destroy(self->input_manager);

err_shell:
  zn_shell_destroy(self->shell);

err_socket:
  free(self->socket);

err_remote:
  zn_remote_destroy(self->remote);

err_scene:
  zn_scene_destroy(self->scene);

err_appearance:
  zna_system_destroy(self->appearance_system);

err_screen_compositor:
  zn_screen_compositor_destroy(self->screen_compositor);

err_allocator:
  wlr_allocator_destroy(self->allocator);

err_renderer:
  wlr_renderer_destroy(self->renderer);

err_wlr_backend:
  wlr_backend_destroy(self->wlr_backend);

err_zwnr_backend:
  zwnr_backend_destroy(self->zwnr_backend);

err_config:
  zn_config_destroy(self->config);

err_free:
  server_singleton = NULL;
  free(self);

err:
  return NULL;
}

void
zn_server_destroy_resources(struct zn_server *self)
{
  if (self->test_frame_timer) wl_event_source_remove(self->test_frame_timer);
  if (self->test_input) zn_test_input_destroy(self->test_input);
  self->test_input = NULL;
  if (self->xwayland) {
    wl_list_remove(&self->xwayland_ready_listener.link);
    wl_list_remove(&self->xwayland_new_surface_listener.link);
    wlr_xwayland_destroy(self->xwayland);
    self->xwayland = NULL;
  }
  wlr_backend_destroy(self->wlr_backend);
  wl_display_destroy_clients(self->display);

  zn_scene_destroy_resources(self->scene);
}

void
zn_server_destroy(struct zn_server *self)
{
  if (self->virtual_keyboard_manager) {
    wl_list_remove(&self->new_virtual_keyboard_listener.link);
  }
  zn_xr_input_destroy(self->xr_input);
  zn_data_device_manager_destroy(self->data_device_manager);
  zn_input_manager_destroy(self->input_manager);
  zn_shell_destroy(self->shell);
  free(self->socket);
  zn_remote_destroy(self->remote);
  zn_scene_destroy(self->scene);
  zna_system_destroy(self->appearance_system);
  wlr_output_layout_destroy(self->output_layout);
  zn_screen_compositor_destroy(self->screen_compositor);
  wlr_allocator_destroy(self->allocator);
  wlr_renderer_destroy(self->renderer);
  zwnr_backend_destroy(self->zwnr_backend);
  zn_config_destroy(self->config);
  server_singleton = NULL;
  free(self);
}
