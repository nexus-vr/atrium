#include "zen/input/compose.h"

#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_text_input_v3.h>

#include "zen-common.h"

#define COMPOSE_SIGN "·"
#define HELD_KEYS (sizeof((struct zn_compose *)0)->held / sizeof(uint32_t))

/** The sequences of the user's language and ~/.XCompose. */
static struct xkb_compose_table *
zn_compose_get_table(void)
{
  static struct xkb_compose_table *table = NULL;
  static bool tried = false;
  if (tried) return table;
  tried = true;

  const char *locale = getenv("LC_ALL");
  if (!locale || !*locale) locale = getenv("LC_CTYPE");
  if (!locale || !*locale) locale = getenv("LANG");
  if (!locale || !*locale) locale = "C";
  struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (context == NULL) return NULL;
  table = xkb_compose_table_new_from_locale(
      context, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
  if (table == NULL)
    zn_warn("No compose sequences for the language %s", locale);
  xkb_context_unref(context);
  return table;
}

/** Adds what a key of the sequence looks like: an accent, alone. */
static void
zn_compose_show(struct zn_compose *self, xkb_keysym_t keysym)
{
  char sign[16] = COMPOSE_SIGN;
  struct xkb_compose_state *alone = NULL;
  if (keysym != XKB_KEY_Multi_key &&
      xkb_keysym_to_utf8(keysym, sign, sizeof sign) <= 0)
    alone = xkb_compose_state_new(
        zn_compose_get_table(), XKB_COMPOSE_STATE_NO_FLAGS);
  if (alone) {
    xkb_compose_state_feed(alone, keysym);
    xkb_compose_state_feed(alone, XKB_KEY_space);
    if (xkb_compose_state_get_utf8(alone, sign, sizeof sign) <= 0)
      strcpy(sign, COMPOSE_SIGN);
    xkb_compose_state_unref(alone);
  }
  strncat(self->shown, sign, sizeof self->shown - strlen(self->shown) - 1);
}

/** Ends it, and types this instead of what was shown. */
static void
zn_compose_type(struct zn_compose *self, struct wlr_text_input_v3 *text_input,
    const char *text)
{
  zn_compose_reset(self);
  wlr_text_input_v3_send_preedit_string(text_input, "", 0, 0);
  if (text[0]) wlr_text_input_v3_send_commit_string(text_input, text);
  wlr_text_input_v3_send_done(text_input);
}

/** @return true if the sequence takes the key */
static bool
zn_compose_feed(struct zn_compose *self, struct wlr_text_input_v3 *text_input,
    xkb_keysym_t keysym)
{
  bool composing = self->shown[0] != '\0';
  if (!composing) {
    bool dead_key = keysym >= XKB_KEY_dead_grave && keysym <= 0xfe93;
    if (!dead_key && keysym != XKB_KEY_Multi_key) return false;
    if (self->state == NULL && zn_compose_get_table())
      self->state = xkb_compose_state_new(
          zn_compose_get_table(), XKB_COMPOSE_STATE_NO_FLAGS);
    if (self->state == NULL) return false;
    self->dead_key = dead_key;
  } else if (keysym == XKB_KEY_BackSpace || keysym == XKB_KEY_Escape) {
    zn_compose_type(self, text_input, "");
    return true;
  }

  char text[64] = "";
  if (xkb_compose_state_feed(self->state, keysym) !=
      XKB_COMPOSE_FEED_ACCEPTED)
    return false;  // Shift, on the way to the next key
  switch (xkb_compose_state_get_status(self->state)) {
    case XKB_COMPOSE_COMPOSING:
      zn_compose_show(self, keysym);
      wlr_text_input_v3_send_preedit_string(text_input, self->shown,
          strlen(self->shown), strlen(self->shown));
      wlr_text_input_v3_send_done(text_input);
      return true;
    case XKB_COMPOSE_COMPOSED:
      xkb_compose_state_get_utf8(self->state, text, sizeof text);
      zn_compose_type(self, text_input, text);
      return true;
    default:  // no such pair: the accent, then the letter
      if (!composing) return false;
      strcpy(text, self->dead_key ? self->shown : "");
      zn_compose_type(self, text_input, text);
      return !self->dead_key;
  }
}

bool
zn_compose_notify_key(struct zn_compose *self,
    struct wlr_text_input_v3 *text_input, struct xkb_state *xkb_state,
    uint32_t key, bool pressed)
{
  if (!pressed) {
    for (size_t i = 0; i < HELD_KEYS; i++) {
      if (self->held[i] != key) continue;
      self->held[i] = 0;
      return true;
    }
    return false;
  }
  if (text_input == NULL || xkb_state == NULL ||
      xkb_state_mod_names_are_active(xkb_state, XKB_STATE_MODS_EFFECTIVE,
          XKB_STATE_MATCH_ANY, XKB_MOD_NAME_CTRL, XKB_MOD_NAME_ALT,
          XKB_MOD_NAME_LOGO, NULL) > 0 ||
      !zn_compose_feed(
          self, text_input, xkb_state_key_get_one_sym(xkb_state, key + 8)))
    return false;
  for (size_t i = 0; i < HELD_KEYS; i++) {
    if (self->held[i]) continue;
    self->held[i] = key;
    break;
  }
  return true;
}

void
zn_compose_reset(struct zn_compose *self)
{
  self->shown[0] = '\0';
  if (self->state) xkb_compose_state_reset(self->state);
}

void
zn_compose_finish(struct zn_compose *self)
{
  xkb_compose_state_unref(self->state);
}
