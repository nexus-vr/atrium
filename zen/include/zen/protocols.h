#pragma once

struct zn_server;

/**
 * Wayland protocols added to Zen, one file for each field of work
 * (zen/protocols/). They are called while the server is created: its display,
 * renderer, scene, shell, input manager and seat are there, the controllers
 * (xr_input) and Xwayland not yet.
 */
void zn_protocols_init_picture(struct zn_server *server);

void zn_protocols_init_windows(struct zn_server *server);

void zn_protocols_init_input(struct zn_server *server);

/** Commits wait until the graphics card has drawn their picture. */
void zn_commit_gate_init(struct wl_display *display);
