#include "zen/hook.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zen-common.h>

void
zn_hook_run(const char *name, const char *argument)
{
  char path[PATH_MAX];
  const char *config_home = getenv("XDG_CONFIG_HOME");
  const char *home = getenv("HOME");

  if (config_home && config_home[0] != '\0') {
    snprintf(path, sizeof path, "%s/zen-desktop/hooks/%s", config_home, name);
  } else if (home) {
    snprintf(path, sizeof path, "%s/.config/zen-desktop/hooks/%s", home, name);
  } else {
    return;
  }

  if (access(path, X_OK) != 0) {
    zn_debug("No hook for %s (%s)", name, path);
    return;
  }

  zn_info("Running hook %s", name);

  // Double fork so the hook is reparented and never left as a zombie.
  pid_t pid = fork();
  if (pid < 0) {
    zn_error("Failed to fork for hook %s: %s", name, strerror(errno));
    return;
  }

  if (pid == 0) {
    setsid();
    if (fork() == 0) {
      execl(path, path, argument, (char *)NULL);
      _exit(EXIT_FAILURE);
    }
    _exit(EXIT_SUCCESS);
  }

  int status;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
}
