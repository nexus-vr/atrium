#include "system.h"

#include <linux/input.h>
#include <math.h>
#include <zen-common.h>
#include <zwnr/gl-buffer.h>
#include <zwnr/gl-shader.h>
#include <zwnr/rendering-unit.h>

#include "shader-inventory.h"
#include "virtual-object/gl-base-technique.h"
#include "virtual-object/gl-buffer.h"
#include "virtual-object/gl-program.h"
#include "virtual-object/gl-sampler.h"
#include "virtual-object/gl-shader.h"
#include "virtual-object/gl-texture.h"
#include "virtual-object/gl-vertex-array.h"
#include "virtual-object/rendering-unit.h"
#include "zen/server.h"

#define FASTEST_CABLE 500000  // bytes a millisecond: more than USB 3 carries

static void
zna_system_handle_exit_immersive(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  struct zna_system *self = data;

  if (!self->current_session) {
    return;
  }

  wl_signal_emit(&self->current_session->events.disconnected, NULL);
}

void
zna_system_set_current_session(
    struct zna_system *self, struct znr_session *session)
{
  struct zn_server *server = zn_server_get_singleton();

  if (self->current_session) {
    wl_list_remove(&self->current_session_disconnected_listener.link);
    wl_list_init(&self->current_session_disconnected_listener.link);
    wl_list_remove(&self->current_session_frame_listener.link);
    wl_list_init(&self->current_session_frame_listener.link);
    znr_session_destroy(self->current_session);
    znr_dispatcher_destroy(self->dispatcher);
    self->dispatcher = NULL;
    znr_dispatcher_destroy(self->high_priority_dispatcher);
    self->high_priority_dispatcher = NULL;
    self->current_session = NULL;

    zn_debug("The current session was destroyed");
    wl_signal_emit(&self->events.current_session_destroyed, NULL);
  }

  self->busy_since_msec = 0;
  if (session) {
    self->current_session = session;
    wl_signal_add(&session->events.disconnected,
        &self->current_session_disconnected_listener);

    self->dispatcher =
        znr_remote_create_dispatcher(server->remote->znr_remote, session);
    self->high_priority_dispatcher =
        znr_remote_create_dispatcher(server->remote->znr_remote, session);

    wl_signal_add(
        &self->dispatcher->events.frame, &self->current_session_frame_listener);

    zn_debug("The current session is newly created");
    wl_signal_emit(&self->events.current_session_created, NULL);

    zn_server_change_display_system(server, ZN_DISPLAY_SYSTEM_IMMERSIVE);
  } else {
    zn_server_change_display_system(server, ZN_DISPLAY_SYSTEM_SCREEN);
  }
}

static void
zna_system_handle_current_session_frame(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zna_system *self =
      zn_container_of(listener, self, current_session_frame_listener);

  zna_look_move_lens(self);
  wl_signal_emit(&self->events.current_session_frame, NULL);
}

static void
zna_system_handle_current_session_disconnected(
    struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, current_session_disconnected_listener);
  UNUSED(data);
  zna_system_set_current_session(self, NULL);
}

static void
zna_system_handle_new_rendering_unit(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_rendering_unit_listener);
  struct zwnr_rendering_unit *unit = data;

  (void)zna_rendering_unit_create(unit, self);
}

static void
zna_system_handle_new_gl_buffer(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_buffer_listener);
  struct zwnr_gl_buffer *gl_buffer = data;

  (void)zna_gl_buffer_create(gl_buffer, self);
}

static void
zna_system_handle_new_gl_base_technique(
    struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_base_technique_listener);
  struct zwnr_gl_base_technique *gl_base_technique = data;

  (void)zna_gl_base_technique_create(gl_base_technique, self);
}

static void
zna_system_handle_new_gl_vertex_array(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_vertex_array_listener);
  struct zwnr_gl_vertex_array *gl_vertex_array = data;

  (void)zna_gl_vertex_array_create(gl_vertex_array, self);
}

static void
zna_system_handle_new_gl_sampler(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_sampler_listener);

  struct zwnr_gl_sampler *gl_sampler = data;

  (void)zna_gl_sampler_create(gl_sampler, self);
}

static void
zna_system_handle_new_gl_shader(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_shader_listener);

  struct zwnr_gl_shader *shader = data;

  (void)zna_gl_shader_create(shader, self);
}

static void
zna_system_handle_new_gl_texture(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_texture_listener);

  struct zwnr_gl_texture *texture = data;

  (void)zna_gl_texture_create(texture, self);
}

static void
zna_system_handle_new_gl_program(struct wl_listener *listener, void *data)
{
  struct zna_system *self =
      zn_container_of(listener, self, new_gl_program_listener);

  struct zwnr_gl_program *program = data;

  (void)zna_gl_program_create(program, self);
}

static int
zna_system_handle_arrival_timer(void *data)
{
  struct zna_system *self = data;
  if (self->current_session == NULL) return 0;
  (void)zna_system_has_arrived(self, 0);
  if (self->busy_since_msec != 0) {
    // often enough to know how long they take within a few percent
    int64_t busy = zn_server_now_msec() - self->busy_since_msec;
    wl_event_source_timer_update(self->arrival_timer, (int)(2 + busy / 16));
  }
  return 0;
}

void
zna_system_note_sent(struct zna_system *self, size_t bytes, int64_t msec)
{
  if (self->busy_since_msec == 0) {
    self->busy_since_msec = msec;
    wl_event_source_timer_update(self->arrival_timer, 2);
  }
  self->under_way = false;
  if (self->earliest_msec < msec + 3) self->earliest_msec = msec + 3;
  self->earliest_msec += bytes / FASTEST_CABLE;
  self->sent_bytes += bytes;
}

