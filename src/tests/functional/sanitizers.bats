#!/usr/bin/env bats
# The Asan and Tsan build modes, against real sanitizers: a buggy test must
# fail under cup, not just be compiled with the right flags. Runs on each
# fixture (headers, modules, Make); none of their build files knows about the
# modes, like a project created before they existed.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"
FIXTURE="${BATS_TEST_DIRNAME}/${CUP_FIXTURE:-fixture}"

# Not every toolchain ships the sanitizer runtimes: Alpine's musl GCC, which
# runs these suites against the release binary, has none.
sanitizers_available() {
    local flag
    for flag in address,undefined thread; do
        echo 'int main() {}' | "${CXX:-c++}" -fsanitize="$flag" -x c++ - \
            -o "${BATS_TEST_TMPDIR}/probe" 2>/dev/null || return 1
    done
}

setup() {
    sanitizers_available || skip "this toolchain has no sanitizer runtime"
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    cp -R "$FIXTURE" "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

# A data race: neither thread synchronises with the other.
# volatile keeps the 1000 accesses: folded into one per thread,
# ThreadSanitizer misses the race when both happen at the same instant.
# It also misses it, on a busy machine, when one thread is done before the
# other starts: meet() keeps both alive throughout. Its relaxed atomics do
# not synchronise the threads, so the race is still one.
write_racy_test() {
    cat > "$1" <<'CPP'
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
}

# A test with a heap-use-after-free, and one with a signed overflow. Both exit
# 0 when built without a sanitizer.
write_memory_bug_test() {
    cat > "$1" <<'CPP'
int main() {
    int* volatile p = new int(0);
    delete p;
    volatile int value = *p;
    (void)value;
}
CPP
}

write_ub_test() {
    cat > "$1" <<'CPP'
#include <limits>
int main() {
    volatile int big = std::numeric_limits<int>::max();
    volatile int sum = big + 1;
    (void)sum;
}
CPP
}

add_plain_test() {
    bash -c "printf 'san_test\n\n' | '$CUP_BIN' add test" >/dev/null
    [ -f src/tests/san_test.cpp ]
}

@test "test Asan fails on a memory error that Debug lets through" {
    add_plain_test
    write_memory_bug_test src/tests/san_test.cpp
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]

    run "$CUP_BIN" test Asan
    [ "$status" -ne 0 ]
    [[ "$output" == *"heap-use-after-free"* ]]
    [ -d build/Asan ]
}

@test "test Asan fails on undefined behaviour" {
    add_plain_test
    write_ub_test src/tests/san_test.cpp
    run "$CUP_BIN" test Asan
    [ "$status" -ne 0 ]
    # A modules project traps this check instead of printing a report (see
    # kModulesUbsanTrap in Build.cpp); ctest then names the signal.
    if [ "${CUP_FIXTURE:-fixture}" = fixture-modules ]; then
        [[ "$output" == *"Illegal"* ]]
    else
        [[ "$output" == *"signed integer overflow"* ]]
    fi
}

@test "test Asan builds a module that includes standard headers" {
    # GCC 15 crashes on this module when UBSan's reports are compiled in.
    [ "${CUP_FIXTURE:-fixture}" = fixture-modules ] || skip "modules only"
    bash -c "printf 'mylib\n\n\n' | '$CUP_BIN' add lib" >/dev/null
    cat > src/libs/mylib/mylib-Mylib.cppm <<'CPP'
module;
#include <functional>
export module mylib:mylib;
export namespace mylib {
class Mylib {
public:
    explicit Mylib(std::function<int()> f) : f_(std::move(f)) {}
    int call() const { return f_(); }

private:
    std::function<int()> f_;
};
}
CPP
    run "$CUP_BIN" build Asan
    echo "$output"
    [ "$status" -eq 0 ]
}

@test "test Tsan fails on a data race" {
    add_plain_test
    write_racy_test src/tests/san_test.cpp
    run "$CUP_BIN" test Tsan
    [ "$status" -ne 0 ]
    [[ "$output" == *"data race"* ]]
    [ -d build/Tsan ]
}

@test "the sanitizer modes pass on a clean project" {
    bash -c "printf 'hello\n\n' | '$CUP_BIN' add app" >/dev/null
    add_plain_test
    for mode in Asan Tsan; do
        run "$CUP_BIN" test "$mode"
        [ "$status" -eq 0 ]
        run "$CUP_BIN" run "$mode" hello
        [ "$status" -eq 0 ]
    done
}
