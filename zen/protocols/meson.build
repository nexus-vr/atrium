_wayland_protocols_dir = wayland_protocols_dep.get_variable('pkgdatadir')
_zwin_protocols_dir = zwin_protocols_dep.get_variable('pkgdatadir')
_scanner_path = wayland_scanner_dep.get_variable('wayland_scanner')
_wayland_scanner = find_program(_scanner_path)


_protocols = {
  'fractional-scale': join_paths(_wayland_protocols_dir, 'staging/fractional-scale/fractional-scale-v1.xml'),
  'single-pixel-buffer': join_paths(_wayland_protocols_dir, 'staging/single-pixel-buffer/single-pixel-buffer-v1.xml'),
  'presentation-time': join_paths(_wayland_protocols_dir, 'stable/presentation-time/presentation-time.xml'),
  'commit-timing': join_paths(_wayland_protocols_dir, 'staging/commit-timing/commit-timing-v1.xml'),
  'fifo': join_paths(_wayland_protocols_dir, 'staging/fifo/fifo-v1.xml'),
  'ext-idle-notify': join_paths(_wayland_protocols_dir, 'staging/ext-idle-notify/ext-idle-notify-v1.xml'),
  'gtk-shell': join_paths(meson.current_source_dir(), 'gtk-shell.xml'),
  'xdg-system-bell': join_paths(_wayland_protocols_dir, 'staging/xdg-system-bell/xdg-system-bell-v1.xml'),
  'xdg-toplevel-drag': join_paths(_wayland_protocols_dir, 'staging/xdg-toplevel-drag/xdg-toplevel-drag-v1.xml'),
  'xdg-toplevel-tag': join_paths(_wayland_protocols_dir, 'staging/xdg-toplevel-tag/xdg-toplevel-tag-v1.xml'),
  'xdg-shell': join_paths(_wayland_protocols_dir, 'stable/xdg-shell/xdg-shell.xml'),
  'pointer-constraints': join_paths(_wayland_protocols_dir, 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml'),
  'cursor-shape': join_paths(_wayland_protocols_dir, 'staging/cursor-shape/cursor-shape-v1.xml'),
  'text-input': join_paths(_wayland_protocols_dir, 'unstable/text-input/text-input-unstable-v3.xml'),
  'pointer-warp': join_paths(_wayland_protocols_dir, 'staging/pointer-warp/pointer-warp-v1.xml'),
  'tablet': join_paths(_wayland_protocols_dir, 'unstable/tablet/tablet-unstable-v2.xml'),
  'xwayland-keyboard-grab': join_paths(_wayland_protocols_dir, 'unstable/xwayland-keyboard-grab/xwayland-keyboard-grab-unstable-v1.xml'),
  'relative-pointer': join_paths(_wayland_protocols_dir, 'unstable/relative-pointer/relative-pointer-unstable-v1.xml'),
  'xdg-dialog': join_paths(_wayland_protocols_dir, 'staging/xdg-dialog/xdg-dialog-v1.xml'),
  'zwin': join_paths(_zwin_protocols_dir, 'zwin.xml'),
  'zwin-gles-v32': join_paths(_zwin_protocols_dir, 'zwin-gles-v32.xml'),
  'zwin-shell': join_paths(_zwin_protocols_dir, 'zwin-shell.xml'),
}

# protocols[<protocol-name>][<type>]
# <protocol-name> is one of the keys of _protocols, e.g. 'zen-desktop'.
# <type> is one of "private-code", "server-header", "client-header"
protocols = {}

# fill protocols
foreach key, xml : _protocols
  target = {}
  target += {'private-code': custom_target(
    xml.underscorify() + '_c',
    input: xml,
    output: '@BASENAME@-protocol.c',
    command: [_wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
  )}

  target += {'server-header': custom_target(
    xml.underscorify() + '_server_h',
    input: xml,
    output: '@BASENAME@-protocol.h',
    command: [_wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
  )}

  target += {'client-header': custom_target(
    xml.underscorify() + '_client_h',
    input: xml,
    output: '@BASENAME@-client-protocol.h',
    command: [_wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
  )}

  protocols += {key: target}
endforeach

zen_desktop_xml_abs_path = join_paths(meson.current_source_dir(), 'zen-desktop.xml')
