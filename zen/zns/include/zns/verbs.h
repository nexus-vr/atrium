#pragma once

#include <stdbool.h>

struct zn_shell;

/**
 * Control words (see zns/window-list.h) that live in tables of their own, so
 * a new word needs no change in window-list.c.
 */
struct zns_verb {
  const char *word;
  // gets the rest of the line, "" if nothing follows the word
  void (*run)(struct zn_shell *shell, const char *arguments);
  bool while_locked;  // also behind the lock screen
};

// each ends with an entry without a word
extern const struct zns_verb zns_verbs_picture[];  // verbs-picture.c
extern const struct zns_verb zns_verbs_windows[];  // verbs-windows.c
extern const struct zns_verb zns_verbs_input[];    // verbs-input.c
extern const struct zns_verb zns_verbs_remote[];   // verbs-remote.c

/**
 * Runs `line` if a table has its first word, or it is the name of a setting
 * (zns/settings.h; those also behind the lock screen). They are looked up before the
 * words window-list.c knows itself (but for ray, screen-lock and idle-...),
 * so a table can also take one over.
 *
 * @param locked only words allowed behind the lock screen
 * @return false if the word isn't in a table
 */
bool zns_verbs_run(struct zn_shell *shell, const char *line, bool locked);
