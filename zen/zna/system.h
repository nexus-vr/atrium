#pragma once

#include <cglm/types.h>
#include <zwnr/gles-v32.h>

#include "zen/appearance/look.h"
#include "zen/appearance/system.h"
#include "zen/renderer/dispatcher.h"

struct wlr_surface;
struct zna_shader_inventory;

/** What shaders/view.frag does with it is sent by zna/base-unit.c */
struct zna_look {
  float kelvin;  // 0: no night light
  enum zna_look_filter filter;
  mat4 colours;  // night light and grey; all 0: colours stay as they are

  float factor;  // how much larger the lens shows things, 0: no lens
  struct wlr_surface *lens_surface;  // it is in this window or popup, or NULL.
                                     // Only to compare: may be gone
  vec4 lens;  // where: x, y, radius in surface pixels, factor
};

struct zna_system {
  struct wl_display *display;
  struct zwnr_gles_v32 *gles;  // nonnull, owning

  struct zna_shader_inventory *shader_inventory;  // nonnull, owning
  struct znr_session *current_session;            // nullable, owning

  /**
   * Following two dispatcher is not null when current_session exists, null
   * otherwise.
   */
  struct znr_dispatcher *dispatcher;
  struct znr_dispatcher *high_priority_dispatcher;

  // Large pictures on their way to the headset
  int64_t busy_since_msec;  // 0: none are
  int64_t earliest_msec;    // the last one can't be there before
  bool under_way;           // it was seen to be so
  struct wl_event_source *arrival_timer;
  int64_t all_arrived_msec;  // when none was, lately
  int64_t busy_msec;         // for how long any were, all in all
  int64_t sent_bytes;        // all in all

  struct zna_look look;

  struct {
    // When the current session switches to a new one, current_session_destroyed
    // is called first, then current_session_created. That is, the following two
    // signals are always alternately emitted.
    struct wl_signal current_session_created;    // (NULL)
    struct wl_signal current_session_destroyed;  // (NULL)

    struct wl_signal current_session_frame;  // (NULL)

    struct wl_signal look_changed;  // (vec4 lens, or NULL: the colours)
  } events;

  struct wl_listener new_rendering_unit_listener;
  struct wl_listener new_gl_buffer_listener;
  struct wl_listener new_gl_base_technique_listener;
  struct wl_listener new_gl_vertex_array_listener;
  struct wl_listener new_gl_sampler_listener;
  struct wl_listener new_gl_shader_listener;
  struct wl_listener new_gl_program_listener;
  struct wl_listener new_gl_texture_listener;
  struct wl_listener current_session_disconnected_listener;
  struct wl_listener current_session_frame_listener;
};

/** The ray may have moved: so does the lens. */
void zna_look_move_lens(struct zna_system *self);

/** A large picture was sent to the headset. */
void zna_system_note_sent(struct zna_system *self, size_t bytes, int64_t msec);

/** For how long large pictures were on their way, all in all. */
int64_t zna_system_get_busy_msec(struct zna_system *self);

/** Whether what was sent to the headset at that time is there. */
bool zna_system_has_arrived(struct zna_system *self, int64_t sent_msec);
