# The unit tests report each test function as a TAP test, which Meson
# lists one by one in its JUnit report (meson-logs/testlog.junit.xml).
testbasic = executable(
    'testbasic',
    'testbasic.c',
    'testtap.c',
    dependencies: xpath3_dep,
)
test('basic', testbasic, protocol: 'tap')

# meson test sets MALLOC_PERTURB_ to a random byte, and glibc then
# fills every freed chunk with it, the whole chunk after merging it
# with free neighbours. The tests that free a chain a million values
# deep (testeval, testarray, teststack) leave a free region of about
# 200 MB, so each later free next to it fills 200 MB, and they time
# out. 0 turns the filling off; ctest never sets it, and the ASan and
# TSan allocators ignore it.
no_perturb_env = {'MALLOC_PERTURB_': '0'}

# Tests of internal functions compile the library sources directly,
# because the shared library only exports the public API.
internal_test_args = ['-DXP3_STATIC']

foreach name : ['error', 'context', 'lexer', 'ast', 'parser', 'decimal',
                'value', 'func', 'static', 'nodes', 'eval', 'unicode',
                'regex', 'datetime', 'fndatetime', 'qname', 'fnmisc',
                'fndoc', 'fnformat', 'map', 'array', 'json', 'tree',
                'nodefn', 'envfn']
    exe = executable(
        'test' + name,
        'test' + name + '.c',
        'testalloc.c',
        'testtap.c',
        xpath3_src,
        xp3version_h,
        include_directories: inc,
        dependencies: [libxml2_dep, m_dep],
        c_args: internal_test_args,
    )
    # testeval is the largest: under ASan with leak detection it needs
    # more than Meson's default of 30 seconds
    test_timeout = 30
    if name == 'eval'
        test_timeout = 120
    endif
    test_env = {}
    if name in ['eval', 'array']
        test_env = no_perturb_env
    endif
    test(name, exe, protocol: 'tap', timeout: test_timeout, env: test_env)
endforeach

# Several threads evaluating one compiled expression; the clang:tsan CI
# job runs it under ThreadSanitizer. POSIX threads only.
threads_dep = dependency('threads', required: false)
if threads_dep.found() and host_machine.system() != 'windows'
    testthreads = executable(
        'testthreads',
        'testthreads.c',
        'testtap.c',
        dependencies: [xpath3_dep, threads_dep],
    )
    test('threads', testthreads, protocol: 'tap')
endif

# The deepest expressions that the default nesting limit accepts, in a
# thread with a small stack (doc/DESIGN.md 7.3): Windows threads, or
# POSIX threads elsewhere; without them the test is skipped.
teststack_args = []
teststack_deps = [xpath3_dep]
if threads_dep.found() and host_machine.system() != 'windows'
    teststack_args += '-DXP3_HAVE_PTHREAD'
    teststack_deps += threads_dep
endif
# Coverage counters make the frames larger, see teststack.c
if get_option('b_coverage')
    teststack_args += '-DXP3_COVERAGE'
endif
teststack = executable(
    'teststack',
    'teststack.c',
    'testtap.c',
    dependencies: teststack_deps,
    c_args: teststack_args,
)
test('stack', teststack, protocol: 'tap', env: no_perturb_env)
