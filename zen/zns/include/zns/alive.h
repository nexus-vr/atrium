#pragma once

struct zn_shell;
struct zns_view;

/**
 * Whether an app still answers. It is asked when the user does something with
 * its window: clicks on it, goes to it, closes it. One that says nothing for
 * check-alive-timeout is "stuck" in zen-windows.json, and the desktop service
 * asks the user (hook "shortcut", "not-responding:ID"): wait, or end it?
 */
void zns_alive_ask(struct zns_view *view);

void zns_alive_fini(struct zn_shell *shell);
