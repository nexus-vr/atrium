#include "zns/verbs.h"

#include <string.h>

#include "zen-common.h"
#include "zen/server.h"
#include "zen/test-input.h"
#include "zns/shell.h"

/** xr ...: made-up controllers, only in tests */
static void
zns_verbs_xr(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zn_server *server = zn_server_get_singleton();
  if (server->test_input) zn_test_input_run(server->test_input, arguments);
}

static const struct zns_verb zns_verbs_test[] = {
    {"xr", zns_verbs_xr, true},
    {0},
};

static const struct zns_verb *const tables[] = {
    zns_verbs_picture, zns_verbs_windows, zns_verbs_input,
    zns_verbs_remote, zns_verbs_test};

bool
zns_verbs_run(struct zn_shell *shell, const char *line, bool locked)
{
  if (zns_settings_run(shell, line)) return true;
  size_t length = strcspn(line, " \n");
  for (size_t i = 0; i < sizeof tables / sizeof tables[0]; i++) {
    for (const struct zns_verb *verb = tables[i]; verb->word; verb++) {
      if (strncmp(verb->word, line, length) != 0 || verb->word[length] != '\0')
        continue;
      if (locked && !verb->while_locked) return false;
      line += length;
      verb->run(shell, line + strspn(line, " "));
      return true;
    }
  }
  return false;
}