int64_t
zna_system_get_busy_msec(struct zna_system *self)
{
  return self->busy_msec + (self->busy_since_msec != 0
                                   ? zn_server_now_msec() - self->busy_since_msec
                                   : 0);
}

bool
zna_system_has_arrived(struct zna_system *self, int64_t sent_msec)
{
  int64_t now = zn_server_now_msec();
  // It takes a moment until a picture counts as on its way, longer when it is
  // large or the PC busy, and a few small messages follow it. Should there be
  // no end of those, half a second will do.
  if (znr_dispatcher_get_pending(self->dispatcher) > 3) {
    self->under_way = true;
  } else if (now > self->earliest_msec + (self->under_way ? 0 : 5)) {
    // one that wasn't seen on its way was quick
    if (self->busy_since_msec != 0)
      self->busy_msec += (self->under_way ? now : self->earliest_msec) -
                         self->busy_since_msec;
    self->busy_since_msec = 0;
    self->all_arrived_msec = now;
  }
  return sent_msec < self->all_arrived_msec || now - sent_msec > 500;
}

void
zna_system_setup_keybindings(struct zna_system *self)
{
  struct zn_server *server = zn_server_get_singleton();
  zn_input_manager_add_key_binding(server->input_manager, KEY_V,
      WLR_MODIFIER_LOGO, zna_system_handle_exit_immersive, self);
}

struct znr_session *
zna_system_get_current_session(struct zna_system *self)
{
  return self->current_session;
}

void
zna_system_add_session_listeners(struct zna_system *self,
    struct wl_listener *created, struct wl_listener *destroyed)
{
  wl_signal_add(&self->events.current_session_created, created);
  wl_signal_add(&self->events.current_session_destroyed, destroyed);
}

struct zna_system *
zna_system_create(struct wl_display *display)
{
  struct zna_system *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->display = display;
  self->current_session = NULL;
  self->arrival_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(display), zna_system_handle_arrival_timer, self);

  self->gles = zwnr_gles_v32_create(self->display);
  if (self->gles == NULL) {
    zn_error("Failed to create zwnr_gles_v32");
    goto err_free;
  }

  wl_signal_init(&self->events.current_session_created);
  wl_signal_init(&self->events.current_session_destroyed);
  wl_signal_init(&self->events.current_session_frame);
  wl_signal_init(&self->events.look_changed);

  self->new_rendering_unit_listener.notify =
      zna_system_handle_new_rendering_unit;
  wl_signal_add(&self->gles->events.new_rendering_unit,
      &self->new_rendering_unit_listener);

  self->new_gl_buffer_listener.notify = zna_system_handle_new_gl_buffer;
  wl_signal_add(
      &self->gles->events.new_gl_buffer, &self->new_gl_buffer_listener);

  self->new_gl_base_technique_listener.notify =
      zna_system_handle_new_gl_base_technique;
  wl_signal_add(&self->gles->events.new_gl_base_technique,
      &self->new_gl_base_technique_listener);

  self->new_gl_vertex_array_listener.notify =
      zna_system_handle_new_gl_vertex_array;
  wl_signal_add(&self->gles->events.new_gl_vertex_array,
      &self->new_gl_vertex_array_listener);

  self->new_gl_sampler_listener.notify = zna_system_handle_new_gl_sampler;
  wl_signal_add(
      &self->gles->events.new_gl_sampler, &self->new_gl_sampler_listener);

  self->new_gl_shader_listener.notify = zna_system_handle_new_gl_shader;
  wl_signal_add(
      &self->gles->events.new_gl_shader, &self->new_gl_shader_listener);

  self->new_gl_program_listener.notify = zna_system_handle_new_gl_program;
  wl_signal_add(
      &self->gles->events.new_gl_program, &self->new_gl_program_listener);

  self->new_gl_texture_listener.notify = zna_system_handle_new_gl_texture;
  wl_signal_add(
      &self->gles->events.new_gl_texture, &self->new_gl_texture_listener);

  self->current_session_disconnected_listener.notify =
      zna_system_handle_current_session_disconnected;
  wl_list_init(&self->current_session_disconnected_listener.link);

  self->current_session_frame_listener.notify =
      zna_system_handle_current_session_frame;
  wl_list_init(&self->current_session_frame_listener.link);

  self->shader_inventory = zna_shader_inventory_create(self);

  return self;

err_free:
  free(self);

err:
  return NULL;
}

void
zna_system_destroy(struct zna_system *self)
{
  if (self->current_session) znr_session_destroy(self->current_session);
  if (self->dispatcher) znr_dispatcher_destroy(self->dispatcher);
  if (self->high_priority_dispatcher)
    znr_dispatcher_destroy(self->high_priority_dispatcher);

  zna_shader_inventory_destroy(self->shader_inventory);

  wl_event_source_remove(self->arrival_timer);
  wl_list_remove(&self->events.current_session_created.listener_list);
  wl_list_remove(&self->events.current_session_destroyed.listener_list);
  wl_list_remove(&self->events.current_session_frame.listener_list);
  wl_list_remove(&self->new_rendering_unit_listener.link);
  wl_list_remove(&self->new_gl_buffer_listener.link);
  wl_list_remove(&self->new_gl_base_technique_listener.link);
  wl_list_remove(&self->new_gl_vertex_array_listener.link);
  wl_list_remove(&self->new_gl_sampler_listener.link);
  wl_list_remove(&self->new_gl_shader_listener.link);
  wl_list_remove(&self->new_gl_program_listener.link);
  wl_list_remove(&self->new_gl_texture_listener.link);
  wl_list_remove(&self->current_session_disconnected_listener.link);
  wl_list_remove(&self->current_session_frame_listener.link);
  zwnr_gles_v32_destroy(self->gles);
  free(self);
}
