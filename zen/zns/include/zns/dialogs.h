#pragma once

#include <stdbool.h>

struct zn_shell;
struct zns_view;

/**
 * Dialogs ("Save changes?") belong to their window: they float a hand's width
 * in front of it, looking as big as it does, and go wherever it goes: carried,
 * tiled, snapped, shrunk in the overview. One the user carried off keeps its
 * new place beside its window. While a dialog asks something first (a modal
 * one), its window doesn't take the keyboard or clicks.
 */

/** A dialog or one of Atrium's own boxes: floats, never in the grid. */
bool zns_view_is_dialog(struct zns_view *self);

/** The window this one is a dialog of; NULL if none. */
struct zns_view *zns_view_get_parent(struct zns_view *self);

/** ... and the one that isn't a dialog itself. Itself, if it is no dialog. */
struct zns_view *zns_view_get_root(struct zns_view *self);

/** Whether it is a dialog of that window, or a dialog's dialog. */
bool zns_view_is_dialog_of(struct zns_view *self, struct zns_view *window);

/** The modal dialog in front of this window now; NULL if none. */
struct zns_view *zns_dialogs_get_modal(struct zns_view *window);

/** Makes it a dialog of that window, whatever its app says (a portal asks
 * for another app). */
void zns_dialogs_set_window(struct zns_view *self, struct zns_view *window);

/** Puts a dialog in front of its window; false if that isn't in the room. */
bool zns_dialogs_place(struct zns_view *self);

/** All dialogs to where they belong. Called often. */
void zns_dialogs_follow(struct zn_shell *shell);

/** The user put it here. */
void zns_dialogs_handle_moved(struct zns_view *self);

/** That window (or dialog) is going away. */
void zns_dialogs_forget(struct zn_shell *shell, struct zns_view *window);
