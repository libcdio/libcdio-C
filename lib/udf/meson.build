# Makefile.am gives libudf no -version-info, so libtool names it
# libudf.so.0.0.0.
libudf_sources = files('udf.c', 'udf_file.c', 'udf_fs.c', 'udf_time.c',
                       'filemode.c')
libudf_common = {
  'include_directories': top_inc,
  'dependencies': libcdio_dep,
  'install': true,
}
libudf_shared_kwargs = {'version': '0.0.0', 'soversion': 0}
libudf_build_args = lib_visibility_args + ['-DCDIO_BUILDING_LIBUDF']

if build_both
  # Each half links libcdio's matching half: a static library hands its
  # dependencies on to whatever links it.  On Windows the static half
  # is compiled again with CDIO_STATIC (see split_static); elsewhere it
  # reuses the shared library's objects, as both_libraries() would.
  libudf = shared_library('udf', libudf_sources,
    c_args: libudf_build_args,
    kwargs: libudf_common + libudf_shared_kwargs
      + {'dependencies': libcdio_shared_dep})
  libudf_static = static_library('udf',
    split_static ? libudf_sources : [],
    objects: split_static ? [] : libudf.extract_all_objects(recursive: false),
    c_args: split_static ? ['-DCDIO_STATIC'] : [],
    kwargs: libudf_common + {'dependencies': libcdio_static_dep})
else
  libudf = build_target('udf', libudf_sources,
    target_type: lib_type,
    c_args: windows_static_only ? ['-DCDIO_STATIC'] : libudf_build_args,
    kwargs: libudf_common + libudf_shared_kwargs)
endif

if build_both
  libudf_shared_dep = declare_dependency(
    link_with: libudf,
    include_directories: include_directories('.'),
    dependencies: libcdio_shared_dep,
  )
  libudf_static_dep = declare_dependency(
    link_with: libudf_static,
    include_directories: include_directories('.'),
    dependencies: libcdio_static_dep,
  )
  if both_prefer_static
    libudf_dep = libudf_static_dep
    meson.override_dependency('libudf', libudf_static_dep, static: true)
    meson.override_dependency('libudf', libudf_shared_dep, static: false)
  else
    libudf_dep = libudf_shared_dep
    meson.override_dependency('libudf', libudf_shared_dep, static: false)
    meson.override_dependency('libudf', libudf_static_dep, static: true)
  endif
else
  libudf_dep = declare_dependency(
    link_with: libudf,
    include_directories: include_directories('.'),
    dependencies: libcdio_dep,
  )
  libudf_static_dep = libudf_dep
  meson.override_dependency('libudf', libudf_dep)
endif

# pkg.generate sees only the shared half, so the private libraries the
# static half gets through libcdio_dep are named here, as before.
pkg.generate(libudf,
  libraries_private: build_both ? [iconv_dep, extra_deps] : [],
  name: 'libudf',
  description: 'UDF library of libcdio',
  filebase: 'libudf',
  extra_cflags: cdio_static_args,
  requires: 'libcdio',
)
