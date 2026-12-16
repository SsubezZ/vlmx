project(
	'vlmx',
	'c',
	version: '0.1.0',
	license: 'MIT',
	meson_version: '>=0.60.0',
	default_options: [
		'c_std=c11',
		'warning_level=2',
		'werror=true',
	],
)

add_project_arguments([
	'-D_GNU_SOURCE',
	'-Wno-unused-parameter',
	'-Wno-missing-braces',
], language: 'c')

vlmx_inc = include_directories('include')

wayland_client = dependency('wayland-client')
wayland_protos = dependency('wayland-protocols', version: '>=1.32')
cairo = dependency('cairo')
pango = dependency('pango')
pangocairo = dependency('pangocairo')
pulse = dependency('libpulse')
playerctl = dependency('playerctl')
gio = dependency('gio-2.0')

subdir('protocol')

src_files = [
	'audio.c',
	'config.c',
	'ipc.c',
	'main.c',
	'media.c',
	'pool-buffer.c',
	'render.c',
	'state.c',
	'wayland.c',
] + protocols_src

executable(
	'vlmx',
	src_files,
	include_directories: vlmx_inc,
	dependencies: [wayland_client, cairo, pango, pangocairo, pulse, playerctl, gio],
	install: true,
)

scdoc = find_program('scdoc', required: false)
if scdoc.found()
	custom_target(
		'vlmx.5',
		input: 'doc/vlmx.5.scd',
		output: 'vlmx.5',
		command: [scdoc],
		feed: true,
		capture: true,
		install: true,
		install_dir: get_option('mandir') / 'man5',
	)
	custom_target(
		'vlmx.1',
		input: 'doc/vlmx.1.scd',
		output: 'vlmx.1',
		command: [scdoc],
		feed: true,
		capture: true,
		install: true,
		install_dir: get_option('mandir') / 'man1',
	)
endif
