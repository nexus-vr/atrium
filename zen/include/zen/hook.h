#pragma once

/**
 * Hooks let scripts react to desktop actions without rebuilding Zen.
 *
 * zn_hook_run("home-toggle", NULL) runs
 * $XDG_CONFIG_HOME/zen-desktop/hooks/home-toggle (default ~/.config/...) if
 * it exists and is executable, with `argument` as its first argument.
 * Hooks run in the background; Zen never waits for them.
 */
void zn_hook_run(const char *name, const char *argument);
