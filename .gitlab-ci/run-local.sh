#!/bin/sh
#
# Run the Linux CI jobs from .gitlab-ci.yml locally in Docker.
#
# Usage: sh .gitlab-ci/run-local.sh [job...]
#
# Jobs: style gcc gcc:c99 clang:asan clang:tsan cmake libxml2:master qt3
#       coverage
#       fuzz docs (default: all)
# Set IMAGE to use a different image than fedora:latest, and COVERAGE_OUT
# to a directory to get the coverage job's HTML report and Cobertura XML.
#
# Keep the jobs in sync with .gitlab-ci.yml.

set -u

ALL_JOBS="style gcc gcc:c99 clang:asan clang:tsan cmake libxml2:master qt3 coverage fuzz docs"

# On the host: start the container and run this script inside it.
if [ "${1:-}" != "--inside" ]; then
    root=$(cd "$(dirname "$0")/.." && pwd)
    if [ -n "${COVERAGE_OUT:-}" ]; then
        mkdir -p "$COVERAGE_OUT" && out=$(cd "$COVERAGE_OUT" && pwd) || exit 1
        exec docker run --rm -v "$root:/src:ro" -v "$out:/out" \
            -e COVERAGE_OUT=/out "${IMAGE:-fedora:latest}" \
            sh /src/.gitlab-ci/run-local.sh --inside "$@"
    fi
    exec docker run --rm -v "$root:/src:ro" "${IMAGE:-fedora:latest}" \
        sh /src/.gitlab-ci/run-local.sh --inside "$@"
fi
shift

echo "Installing packages..."
dnf install -y -q --setopt=install_weak_deps=False \
    gcc clang compiler-rt libasan libubsan \
    meson ninja-build cmake pkgconf-pkg-config \
    libxml2-devel doxygen git glibc-langpack-de >/dev/null 2>&1 || {
    echo "dnf install failed"
    exit 1
}
echo "meson $(meson --version), gcc $(gcc -dumpversion)," \
     "clang $(clang -dumpversion), libxml2 $(pkg-config --modversion libxml-2.0)"

export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"

meson_job() {
    meson setup build --werror $1 &&
    meson compile -C build &&
    meson test -C build --print-errorlogs
}

job_style() {
    python3 .gitlab-ci/check-style.py
}

job_gcc() {
    export CC=gcc
    meson_job ""
}

job_gcc_c99() {
    export CC=gcc CFLAGS="-pedantic-errors -Werror=vla"
    meson_job "-Dc_std=c99"
}

job_clang_asan() {
    export CC=clang ASAN_OPTIONS="detect_leaks=1"
    meson_job "-Db_sanitize=address,undefined -Db_lundef=false"
}

job_clang_tsan() {
    export CC=clang TSAN_OPTIONS="halt_on_error=1"
    meson_job "-Db_sanitize=thread -Db_lundef=false"
}

job_cmake() {
    cmake -S . -B build-cmake -G Ninja -DCMAKE_COMPILE_WARNING_AS_ERROR=ON &&
    cmake --build build-cmake &&
    ctest --test-dir build-cmake --output-on-failure
}

job_libxml2_master() {
    export CC=gcc LIBXML2_PREFIX="$PWD/libxml2-install"
    git clone -q --depth 1 https://gitlab.gnome.org/GNOME/libxml2.git libxml2-src &&
    meson setup libxml2-build libxml2-src --prefix="$LIBXML2_PREFIX" --libdir=lib \
        -Dpython=disabled -Ddocs=disabled &&
    meson install -C libxml2-build &&
    export PKG_CONFIG_PATH="$LIBXML2_PREFIX/lib/pkgconfig" \
           LD_LIBRARY_PATH="$LIBXML2_PREFIX/lib" &&
    meson setup build --werror &&
    meson compile -C build &&
    meson test -C build --print-errorlogs &&
    ./build/test/testbasic
}

job_qt3() {
    export CC=clang ASAN_OPTIONS="detect_leaks=1"
    export QT3_COMMIT=201a6e466940cdfc727f4babfedcde5332b9f578
    git init -q qt3tests &&
    git -C qt3tests fetch -q --depth 1 https://github.com/w3c/qt3tests.git \
        "$QT3_COMMIT" &&
    git -C qt3tests checkout -q FETCH_HEAD &&
    meson setup build --werror -Db_sanitize=address,undefined -Db_lundef=false &&
    meson compile -C build &&
    for spec in XP20 XP30 XP31; do
        ./build/qt3/qt3run -s $spec -k qt3/known-failures-$spec.txt \
            qt3tests/catalog.xml || return 1
    done &&
    for spec in XP20 XP30 XP31; do
        ./build/qt3/qt3run -e -c -s $spec qt3tests/catalog.xml \
            > qt3-eval.txt || return 1
        tail -n 1 qt3-eval.txt
    done
}

