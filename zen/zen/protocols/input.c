#include <zen-common.h>

#include "zen/input/cursor-shape.h"
#include "zen/input/gestures.h"
#include "zen/input/input-manager.h"
#include "zen/input/pointer-warp.h"
#include "zen/input/screen-reader.h"
#include "zen/input/shortcuts-inhibit.h"
#include "zen/input/tablet.h"
#include "zen/input/text-input.h"
#include "zen/protocols.h"
#include "zen/server.h"

/** Keyboard, text entry and pointer. */
void
zn_protocols_init_input(struct zn_server *server)
{
  server->input_manager->text_input_relay =
      zn_text_input_relay_create(server->display);
  zn_cursor_shape_manager_create(server->display);
  zn_pointer_warp_create_global(server->display);
  zn_gestures_create_global(server->display);
  zn_tablet_create_global(server->display);
  zn_shortcuts_inhibit_init(server->display);
  zn_screen_reader_init(server->display);
}
