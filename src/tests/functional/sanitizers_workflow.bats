#!/usr/bin/env bats
# The GitHub Actions workflow a new project gets (.github/workflows/
# sanitizers.yml): its steps are extracted and really run, the way a runner
# would, for each kind of project. The one step that needs a runner, the apt
# install, runs against a stubbed sudo.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"
WORKFLOW=.github/workflows/sanitizers.yml

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/demo"
    mkdir -p "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

# Prints the script of the step named $1.
step_script() {
    awk -v name="      - name: $1" '
        $0 == name { found = 1; next }
        found && /^        run: \|$/ { script = 1; next }
        script && /^          / { print substr($0, 11); next }
        script { exit }' "$WORKFLOW"
}

# Runs the build-and-test step as the matrix job of mode $1.
run_job() {
    local flags
    flags=$(sed -n "/- mode: $1\$/{n;s/^ *flags: //p}" "$WORKFLOW")
    [ -n "$flags" ]
    step_script "Build and test" > "${BATS_TEST_TMPDIR}/step.sh"
    [ -s "${BATS_TEST_TMPDIR}/step.sh" ]
    run env MODE="$1" FLAGS="$flags" bash -e "${BATS_TEST_TMPDIR}/step.sh"
    echo "$output"
}

need_sanitizers() {
    local flag
    for flag in address,undefined thread; do
        echo 'int main() {}' | "${CXX:-c++}" -fsanitize="$flag" -x c++ - \
            -o "${BATS_TEST_TMPDIR}/probe" 2>/dev/null ||
            skip "this toolchain has no sanitizer runtime"
    done
}

# A new project of standard $1 and build tool $2: the workflow passes on it as
# created, then each job fails on the bug its sanitizer is for. Both bugs exit
# 0 without a sanitizer.
check_project() {
    need_sanitizers
    "$CUP_BIN" init demo --std "$1" --build-tool "$2"
    for mode in Asan Tsan; do
        run_job "$mode"
        [ "$status" -eq 0 ]
    done

    printf 'bug\n\n' | "$CUP_BIN" add test
    cat > src/tests/bug.cpp <<'CPP'
int main() {
    int* volatile p = new int(0);
    delete p;
    volatile int value = *p;
    (void)value;
}
CPP
    run_job Asan
    [ "$status" -ne 0 ]
    [[ "$output" == *"heap-use-after-free"* ]]

    # volatile keeps the 1000 accesses: folded into one per thread,
    # ThreadSanitizer misses the race when both happen at the same instant.
    # It also misses it, on a busy machine, when one thread is done before the
    # other starts: meet() keeps both alive throughout. Its relaxed atomics do
    # not synchronise the threads, so the race is still one.
    cat > src/tests/bug.cpp <<'CPP'
#include <atomic>
#include <thread>
std::atomic<int> arrived = 0;
volatile int counter = 0;
void meet(int arrivals) {
    arrived.fetch_add(1, std::memory_order_relaxed);
    while (arrived.load(std::memory_order_relaxed) < arrivals) std::this_thread::yield();
}
void race() {
    meet(2);
    for (int i = 0; i < 1000; ++i) counter = counter + 1;
    meet(4);
}
int main() {
    std::thread other(race);
    race();
    other.join();
}
CPP
    run_job Tsan
    [ "$status" -ne 0 ]
    [[ "$output" == *"data race"* ]]
}

@test "the workflow of a new CMake headers project runs its tests under both sanitizers" {
    check_project 17 cmake
}

@test "the workflow of a new CMake modules project runs its tests under both sanitizers" {
    check_project 20 cmake
}

@test "the workflow of a new Make project runs its tests under both sanitizers" {
    check_project 17 make
}

@test "the workflow installs GCC 15 or the project's newer floor, and its apt dependencies" {
    "$CUP_BIN" init demo --std 17 --build-tool cmake
    mkdir "${BATS_TEST_TMPDIR}/bin"
    printf '#!/bin/sh\necho "sudo $*"\n' > "${BATS_TEST_TMPDIR}/bin/sudo"
    chmod +x "${BATS_TEST_TMPDIR}/bin/sudo"
    step_script "Install the toolchain" > "${BATS_TEST_TMPDIR}/step.sh"
    install_step() {
        : > "${BATS_TEST_TMPDIR}/env"
        run env PATH="${BATS_TEST_TMPDIR}/bin:$PATH" GITHUB_ENV="${BATS_TEST_TMPDIR}/env" \
            bash -e "${BATS_TEST_TMPDIR}/step.sh"
        echo "$output"
        [ "$status" -eq 0 ]
    }

    install_step
    [[ "$output" == *"install -y g++-15 cmake ninja-build make"* ]]
    grep -qx 'CXX=g++-15' "${BATS_TEST_TMPDIR}/env"

    "$CUP_BIN" compiler set gcc 13 --no-verify
    install_step
    [[ "$output" == *"install -y g++-15 "* ]]

    "$CUP_BIN" compiler set gcc 16 --no-verify
    mkdir -p third_party
    printf 'find_package(CURL REQUIRED) # cup-apt: libcurl4-openssl-dev zlib1g-dev\n' \
        > third_party/CMakeLists.txt
    install_step
    [[ "$output" == *"install -y g++-16 cmake ninja-build make libcurl4-openssl-dev zlib1g-dev"* ]]
    grep -qx 'CC=gcc-16' "${BATS_TEST_TMPDIR}/env"
}

@test "init leaves an adopted project without the workflow, and an existing one alone" {
    printf 'all:\n' > Makefile
    "$CUP_BIN" init demo --std 17
    [ ! -e .github ]

    mkdir -p ../other/.github/workflows
    cd ../other
    echo "# mine" > "$WORKFLOW"
    "$CUP_BIN" init other --std 17 --build-tool make
    [ "$(cat "$WORKFLOW")" = "# mine" ]
}
