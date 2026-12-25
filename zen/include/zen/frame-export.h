#pragma once

struct zn_server;
struct zn_view;

/**
 * Hands the picture of a window to another program as it changes, to share it
 * in a call or to record it. Like "capture", it is only the window itself,
 * without its shadow, its menus, or anything in front of it. For a remote
 * desktop there is "window ID menus": with its open menus, which open inside
 * the window as long as that goes on.
 *
 * A program connects to $XDG_RUNTIME_DIR/zen-frames (SOCK_SEQPACKET: whole
 * messages) and sends "window ID", as in zen-windows.json. It gets a message:
 *   {"width":640,"height":400,"changed":true,"pointer":[120,40]}
 * and with it, the first time and whenever the size is another one, a file
 * descriptor to map: height rows of width pixels, 4 bytes each (R, G, B and A,
 * premultiplied). "changed": these pixels are new since the last message.
 * "pointer": where the user points on the window, in the same pixels, or null.
 *
 * When it is done with the picture it sends "next". Only then, and when
 * something has changed, and at most 30 times a second, comes the next
 * message: the picture stays as it is while it is being read. Nothing comes
 * while the screen is locked. {"closed":true} is the last: the window is gone.
 */
void zn_frame_export_init(struct zn_server *server);

/** The shell's part (zns): the window with that ID; nullable. */
struct zn_view *zn_frame_export_find_view(unsigned long id);
