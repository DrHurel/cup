#!/usr/bin/env bats
# End-to-end black-box test of `cup upgrade`: real projects scaffolded by the
# compiled cup binary, moved to a newer standard and really built, with CMake
# and with Make. No Docker: a project `cup init` creates has no build image, so
# the upgrade is verified with the local toolchain.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    mkdir -p "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

# scaffold <std> <tool>: a cup project with one app, `hello`.
scaffold() {
    "$CUP_BIN" init demo --std "$1" --build-tool "$2" >/dev/null
    printf 'hello\n\n' | "$CUP_BIN" add app >/dev/null
}

# require_std <__cplusplus value>: makes hello compile with that standard only.
require_std() {
    printf '#if __cplusplus != %s\n#error wrong standard\n#endif\nint main() { return 0; }\n' \
        "$1" > src/apps/hello/hello.cpp
}

# A dynamic exception specification: valid C++14, an error in C++17.
break_under_17() {
    printf 'void f() throw(int) {}\nint main() { return 0; }\n' > src/apps/hello/hello.cpp
}

# snapshot: a checksum of every file outside build/.
snapshot() {
    find . -path ./build -prune -o -type f -print0 | sort -z | xargs -0 sha256sum
}

@test "upgrade moves a C++14 CMake project to C++17, which then builds" {
    scaffold 14 cmake
    require_std 201703L

    run "$CUP_BIN" upgrade 17
    [ "$status" -eq 0 ]
    grep -q 'cpp_standard = 17' cup.toml
    grep -q 'set(CMAKE_CXX_STANDARD 17)' CMakeLists.txt
    grep -q 'cxx_std_17' src/apps/hello/CMakeLists.txt
    [ ! -e build ]

    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
}

@test "upgrade moves a C++14 Make project to C++17 and rebuilds its objects" {
    scaffold 14 make
    "$CUP_BIN" build >/dev/null
    require_std 201703L
    # Older than the C++14 objects: make alone would call them up to date.
    touch -d '2001-01-01' src/apps/hello/hello.cpp

    run "$CUP_BIN" upgrade 17
    [ "$status" -eq 0 ]
    grep -q -- '-std=c++17' Makefile
    grep -q 'cpp_standard = 17' cup.toml

    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    [[ "$output" == *"-std=c++17"* ]]
}

@test "upgrade changes nothing and shows the compiler output when the build fails" {
    for tool in cmake make; do
        rm -rf "$PROJECT_DIR" && mkdir "$PROJECT_DIR" && cd "$PROJECT_DIR"
        scaffold 14 "$tool"
        break_under_17
        "$CUP_BIN" build >/dev/null 2>&1
        before="$(snapshot)"

        run "$CUP_BIN" upgrade 17
        [ "$status" -eq 1 ]
        [[ "$output" == *"hello.cpp"*"error"* ]]
        [[ "$output" == *"nothing was changed"* ]]
        [ "$(snapshot)" = "$before" ]
        [ ! -e build/cup-upgrade ]
    done
}

@test "upgrade without a target offers the family's newer standards" {
    scaffold 11 cmake

    run bash -c "printf '2\n' | '$CUP_BIN' upgrade"
    [ "$status" -eq 0 ]
    [[ "$output" == *"c++17"*"c++14"* ]]
    [[ "$output" != *"c++20"* ]]
    grep -q 'cpp_standard = 14' cup.toml
}

@test "upgrade refuses C++20 for a headers project, a downgrade, and a too-low floor" {
    scaffold 14 cmake
    before="$(snapshot)"

    run "$CUP_BIN" upgrade 20
    [ "$status" -eq 1 ]
    [[ "$output" == *"C++ modules"* ]]
    run "$CUP_BIN" upgrade 14
    [ "$status" -eq 1 ]
    run "$CUP_BIN" upgrade 11
    [ "$status" -eq 1 ]
    [ "$(snapshot)" = "$before" ]

    "$CUP_BIN" compiler set gcc 5 --no-verify >/dev/null
    before="$(snapshot)"
    run "$CUP_BIN" upgrade 17
    [ "$status" -eq 1 ]
    [[ "$output" == *"gcc >= 7"* ]]
    [ "$(snapshot)" = "$before" ]
}
