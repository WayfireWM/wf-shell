widget_sources = [
  'widgets/battery.cpp',
  'widgets/menu/menu.cpp',
  'widgets/menu/layout.cpp',
  'widgets/menu/logout.cpp',
  'widgets/menu/category.cpp',
  'widgets/menu/categorybutton.cpp',
  'widgets/menu/item.cpp',
  'widgets/clock.cpp',
  'widgets/command-output.cpp',
  'widgets/language.cpp',
  'widgets/launchers.cpp',
  'widgets/network.cpp',
  'widgets/spacing.cpp',
  'widgets/separator.cpp',
  'widgets/window-list/window-list.cpp',
  'widgets/window-list/toplevel.cpp',
  'widgets/window-list/layout.cpp',
  'widgets/notifications/daemon.cpp',
  'widgets/notifications/single-notification.cpp',
  'widgets/notifications/notification-info.cpp',
  'widgets/notifications/notification-center.cpp',
  'widgets/tray/watcher.cpp',
  'widgets/tray/tray.cpp',
  'widgets/tray/item.cpp',
  'widgets/tray/host.cpp',
  'widgets/workspace-switcher.cpp',
  'widgets/brightness/brightness.cpp',
  'widgets/brightness/sysfs.cpp',
]

deps = [
  gtkmm,
  gtklayershell,
  wayland_client,
  libutil,
  wf_protos,
  wfconfig,
  xkbregistry,
  json,
]

if vala_panel_appmenu_glib.found()
  widget_sources +=   'widgets/appmenu/appmenu.cpp'
  deps += vala_panel_appmenu_glib
else
  widget_sources +=   'widgets/tray/dbusmenu.cpp'
  deps += dbusmenu_gtk
  message(
    'vala-panel-appmenu-glib not found, there would not be global menu',
  )
endif

if ddcutil.found()
  widget_sources += 'widgets/brightness/ddcutil.cpp'
  deps += ddcutil
else
  message(
    'Libddcutil not found, brightness widget will not support external monitors.',
  )
endif

if libpulse.found()
  widget_sources += 'widgets/volume.cpp'
  deps += [libpulse, libgvc]
else
  message('Pulseaudio not found, volume widget will not be available.')
endif

if wireplumber.found()
  widget_sources += [
    'widgets/mixer/mixer.cpp',
    'widgets/mixer/mixer-control.cpp',
    'widgets/mixer/wp-common.cpp',
  ]
  deps += [pipewire, wireplumber]
else
  message('Pipewire/Wireplumber not found, mixer widget will not be available.')
endif

if get_option('weather') == true
  widget_sources += 'widgets/weather.cpp'
else
  message('Weather disabled, weather widgets and owf service not included.')
endif

if gbm.found() and drm.found()
  deps += [gbm, drm]
else
  message(
    'Development packages for gbm and libdrm are required to enable live window preview tooltips in wf-panel.',
  )
endif

executable(
  'wf-panel',
  ['panel.cpp', version_h] + widget_sources,
  dependencies: deps,
  install: true,
)