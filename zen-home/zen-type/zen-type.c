/*
 * zen-type: types into the focused window through the Wayland virtual
 * keyboard protocol (voice typing, the on-screen keyboard, agents).
 *
 *   zen-type "some text"     type the argument
 *   echo text | zen-type     type stdin
 *   zen-type --key BackSpace --key Return   press named keys
 *   zen-type --combo ctrl+s --combo alt+F4  press shortcuts (ctrl, shift,
 *                                           alt, super + a key or key name)
 *   zen-type --serve         stay, and do what stdin says (see do_line)
 *
 * It types as a real keyboard with the user's layouts would: each character
 * on its own key, with Shift or AltGr held where it needs them. X11 apps,
 * games and remote desktops, which go by the key, then understand it too.
 * Characters the layout doesn't have (emoji, accents) get one of the few keys
 * it leaves free.
 *
 * What it types is never written anywhere.
 */
#define _GNU_SOURCE

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"

#define SHIFT 1
#define LOCK 2
#define CTRL 4
#define ALT 8
#define SUPER 64

#define LEVELS 8            // of one key: Shift, AltGr and the fifth level
#define SPARE_CODES 2       // keys most layouts leave free, for what they lack
#define SETTLE_USEC 20000   // an app takes its keys before the keymap changes

/* The keys that carry characters: apps like Chrome go by the key's code too,
 * and a '/' sent on the Escape key's code was dropped. */
static const uint32_t typing_codes[] = {
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
    KEY_MINUS, KEY_EQUAL, KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U,
    KEY_I, KEY_O, KEY_P, KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_A, KEY_S, KEY_D,
    KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L, KEY_SEMICOLON, KEY_APOSTROPHE,
    KEY_GRAVE, KEY_BACKSLASH, KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M,
    KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_102ND, KEY_RO, KEY_YEN};
#define TYPING_CODES (sizeof typing_codes / sizeof typing_codes[0])

static struct wl_display *display;
static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *manager;
static struct zwp_virtual_keyboard_v1 *keyboard;

