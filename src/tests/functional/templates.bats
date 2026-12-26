#!/usr/bin/env bats
# Quality gate for the built-in templates: a project scaffolded from them, with
# one library of every kind, must compile without a single warning. The other
# suites build one or two kinds on a hand-written root CMakeLists; this one uses
# the root templates too (`cup init` in an empty directory renders them).
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

# In the order of the "template kind?" picker (sorted by name).
KINDS=(class enum free-function interface templated-class)

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    mkdir -p "$PROJECT_DIR"
    cd "$PROJECT_DIR"
    export WARNINGS="-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Werror"
}

# scaffold <std> <build-tool>: a project with an app, a lib per kind (named
# lib1..lib5, symbols Lib1..Lib5) and a test that uses the interface.
scaffold() {
    "$CUP_BIN" init demo --std "$1" --build-tool "$2" >/dev/null
    printf 'hello\n\n' | "$CUP_BIN" add app >/dev/null
    local i answers
    for i in "${!KINDS[@]}"; do
        # Past the first lib, a picker comes first: the existing libs, then [new…].
        answers="lib$((i + 1))\n$((i + 1))\n\n"
        [ "$i" -eq 0 ] || answers="$((i + 1))\n$answers"
        printf "$answers" | "$CUP_BIN" add lib >/dev/null
    done
    # "module under test?": 1=[none], then lib1..lib5.
    printf 'iface_test\n5\n' | "$CUP_BIN" add test >/dev/null
}

# use_interface <import-or-include line>: derives from the interface lib's
# class, and checks that it cannot be sliced by a copy.
use_interface() {
    cat > src/tests/iface_test.cpp <<EOF
#include <type_traits>
$1
namespace {
class Impl : public lib4::Lib4 {};
}
static_assert(std::has_virtual_destructor<lib4::Lib4>::value, "virtual destructor");
static_assert(!std::is_copy_constructible<lib4::Lib4>::value, "no copy");
static_assert(!std::is_copy_assignable<lib4::Lib4>::value, "no copy assignment");
static_assert(!std::is_copy_constructible<Impl>::value, "no copy of an implementation");
int main() {
    const Impl impl{};
    const lib4::Lib4& iface = impl;
    return &iface == &impl ? 0 : 1;
}
EOF
}

@test "every headers template builds without a warning in C++11 (CMake)" {
    scaffold 11 cmake
    # FILE_SET, which the lib templates use, appeared in CMake 3.23.
    grep -q 'cmake_minimum_required(VERSION 3.23)' CMakeLists.txt

    export CXXFLAGS="$WARNINGS"
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
    grep -q -- '-std=c++11' build/Debug/compile_commands.json
    [ "$(grep -c -- '-std=gnu++' build/Debug/compile_commands.json)" -eq 0 ]

    use_interface '#include "lib4.hpp"'
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
}

@test "every headers template builds without a warning in C++11 (Make)" {
    scaffold 11 make

    export EXTRA_CXXFLAGS="$WARNINGS"
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]

    use_interface '#include "lib4.hpp"'
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
}

@test "every modules template builds without a warning in C++20 (CMake)" {
    scaffold 20 cmake

    export CXXFLAGS="$WARNINGS"
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
    grep -q -- '-std=c++20' build/Debug/compile_commands.json
    [ "$(grep -c -- '-std=gnu++' build/Debug/compile_commands.json)" -eq 0 ]

    use_interface 'import lib4;'
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
}
