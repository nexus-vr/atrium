zen_shell_inc = include_directories('include')

_zen_shell_srcs = [
  'src/alive.c',
  'src/arrows.c',
  'src/app-info.c',
  'src/board.c',
  'src/bounded.c',
  'src/bounded-nameplate.c',
  'src/desktop.c',
  'src/dialogs.c',
  'src/expansive.c',
  'src/focus.c',
  'src/frame.c',
  'src/home.c',
  'src/node.c',
  'src/overview.c',
  'src/lock.c',
  'src/panels.c',
  'src/places.c',
  'src/placing.c',
  'src/pointer.c',
  'src/resize.c',
  'src/seat-capsule.c',
  'src/settings.c',
  'src/shell.c',
  'src/shortcuts.c',
  'src/snap-ghost.c',
  'src/strip.c',
  'src/switcher.c',
  'src/tiling.c',
  'src/verbs.c',
  'src/verbs-input.c',
  'src/verbs-picture.c',
  'src/verbs-remote.c',
  'src/verbs-windows.c',
  'src/view.c',
  'src/window-list.c',

  'src/ray-grab/bar-move.c',
  'src/ray-grab/board-move.c',
  'src/ray-grab/default.c',
  'src/ray-grab/down.c',
  'src/ray-grab/move.c',
  'src/ray-grab/picture.c',
  'src/ray-grab/view-move.c',
  'src/ray-grab/view-resize.c',
]

_zen_shell_deps = [
  zen_dep,
]

_zen_shell_lib = static_library(
  'zen-shell',
  _zen_shell_srcs,
  include_directories: [zen_inc, zen_shell_inc],
  dependencies: _zen_shell_deps,
  install: false,
)

zen_shell_dep = declare_dependency(
  link_with: _zen_shell_lib,
)