job_coverage() {
    export CC=gcc
    export QT3_COMMIT=201a6e466940cdfc727f4babfedcde5332b9f578
    dnf install -y -q --setopt=install_weak_deps=False gcovr >/dev/null 2>&1 &&
    git init -q qt3tests &&
    git -C qt3tests fetch -q --depth 1 https://github.com/w3c/qt3tests.git \
        "$QT3_COMMIT" &&
    git -C qt3tests checkout -q FETCH_HEAD &&
    meson setup build -Db_coverage=true \
        -Dc_args=-fprofile-update=atomic &&
    meson compile -C build &&
    meson test -C build --print-errorlogs &&
    for spec in XP20 XP30 XP31; do
        ./build/qt3/qt3run -s $spec -k qt3/known-failures-$spec.txt \
            qt3tests/catalog.xml || return 1
    done &&
    for spec in XP20 XP30 XP31; do
        ./build/qt3/qt3run -e -c -s $spec qt3tests/catalog.xml \
            > qt3-eval.txt || return 1
    done &&
    mkdir coverage &&
    gcovr --root . --filter '[^/]*\.c$' --exclude-unreachable-branches \
        --print-summary --cobertura coverage.xml \
        --html-details coverage/index.html build &&
    if [ -n "${COVERAGE_OUT:-}" ]; then
        cp -r coverage coverage.xml "$COVERAGE_OUT"/
    fi
}

job_fuzz() {
    export CC=clang ASAN_OPTIONS="detect_leaks=1"
    meson setup build --werror -Dfuzzer=true \
        -Db_sanitize=address,undefined -Db_lundef=false &&
    meson compile -C build &&
    mkdir corpus corpus-eval corpus-regex corpus-json &&
    cp fuzz/seed/* corpus/ && cp fuzz/seed-eval/* corpus-eval/ &&
    cp fuzz/seed-regex/* corpus-regex/ && cp fuzz/seed-json/* corpus-json/ &&
    ./build/fuzz/xp3parse-fuzz -dict=fuzz/xp3.dict -max_len=10000 \
        -max_total_time=${FUZZ_SECONDS:-120} -print_final_stats=1 corpus &&
    ./build/fuzz/xp3eval-fuzz -dict=fuzz/xp3.dict -max_len=10000 \
        -max_total_time=${FUZZ_SECONDS:-120} -print_final_stats=1 \
        corpus-eval &&
    ./build/fuzz/xp3regex-fuzz -dict=fuzz/regex.dict -max_len=10000 \
        -max_total_time=${FUZZ_SECONDS:-120} -print_final_stats=1 \
        corpus-regex &&
    ./build/fuzz/xp3json-fuzz -dict=fuzz/json.dict -max_len=10000 \
        -max_total_time=${FUZZ_SECONDS:-120} -print_final_stats=1 \
        corpus-json
}

job_docs() {
    export DOXYGEN_WARN_AS_ERROR="FAIL_ON_WARNINGS"
    meson setup build -Ddocs=enabled &&
    meson compile -C build &&
    test -f build/doc/html/index.html
}

[ $# -eq 0 ] && set -- $ALL_JOBS

failed=0
for job in "$@"; do
    fn="job_$(echo "$job" | tr ':' '_')"
    if ! command -v "$fn" >/dev/null 2>&1; then
        echo "Unknown job: $job (jobs: $ALL_JOBS)"
        failed=1
        continue
    fi

    # Fresh copy of the sources for every job, without local build directories.
    rm -rf /work && cp -r /src /work && cd /work &&
        rm -rf build build-* libxml2-src libxml2-build libxml2-install qt3tests

    log="/tmp/$fn.log"
    if ( "$fn" ) >"$log" 2>&1; then
        echo "PASS $job"
        grep -E '^(lines|functions|branches): ' "$log"
    else
        echo "FAIL $job"
        tail -n 30 "$log"
        failed=1
    fi
done

exit $failed
