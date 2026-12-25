#include "picture.h"

#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_foreign_registry.h>
#include <wlr/types/wlr_xdg_foreign_v1.h>
#include <wlr/types/wlr_xdg_foreign_v2.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <zen-common.h>

#include "zen/frame-export.h"
#include "zen/protocols.h"
#include "zen/server.h"

/** The picture: scaling, timing, sharing; and what apps say of windows. */
void
zn_protocols_init_picture(struct zn_server *server)
{
  struct wl_display *display = server->display;
  // apps lay out more surfaces when they see it: zen/compose.c draws them
  wlr_viewporter_create(display);
  zn_presentation_init(display);
  wlr_xdg_output_manager_v1_create(display, server->output_layout);
  zn_single_pixel_init(display);
  zn_commit_gate_init(display);
  zn_fractional_scale_init(display);

  // a file dialog of the portal belongs to the window of another program
  struct wlr_xdg_foreign_registry *registry =
      wlr_xdg_foreign_registry_create(display);
  wlr_xdg_foreign_v1_create(display, registry);
  wlr_xdg_foreign_v2_create(display, registry);
  zn_toplevel_tag_init(display);
  zn_toplevel_drag_init(display);
  zn_gtk_shell_init(display);
  zn_bell_init(display);
  zn_idle_notify_init(display);
  zn_fixes_init(display);

  zn_frame_export_init(server);
}