static struct xkb_context *context;
static bool serving;                // the on-screen keyboard (--serve)
static struct xkb_keymap *layouts;  // the user's
static struct xkb_keymap *keymap;   // the same with the extra characters
static uint32_t group;              // which of the layouts is in use
static uint32_t spare_codes[SPARE_CODES];
static size_t spare_count;
static xkb_keysym_t extras[SPARE_CODES * LEVELS];  // 0: free
static size_t next_extra;

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name,
    const char *interface, uint32_t version)
{
  (void)data;
  (void)version;
  if (strcmp(interface, wl_seat_interface.name) == 0 && seat == NULL) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
  } else if (strcmp(interface,
                 zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
    manager = wl_registry_bind(
        registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
  }
}

static void
registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
  (void)data;
  (void)registry;
  (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static uint32_t
now_msec(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/** Decodes one UTF-8 character; returns its length, 0 at the end. */
static size_t
utf8_next(const char *s, uint32_t *codepoint)
{
  const unsigned char *u = (const unsigned char *)s;
  if (u[0] == 0) return 0;
  if (u[0] < 0x80) {
    *codepoint = u[0];
    return 1;
  }
  if ((u[0] & 0xe0) == 0xc0 && u[1]) {
    *codepoint = ((u[0] & 0x1f) << 6) | (u[1] & 0x3f);
    return 2;
  }
  if ((u[0] & 0xf0) == 0xe0 && u[1] && u[2]) {
    *codepoint = ((u[0] & 0x0f) << 12) | ((u[1] & 0x3f) << 6) | (u[2] & 0x3f);
    return 3;
  }
  if ((u[0] & 0xf8) == 0xf0 && u[1] && u[2] && u[3]) {
    *codepoint = ((u[0] & 0x07) << 18) | ((u[1] & 0x3f) << 12) |
                 ((u[2] & 0x3f) << 6) | (u[3] & 0x3f);
    return 4;
  }
  *codepoint = 0xfffd;
  return 1;
}

/** Whether the key gives this keysym at this level, and the modifiers for it. */
static bool
gives(uint32_t code, xkb_level_index_t level, xkb_keysym_t keysym,
    uint32_t *mods)
{
  xkb_layout_index_t count = xkb_keymap_num_layouts_for_key(keymap, code + 8);
  const xkb_keysym_t *syms;
  if (count == 0 ||
      xkb_keymap_key_get_syms_by_level(
          keymap, code + 8, group % count, level, &syms) != 1 ||
      syms[0] != keysym)
    return false;
  xkb_mod_mask_t masks[16];
  size_t n = xkb_keymap_key_get_mods_for_level(
      keymap, code + 8, group % count, level, masks, 16);
  for (size_t i = 0; i < n; i++) {
    if (masks[i] & LOCK) continue;
    *mods = masks[i];
    return true;
  }
  return false;
}

/** The key for it in the layout in use, or 0. A character is looked for on
 * the keys that carry characters, not on the keypad. */
static uint32_t
find_key(xkb_keysym_t keysym, uint32_t *mods)
{
  uint32_t last = xkb_keymap_max_keycode(keymap) - 8;
  bool named = xkb_keysym_to_utf32(keysym) <= ' ';
  for (xkb_level_index_t level = 0; level < LEVELS; level++) {
    for (uint32_t i = 0; i < (named ? last : TYPING_CODES); i++) {
      uint32_t code = named ? i + 1 : typing_codes[i];
      if (gives(code, level, keysym, mods)) return code;
    }
  }
  return 0;
}

/** Tells the desktop the user's layouts with the extra characters added. */
static bool
send_keymap(void)
{
  char *text = xkb_keymap_get_as_string(layouts, XKB_KEYMAP_FORMAT_TEXT_V1);
  // the symbols come last: cut "};" of theirs and of the whole keymap
  for (int i = 0; text && i < 2; i++) {
    char *end = strrchr(text, '}');
    if (end) *end = '\0';
  }
  // a keymap only has the kinds of key it uses: ours goes in front of them
  char *types = text ? strstr(text, "xkb_types") : NULL;
  types = types ? strchr(types, '{') : NULL;
  if (types == NULL) {
    free(text);
    return false;
  }
  char *full = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&full, &size);
  fprintf(f, "%.*s%s%s", (int)(types + 1 - text), text,
      "virtual_modifiers LevelThree, LevelFive;\n"
      "type \"ZEN_TYPE\" { modifiers = Shift+LevelThree+LevelFive;\n"
      "map[Shift] = 2; map[LevelThree] = 3; map[Shift+LevelThree] = 4;\n"
      "map[LevelFive] = 5; map[Shift+LevelFive] = 6;\n"
      "map[LevelThree+LevelFive] = 7; map[Shift+LevelThree+LevelFive] = 8; };",
      types + 1);
  free(text);
  for (size_t i = 0; i < spare_count; i++) {
    fprintf(f, "replace key <%s> { type = \"ZEN_TYPE\", [",
        xkb_keymap_key_get_name(layouts, spare_codes[i] + 8));
    for (size_t level = 0; level < LEVELS; level++)
      fprintf(f, "%s 0x%x", level ? "," : "", extras[i * LEVELS + level]);
    fputs(" ] };\n", f);
  }
  // Zen keeps this from an input method: only the on-screen keyboard's keys
  // are for one to work on
  if (!serving) fputs("name[Group1] = \"ready text\";\n", f);
  fputs("};\n};\n", f);
  fclose(f);

  struct xkb_keymap *compiled = xkb_keymap_new_from_string(
      context, full, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
  int fd = compiled ? memfd_create("zen-type-keymap", MFD_CLOEXEC) : -1;
  bool ok = fd >= 0 && write(fd, full, size + 1) == (ssize_t)(size + 1);
  if (ok) {
    zwp_virtual_keyboard_v1_keymap(
        keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size + 1);
    // the window gets it at once, not only with the next key
    zwp_virtual_keyboard_v1_modifiers(keyboard, 0, 0, 0, group);
    xkb_keymap_unref(keymap);
    keymap = xkb_keymap_ref(compiled);
  } else {
    fprintf(stderr, "zen-type: failed to create the keymap\n");
  }
  if (fd >= 0) close(fd);
  xkb_keymap_unref(compiled);
  free(full);
  return ok;
}

/** The user's layouts, if they are new: "xkb" in zen-layouts.json, which
 * shell/parts/input.py writes ("us,de|,nodeadkeys|1": the layouts, their
 * variants and the one in use). */
static void
update_layouts(void)
{
  static struct timespec seen = {.tv_sec = -1};
  char path[512], text[4096] = "";
  struct stat status = {0};
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  snprintf(path, sizeof path, "%s/zen-layouts.json", runtime ? runtime : "");
  stat(path, &status);
  if (memcmp(&seen, &status.st_mtim, sizeof seen) == 0) return;
  seen = status.st_mtim;

  FILE *f = fopen(path, "r");
  if (f) {
    text[fread(text, 1, sizeof text - 1, f)] = '\0';
    fclose(f);
  }
  char *line = strstr(text, "\"xkb\": \"");
  char fallback[] = "us||0";
  if (line == NULL) {
    line = fallback;
  } else {
    line += strlen("\"xkb\": \"");
    line[strcspn(line, "\"")] = '\0';
  }

  char *names = strsep(&line, "|"), *variants = strsep(&line, "|");
  struct xkb_rule_names rules = {.layout = names, .variant = variants};
  struct xkb_keymap *compiled =
      xkb_keymap_new_from_names(context, &rules, XKB_KEYMAP_COMPILE_NO_FLAGS);
  group = line ? strtoul(line, NULL, 10) : 0;
  if (compiled == NULL) {
    fprintf(stderr, "zen-type: no such keyboard layouts: %s\n", names);
    compiled =
        xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    group = 0;
  }
  xkb_keymap_unref(layouts);
  layouts = compiled;

  memset(extras, 0, sizeof extras);
  next_extra = spare_count = 0;
  for (size_t i = TYPING_CODES; i-- > 0 && spare_count < SPARE_CODES;) {
    if (xkb_keymap_num_layouts_for_key(layouts, typing_codes[i] + 8) == 0)
      spare_codes[spare_count++] = typing_codes[i];
  }
  if (spare_count == 0) spare_codes[spare_count++] = KEY_102ND;
  send_keymap();
}

/** The key for it; a character or key the layout lacks takes the place of the one
 * that got its place first. */
static uint32_t
key_for(xkb_keysym_t keysym, uint32_t *mods)
{
  uint32_t code = find_key(keysym, mods);
  uint32_t character = xkb_keysym_to_utf32(keysym);  // 0: a key like Hibernate
  if (code || (character > 0 && character <= ' ')) return code;
  wl_display_roundtrip(display);
  usleep(SETTLE_USEC);
  extras[next_extra] = keysym;
  next_extra = (next_extra + 1) % (spare_count * LEVELS);
  return send_keymap() ? find_key(keysym, mods) : 0;
}

/** Modifiers go down and up with their own keys, as on a real keyboard. */
static void
hold(uint32_t mods, bool down)
{
  static const struct {
    uint32_t mod, code;
  } keys[] = {{SHIFT, KEY_LEFTSHIFT}, {CTRL, KEY_LEFTCTRL}, {ALT, KEY_LEFTALT},
      {SUPER, KEY_LEFTMETA}};
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    if (mods & keys[i].mod)
      zwp_virtual_keyboard_v1_key(keyboard, now_msec(), keys[i].code, down);
  }
  zwp_virtual_keyboard_v1_modifiers(keyboard, down ? mods : 0, 0, 0, group);
}

/** A key goes down, up, or both. */
static void
press(uint32_t code, uint32_t mods, bool down, bool up)
{
  static size_t count = 0;
  if (down) {
    if (mods) hold(mods, true);
    zwp_virtual_keyboard_v1_key(keyboard, now_msec(), code, 1);
  }
  if (up) {
    zwp_virtual_keyboard_v1_key(keyboard, now_msec(), code, 0);
    if (mods) hold(mods, false);
  }
  if (++count % 16 == 0) {  // some apps drop keys that arrive in a burst
    wl_display_roundtrip(display);
    usleep(2000);
  }
}

static xkb_keysym_t
keysym_for(uint32_t codepoint)
{
  return codepoint == '\n'   ? XKB_KEY_Return
         : codepoint == '\t' ? XKB_KEY_Tab
         : codepoint == '\b' ? XKB_KEY_BackSpace
                             : xkb_utf32_to_keysym(codepoint);
}

static void
type_text(const char *text)
{
  uint32_t codepoint, mods;
  for (size_t n; (n = utf8_next(text, &codepoint)) > 0; text += n) {
    uint32_t code = key_for(keysym_for(codepoint), &mods);
    if (code) press(code, mods, true, true);
  }
}

/** "ctrl+shift+t", or a key name; false if there is no such key. */
static bool
type_combo(char *combo, bool down, bool up)
{
  uint32_t mods = 0, needed = 0, codepoint;
  xkb_keysym_t keysym = XKB_KEY_NoSymbol;
  char *save = NULL;
  for (char *part = strtok_r(combo, "+", &save); part;
       part = strtok_r(NULL, "+", &save)) {
    if (!strcasecmp(part, "ctrl") || !strcasecmp(part, "control")) {
      mods |= CTRL;
    } else if (!strcasecmp(part, "shift")) {
      mods |= SHIFT;
    } else if (!strcasecmp(part, "alt")) {
      mods |= ALT;
    } else if (!strcasecmp(part, "super") || !strcasecmp(part, "meta") ||
               !strcasecmp(part, "win") || !strcasecmp(part, "logo")) {
      mods |= SUPER;
    } else if (utf8_next(part, &codepoint) == strlen(part)) {
      // one character: lower case, the way keyboards send it
      if (codepoint >= 'A' && codepoint <= 'Z') codepoint += 32;
      keysym = keysym_for(codepoint);
    } else {
      // (XF86ScreenSaver and XF86Screensaver are two keys)
      keysym = xkb_keysym_from_name(part, XKB_KEYSYM_NO_FLAGS);
      if (keysym == XKB_KEY_NoSymbol)
        keysym = xkb_keysym_from_name(part, XKB_KEYSYM_CASE_INSENSITIVE);
    }
  }
  if (keysym == XKB_KEY_NoSymbol) return false;
  // a shortcut in a layout without Latin letters is on the key they have in
  // another of the user's
  uint32_t used = group, count = xkb_keymap_num_layouts(keymap);
  uint32_t code = find_key(keysym, &needed);
  for (group = 0; code == 0 && group < count; group++)
    code = find_key(keysym, &needed);
  group = used;
  if (code == 0) code = key_for(keysym, &needed);
  if (code) press(code, mods | needed, down, up);
  return code != 0;
}

/**
 * One line from the on-screen keyboard:
 *
 *   text hello                    types it
 *   press ctrl+c                  a key or key name, with modifiers
 *   down BackSpace, up BackSpace  held in between: the app repeats it
 */
static void
do_line(char *line)
{
  char *word = strsep(&line, " ");
  if (line == NULL) return;
  update_layouts();
  if (strcmp(word, "text") == 0)
    type_text(line);
  else
    type_combo(line, strcmp(word, "up") != 0, strcmp(word, "down") != 0);
}

/** Stays until stdin closes. */
static void
serve(void)
{
  char line[4096];
  size_t length = 0;
  struct pollfd fds[2] = {{.fd = STDIN_FILENO, .events = POLLIN},
      {.fd = wl_display_get_fd(display), .events = POLLIN}};
  while (wl_display_flush(display) >= 0 && poll(fds, 2, -1) > 0) {
    if (fds[1].revents && wl_display_dispatch(display) < 0) return;
    if (!fds[0].revents) continue;
    ssize_t n = read(STDIN_FILENO, line + length, sizeof line - length);
    if (n <= 0) return;
    length += n;
    for (char *end; (end = memchr(line, '\n', length));) {
      *end++ = '\0';
      do_line(line);
      length -= end - line;
      memmove(line, end, length);
    }
    if (length == sizeof line) length = 0;
  }
}

static char *
read_stdin(void)
{
  char *text = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&text, &size);
  for (int c; (c = getchar()) != EOF;) fputc(c, f);
  fclose(f);
  return text;
}

int
main(int argc, char *argv[])
{
  display = wl_display_connect(NULL);
  if (display == NULL) {
    fprintf(stderr, "zen-type: cannot connect to the Wayland display\n");
    return 1;
  }
  wl_registry_add_listener(
      wl_display_get_registry(display), &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (seat == NULL || manager == NULL) {
    fprintf(stderr,
        "zen-type: the desktop does not support virtual keyboards\n");
    return 1;
  }
  keyboard =
      zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(manager, seat);
  context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  serving = argc > 1 && strcmp(argv[1], "--serve") == 0;
  update_layouts();

  int status = 0;
  if (argc == 1) {
    char *text = read_stdin();
    type_text(text);
    free(text);
  }
  for (int i = 1; i < argc; i++) {
    bool more = i + 1 < argc;
    if (strcmp(argv[i], "--serve") == 0) {
      serve();
    } else if (more && (strcmp(argv[i], "--key") == 0 ||
                           strcmp(argv[i], "--combo") == 0)) {
      char *combo = strdup(argv[++i]);
      if (!type_combo(combo, true, true)) {
        fprintf(stderr, "zen-type: no key called %s\n", argv[i]);
        status = 1;
      }
      free(combo);
    } else {
      type_text(argv[i]);
    }
  }

  // X11 apps look characters up when they get to them: not before the desktop
  // has gone back to the other keyboard's keymap
  wl_display_roundtrip(display);
  if (extras[0]) usleep(5 * SETTLE_USEC);
  zwp_virtual_keyboard_v1_destroy(keyboard);
  wl_display_roundtrip(display);
  wl_display_disconnect(display);
  return status;
}
