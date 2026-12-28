# libtool -version-info current:revision:age
libcdio_current = 21
libcdio_revision = 0
libcdio_age = 0
libcdio_major = libcdio_current - libcdio_age

libcdio_sources = files(
  '_cdio_generic.c',
  '_cdio_stdio.c',
  '_cdio_stream.c',
  'abs_path.c',
  'aix.c',
  'audio.c',
  'cd_types.c',
  'cdio.c',
  'cdtext.c',
  'device.c',
  'disc.c',
  'ds.c',
  'FreeBSD/freebsd.c',
  'FreeBSD/freebsd_cam.c',
  'FreeBSD/freebsd_ioctl.c',
  'gnu_linux.c',
  'haiku.c',
  'image/audio_file.c',
  'image/bincue.c',
  'image/cdrdao.c',
  'image_common.c',
  'image/nrg.c',
  'logging.c',
  'memory.c',
  'mmc/mmc.c',
  'mmc/mmc_hl_cmds.c',
  'mmc/mmc_ll_cmds.c',
  'mmc/mmc_util.c',
  'MSWindows/aspi32.c',
  'MSWindows/win32_ioctl.c',
  'MSWindows/win32.c',
  'netbsd.c',
  'osx.c',
  'read.c',
  'realpath.c',
  'sector.c',
  'solaris.c',
  'track.c',
  'utf8.c',
  'util.c',
)

libcdio_link_args = []
libcdio_link_depends = []
if enable_versioned_libs
  libcdio_ver = configure_file(
    input: version_script_template,
    output: 'libcdio.ver',
    configuration: {'NAME': 'CDIO_@0@'.format(libcdio_major)})
  libcdio_link_args += '-Wl,--version-script,' + meson.current_build_dir() / 'libcdio.ver'
  libcdio_link_depends += libcdio_ver
endif

libcdio_deps = [iconv_dep, os_deps, extra_deps]

libcdio_common = {
  'include_directories': [top_inc, include_inc, driver_inc],
  'dependencies': libcdio_deps,
  'install': true,
}
libcdio_shared_kwargs = {
  'version': '@0@.@1@.@2@'.format(libcdio_major, libcdio_age, libcdio_revision),
  'soversion': libcdio_major,
  'link_args': libcdio_link_args,
  'link_depends': libcdio_link_depends,
}
libcdio_build_args = libcdio_c_args + lib_visibility_args + ['-DCDIO_BUILDING_LIBCDIO']
libcdio_static_args = libcdio_c_args + ['-DCDIO_STATIC']

if split_static
  libcdio = shared_library('cdio', libcdio_sources, version_h,
    c_args: libcdio_build_args,
    kwargs: libcdio_common + libcdio_shared_kwargs)
  libcdio_static = static_library('cdio', libcdio_sources, version_h,
    c_args: libcdio_static_args,
    kwargs: libcdio_common)
else
  libcdio = build_target('cdio', libcdio_sources, version_h,
    target_type: lib_type,
    c_args: windows_static_only ? libcdio_static_args : libcdio_build_args,
    kwargs: libcdio_common + libcdio_shared_kwargs)
endif

libcdio_dep_kwargs = {
  'include_directories': [include_inc, driver_inc],
  'dependencies': [iconv_dep, extra_deps],
  'sources': version_h,
}
libcdio_dep = declare_dependency(
  link_with: libcdio,
  compile_args: libcdio_c_args + cdio_static_args,
  kwargs: libcdio_dep_kwargs,
)

# The static library's own dependency, for libraries and programs
# linking it (see build_both in the top meson.build).
libcdio_static_dep = libcdio_dep
if build_both
  libcdio_shared = split_static ? libcdio : libcdio.get_shared_lib()
  libcdio_shared_dep = declare_dependency(
    link_with: libcdio_shared,
    compile_args: libcdio_c_args,
    kwargs: libcdio_dep_kwargs,
  )
  libcdio_static_dep = declare_dependency(
    link_with: split_static ? libcdio_static : libcdio.get_static_lib(),
    compile_args: libcdio_c_args + cdio_static_dep_args,
    kwargs: libcdio_dep_kwargs,
  )
  # The first override also answers dependency() without static:.
  if both_prefer_static
    libcdio_dep = libcdio_static_dep
    meson.override_dependency('libcdio', libcdio_static_dep, static: true)
    meson.override_dependency('libcdio', libcdio_shared_dep, static: false)
  else
    libcdio_dep = libcdio_shared_dep
    meson.override_dependency('libcdio', libcdio_shared_dep, static: false)
    meson.override_dependency('libcdio', libcdio_static_dep, static: true)
  endif
else
  meson.override_dependency('libcdio', libcdio_dep)
endif

pkg.generate(libcdio,
  name: 'libcdio',
  description: 'Portable CD-ROM I/O library',
  filebase: 'libcdio',
  extra_cflags: cdio_static_args,
)
