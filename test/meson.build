test_srcdir = abs_srcdir / 'test'
test_data_dir = test_srcdir / 'data'
test_c_args = ['-DDATA_DIR="@0@"'.format(test_data_dir)]
test_inc = [top_inc, include_directories('../lib/iso9660')]

# Shell helpers and scripts that need configure-time substitutions.
configure_file(input: 'check_common_fn.in', output: 'check_common_fn',
               configuration: subst)
generated_scripts = {}
foreach s : ['check_cue.sh', 'check_iso.sh', 'check_nrg.sh', 'check_udf.sh',
             'check_iso_read.sh', 'check_iso_long_path.sh']
  generated_scripts += {s: configure_file(input: s + '.in', output: s,
                                          configuration: subst)}
endforeach

# testiso9660 opens ./data/xa.iso and ./data/isofs-m1.bin from the
# directory it runs in; test/data/meson.build copies them there.
subdir('data')

# name: [dependencies, extra sources, extra include directories]
test_programs = {
  'check_sizeof': [libiso9660_dep, [], []],
  'testassert': [libcdio_dep, [], []],
  'testgetdevices': [libcdio_dep, [], []],
  'testischar': [libiso9660_dep, [], []],
  'testisocd': [libiso9660_dep, [], []],
  'testisocd2': [libiso9660_dep, [], []],
  'testisocd_joliet': [libiso9660_dep, [], []],
  'testiso9660': [libiso9660_dep, [], []],
  'testisorr': [libiso9660_dep, [], []],
  'testisorr_ce': [libcdio_dep, files('../lib/iso9660/rock.c'), []],
  'test_lib_driver_util': [libcdio_dep, [], []],
  'testudf': [libudf_dep, [], []],
  'testudf_ad': [libudf_dep, [], [include_directories('../lib/udf')]],
  'testudf_bad_fid': [libudf_dep, [], [include_directories('../lib/udf')]],
  'testudf_efe': [libudf_dep, [], []],
  'testmmccaps': [libcdio_dep, [], []],
  'testpregap': [libcdio_dep, [], []],
  'testisom2f2': [libiso9660_dep, [], []],
}

foreach name, p : test_programs
  # testisorr_ce compiles lib/iso9660/rock.c into itself, so it defines
  # rock.c's ISO9660_PUBLIC functions rather than importing them.
  exe = executable(name, name + '.c', p[1],
    c_args: test_c_args + (name == 'testisorr_ce' ? ['-DCDIO_BUILDING_LIBISO9660'] : []),
    include_directories: test_inc + p[2],
    dependencies: p[0],
  )
  test(name, exe,
    suite: 'lib',
    workdir: meson.current_build_dir(),
    # testassert checks that cdio_assert aborts.
    should_fail: name == 'testassert',
  )
endforeach

if enable_cxx
  exe = executable('testcdtextpp', 'testcdtextpp.cpp',
    cpp_args: test_c_args,
    include_directories: test_inc,
    dependencies: libcdiopp_dep,
  )
  test('testcdtextpp', exe, suite: 'lib')
endif

# With default_library=both, dependency(..., static: true) must give
# programs the static libraries, and static: false the shared ones (see
# build_both in the top meson.build).
if build_both
  shared_names = []
  foreach l : [libcdio_shared, libiso9660, libudf]
    shared_names += fs.name(l.full_path())
  endforeach
  foreach kind : ['static', 'shared']
    exe = executable('teststaticdep_' + kind, 'teststaticdep.c',
      dependencies: [dependency('libiso9660', static: kind == 'static'),
                     dependency('libudf', static: kind == 'static')],
    )
    test('teststaticdep_' + kind, exe, args: [kind] + shared_names,
      suite: 'lib')
  endforeach
endif

subdir('driver')

# Regression scripts.  They find the programs through top_builddir and
# their input through srcdir, as they do under make check.
sh = find_program('sh', required: false)
script_env = environment({
  'srcdir': test_srcdir,
  'top_srcdir': abs_srcdir,
  'abs_top_srcdir': abs_srcdir,
  'top_builddir': abs_builddir,
  'abs_top_builddir': abs_builddir,
})

regression_scripts = []
if sh.found()
  regression_scripts = [
    'check_nrg.sh', 'check_cue.sh', 'check_cd_read.sh', 'check_udf.sh',
    'check_iso.sh', 'check_iso_long_path.sh', 'check_bad_iso.sh',
    'check_multiextent.sh', 'check_fuzzyiso.sh', 'check_opts.sh',
    'check_deep_directory.sh', 'check_iso_read.sh', 'check_cdtext.sh',
  ]
endif
foreach s : regression_scripts
  script = s in generated_scripts ? generated_scripts[s] : files(s)
  test(s.split('.')[0], sh,
    args: script,
    suite: 'regression',
    env: script_env,
    workdir: meson.current_build_dir(),
    depends: src_program_targets + example_targets,
    timeout: 300,
  )
endforeach
