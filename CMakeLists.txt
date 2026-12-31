cmake_minimum_required(VERSION 3.18)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" XP3_VERSION)
string(STRIP "${XP3_VERSION}" XP3_VERSION)
# Configure again when VERSION changes, as Meson does.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS VERSION)

project(libxpath3 VERSION ${XP3_VERSION} LANGUAGES C)

set(XP3_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(XP3_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(XP3_VERSION_MICRO ${PROJECT_VERSION_PATCH})

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BUILD_SHARED_LIBS "Build shared libraries" ON)
option(XP3_BUILD_DOCS "Build API documentation with Doxygen" OFF)
option(XP3_BUILD_EXAMPLES "Build the tutorial programs and test them" ON)
option(XP3_BUILD_TOOLS "Build and install the xpath3 command-line tool" ON)

include(GNUInstallDirs)

# include(CTest) defines the standard BUILD_TESTING option and writes
# DartConfiguration.tcl, which "ctest -T" (used by IDEs) looks for.
# CTEST_TARGETS_ADDED keeps it from adding the CDash dashboard targets.
set_property(GLOBAL PROPERTY CTEST_TARGETS_ADDED 1)
include(CTest)

find_package(LibXml2 2.9.0 REQUIRED)

# MinGW's own stdio is C99-conforming, with %zu and %lld, unlike the
# Microsoft runtime's; the format checks of xp3ErrorNew() rely on it.
if(MINGW)
    add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
endif()

configure_file(
    include/libxpath3/xp3version.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/include/libxpath3/xp3version.h
    @ONLY
)

set(XP3_SOURCES
    xp3array.c
    xp3ast.c
    xp3atomic.c
    xp3chars.c
    xp3context.c
    xp3datetime.c
    xp3decimal.c
    xp3double.c
    xp3error.c
    xp3eval.c
    xp3fnarray.c
    xp3fndatetime.c
    xp3fndoc.c
    xp3fnenv.c
    xp3fnformat.c
    xp3fnhof.c
    xp3fnjson.c
    xp3fnmap.c
    xp3fnnode.c
    xp3fnnumeric.c
    xp3fnparse.c
    xp3fnqname.c
    xp3fnrandom.c
    xp3fnregex.c
    xp3fnseq.c
    xp3fnstring.c
    xp3func.c
    xp3funcitem.c
    xp3json.c
    xp3lexer.c
    xp3map.c
    xp3nodes.c
    xp3ops.c
    xp3parser.c
    xp3regex.c
    xp3static.c
    xp3tree.c
    xp3types.c
    xp3unicode.c
    xp3value.c
    xpath3.c
)

# xp3double.c needs the math library on some systems. Elsewhere, as with
# MSVC, the math functions are in the C runtime and find_library() sets
# XP3_LIBM to XP3_LIBM-NOTFOUND, so every target links ${XP3_LIBM_LIBS},
# which is empty then, and never XP3_LIBM directly.
find_library(XP3_LIBM m)
set(XP3_LIBM_LIBS "")
if(XP3_LIBM)
    set(XP3_LIBM_LIBS ${XP3_LIBM})
endif()

# The system clock and the local offset (xp3datetime.c), each from the
# first of these that exists; Windows has its own. Without
# localtime_r() and gmtime_r() the local offset is UTC, because
# localtime() shares its result between threads. Set for every target,
# as the tests compile the sources too.
include(CheckSymbolExists)
set(CMAKE_REQUIRED_DEFINITIONS -D_POSIX_C_SOURCE=200809L)
check_symbol_exists(clock_gettime "time.h" XP3_HAVE_CLOCK_GETTIME)
check_symbol_exists(gettimeofday "sys/time.h" XP3_HAVE_GETTIMEOFDAY)
check_symbol_exists(localtime_r "time.h" XP3_HAVE_LOCALTIME)
check_symbol_exists(gmtime_r "time.h" XP3_HAVE_GMTIME_R)
unset(CMAKE_REQUIRED_DEFINITIONS)
if(XP3_HAVE_CLOCK_GETTIME)
    add_compile_definitions(XP3_HAVE_CLOCK_GETTIME)
endif()
if(XP3_HAVE_GETTIMEOFDAY)
    add_compile_definitions(XP3_HAVE_GETTIMEOFDAY)
endif()
if(XP3_HAVE_LOCALTIME AND XP3_HAVE_GMTIME_R)
    add_compile_definitions(XP3_HAVE_LOCALTIME_R)
endif()

add_library(xpath3 ${XP3_SOURCES})
target_include_directories(xpath3 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_definitions(xpath3 PRIVATE IN_LIBXPATH3)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(xpath3 PUBLIC XP3_STATIC)
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(xpath3 PRIVATE -Wall -Wextra -Wpedantic -Werror=vla)
endif()
target_link_libraries(xpath3 PUBLIC LibXml2::LibXml2 ${XP3_LIBM_LIBS})
set_target_properties(xpath3 PROPERTIES
    C_VISIBILITY_PRESET hidden
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)

if(BUILD_TESTING)
    add_executable(testbasic test/testbasic.c test/testtap.c)
    target_link_libraries(testbasic PRIVATE xpath3)
    add_test(NAME basic COMMAND testbasic)

    # Several threads evaluating one compiled expression, POSIX only
    find_package(Threads)
    if(CMAKE_USE_PTHREADS_INIT AND NOT WIN32)
        add_executable(testthreads test/testthreads.c test/testtap.c)
        target_link_libraries(testthreads PRIVATE xpath3 Threads::Threads)
        add_test(NAME threads COMMAND testthreads)
    endif()

    # The deepest expressions that the default nesting limit accepts, in
    # a thread with a small stack: Windows threads, or POSIX threads
    # elsewhere; without them the test is skipped.
    add_executable(teststack test/teststack.c test/testtap.c)
    target_link_libraries(teststack PRIVATE xpath3)
    if(CMAKE_USE_PTHREADS_INIT AND NOT WIN32)
        target_compile_definitions(teststack PRIVATE XP3_HAVE_PTHREAD)
        target_link_libraries(teststack PRIVATE Threads::Threads)
    endif()
    add_test(NAME stack COMMAND teststack)

    # Tests of internal functions compile the library sources directly,
    # because the shared library only exports the public API.
    foreach(name error context lexer ast parser decimal value func static nodes eval
            unicode regex datetime fndatetime qname fnmisc fndoc fnformat map
            array json tree nodefn envfn)
        add_executable(test${name} test/test${name}.c test/testalloc.c
            test/testtap.c ${XP3_SOURCES})
        target_compile_definitions(test${name} PRIVATE XP3_STATIC)
        target_include_directories(test${name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_BINARY_DIR}/include
        )
        target_link_libraries(test${name} PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
        add_test(NAME ${name} COMMAND test${name})
    endforeach()

    # Replay the fuzz seed corpus as regression tests
    add_executable(xp3parse-replay fuzz/xp3parse.c test/testalloc.c
        ${XP3_SOURCES})
    target_compile_definitions(xp3parse-replay PRIVATE XP3_STATIC
        XP3_FUZZ_DRIVER)
    target_include_directories(xp3parse-replay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/include
    )
    target_link_libraries(xp3parse-replay PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
    file(GLOB XP3_FUZZ_SEED ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/seed/*)
    add_test(NAME fuzz-replay COMMAND xp3parse-replay ${XP3_FUZZ_SEED})

    # The same for the evaluation fuzzer
    add_executable(xp3eval-replay fuzz/xp3eval.c test/testalloc.c
        ${XP3_SOURCES})
    target_compile_definitions(xp3eval-replay PRIVATE XP3_STATIC
        XP3_FUZZ_DRIVER)
    target_include_directories(xp3eval-replay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/include
    )
    target_link_libraries(xp3eval-replay PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
    file(GLOB XP3_FUZZ_EVAL_SEED ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/seed-eval/*)
    add_test(NAME fuzz-eval-replay COMMAND xp3eval-replay ${XP3_FUZZ_EVAL_SEED})

    # The same for the regular expression fuzzer
    add_executable(xp3regex-replay fuzz/xp3regex.c test/testalloc.c
        ${XP3_SOURCES})
    target_compile_definitions(xp3regex-replay PRIVATE XP3_STATIC
        XP3_FUZZ_DRIVER)
    target_include_directories(xp3regex-replay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/include
    )
    target_link_libraries(xp3regex-replay PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
    file(GLOB XP3_FUZZ_REGEX_SEED ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/seed-regex/*)
    add_test(NAME fuzz-regex-replay COMMAND xp3regex-replay ${XP3_FUZZ_REGEX_SEED})

    # The same for the JSON fuzzer
    add_executable(xp3json-replay fuzz/xp3json.c test/testalloc.c
        ${XP3_SOURCES})
    target_compile_definitions(xp3json-replay PRIVATE XP3_STATIC
        XP3_FUZZ_DRIVER)
    target_include_directories(xp3json-replay PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/include
    )
    target_link_libraries(xp3json-replay PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
    file(GLOB XP3_FUZZ_JSON_SEED ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/seed-json/*)
    add_test(NAME fuzz-json-replay COMMAND xp3json-replay ${XP3_FUZZ_JSON_SEED})

    # QT3 runner, and the QT3 tests if XP3_QT3_DIR points to a checkout
    add_executable(qt3run qt3/qt3run.c ${XP3_SOURCES})
    target_compile_definitions(qt3run PRIVATE XP3_STATIC)
    target_include_directories(qt3run PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/include
    )
    target_link_libraries(qt3run PRIVATE LibXml2::LibXml2 ${XP3_LIBM_LIBS})
    set(XP3_QT3_DIR "" CACHE PATH "Directory of a QT3 test suite checkout")
    if(XP3_QT3_DIR)
        foreach(spec XP20 XP30 XP31)
            add_test(NAME qt3-${spec} COMMAND qt3run -s ${spec}
                -k ${CMAKE_CURRENT_SOURCE_DIR}/qt3/known-failures-${spec}.txt
                ${XP3_QT3_DIR}/catalog.xml)
        endforeach()
    endif()
endif()

# The tutorial programs of doc/tutorial/, built against the library as
# an application would build them. Each runs as a test that compares
# its output with examples/expected/NAME.txt, and a second test checks
# that the code shown on its page is taken from it (runexample.c).
if(XP3_BUILD_EXAMPLES)
    set(XP3_EXAMPLES
        01-first-query
        02-namespaces-variables
        03-numbers
        04-strings-regex
        05-dates-times
        06-extension-functions
        07-untrusted-expressions
        08-maps-arrays-json
    )
    foreach(name ${XP3_EXAMPLES})
        add_executable(example-${name} examples/${name}.c examples/common.c)
        set_target_properties(example-${name} PROPERTIES OUTPUT_NAME ${name})
        target_link_libraries(example-${name} PRIVATE xpath3)
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(example-${name} PRIVATE
                -Wall -Wextra -Wpedantic -Werror=vla)
        endif()
    endforeach()

    if(BUILD_TESTING)
        add_executable(runexample examples/runexample.c)
        foreach(name ${XP3_EXAMPLES})
            add_test(NAME example-${name} COMMAND runexample output
                $<TARGET_FILE:example-${name}>
                ${CMAKE_CURRENT_SOURCE_DIR}/examples/data
                ${CMAKE_CURRENT_SOURCE_DIR}/examples/expected/${name}.txt)
            add_test(NAME example-${name}-page COMMAND runexample excerpts
                ${CMAKE_CURRENT_SOURCE_DIR}/doc/tutorial/${name}.md
                ${CMAKE_CURRENT_SOURCE_DIR}/examples/${name}.c
                ${CMAKE_CURRENT_SOURCE_DIR}/examples/common.c)
        endforeach()
    endif()
endif()

# The xpath3 command-line tool, built against the library as an
# application would build it. Target names are global and xpath3 is the
# library, so the target is xpath3-tool; a directory of its own keeps
# MSVC's xpath3.pdb of the program apart from the library's. Each case
# of tools/test/ runs as a test labelled tools (tools/test/runtool.c).
if(XP3_BUILD_TOOLS)
    add_executable(xpath3-tool tools/xp3cli.c)
    set_target_properties(xpath3-tool PROPERTIES
        OUTPUT_NAME xpath3
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tools
    )
    target_link_libraries(xpath3-tool PRIVATE xpath3)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(xpath3-tool PRIVATE
            -Wall -Wextra -Wpedantic -Werror=vla)
    endif()
    # Windows looks for a DLL next to the program, not in the directory
    # of the library's DLL
    if(WIN32 AND BUILD_SHARED_LIBS)
        add_custom_command(TARGET xpath3-tool POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:xpath3> $<TARGET_FILE_DIR:xpath3-tool>
        )
    endif()
    install(TARGETS xpath3-tool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES doc/xpath3.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)

    if(BUILD_TESTING)
        add_executable(runtool tools/test/runtool.c)
        set(XP3_TOOL_CASES
            allow-doc
            allow-env
            allow-env-not-utf8
            arrays
            atomic
            atomic-types
            created-trees
            default-namespace
            doc-refused
            document
            document-text
            document-types
            empty-result
            env-refused
            error-malformed-file
            error-max-steps
            error-missing-file
            error-missing-value
            error-namespace-syntax
            error-no-context
            error-pointer
            error-pointer-end
            error-pointer-eval
            error-pointer-lines
            error-pointer-tab
            error-pointer-utf8
            error-syntax
            error-text-types
            error-type
            error-undeclared-prefix
            error-unknown-option
            false-result
            help
            json-doc
            json-doc-refused
            level-20
            maps
            mixed-sequence
            namespace
            node-kinds
            node-kinds-text
            node-kinds-types
            no-file
            one-file
            positional
            positional-dash
            positional-file
            stdin
            trace
            two-files
            unparsed-text
            unparsed-text-refused
            var
            version
        )
        foreach(name ${XP3_TOOL_CASES})
            add_test(NAME tool-${name} COMMAND runtool
                $<TARGET_FILE:xpath3-tool>
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/test/${name}.case
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/test/data
                ${CMAKE_CURRENT_BINARY_DIR})
            # runtool exits with 77 for a case it skips
            set_tests_properties(tool-${name} PROPERTIES LABELS tools
                SKIP_RETURN_CODE 77)
        endforeach()
    endif()
endif()

if(XP3_BUILD_DOCS)
    find_package(Doxygen REQUIRED)
    add_custom_target(docs ALL
        COMMAND ${CMAKE_COMMAND} -E env
            SOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/
            BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/
            ${DOXYGEN_EXECUTABLE} -q ${CMAKE_CURRENT_SOURCE_DIR}/doc/Doxyfile
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        COMMENT "Generating API documentation with Doxygen"
        VERBATIM
    )
endif()

install(TARGETS xpath3
    EXPORT libxpath3-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES
    include/libxpath3/xpath3.h
    ${CMAKE_CURRENT_BINARY_DIR}/include/libxpath3/xp3version.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/libxpath3
)

set(prefix ${CMAKE_INSTALL_PREFIX})
set(libdir "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
set(includedir "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
set(XP3_PC_CFLAGS "")
if(NOT BUILD_SHARED_LIBS)
    set(XP3_PC_CFLAGS " -DXP3_STATIC")
endif()
configure_file(libxpath3.pc.in ${CMAKE_CURRENT_BINARY_DIR}/libxpath3.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libxpath3.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)
