#!/usr/bin/env bats
# Black-box coverage for the static/dynamic link choice (cup.toml's [link]
# table, --apps, --libs and --dependencies): real cmake and make builds whose binaries are then
# inspected, since only the ELF headers prove what was linked how.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

# use_fixture <dir> copies a fixture project and gives it a lib, an app and a
# test linked to that lib. The test creates the lib's class: a shared library a
# binary uses nothing from may be dropped by the linker.
use_fixture() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    cp -R "${BATS_TEST_DIRNAME}/$1" "$PROJECT_DIR"
    cd "$PROJECT_DIR"
    bash -c "printf 'mylib\n\n\n' | '$CUP_BIN' add lib" >/dev/null
    bash -c "printf 'hello\n\n' | '$CUP_BIN' add app" >/dev/null
    bash -c "printf 'mylib_test\n2\n' | '$CUP_BIN' add test" >/dev/null
    local ns
    ns="$(sed -n 's/^\(export \)\{0,1\}namespace \([A-Za-z_:]*\) {.*/\2/p' src/libs/mylib/*Mylib.* | head -n 1)"
    sed -i "s/    return 0;/    [[maybe_unused]] const ${ns}::Mylib used;\n    return 0;/" src/tests/mylib_test.cpp
    grep -q "::Mylib used" src/tests/mylib_test.cpp
}

needs_shared() { readelf -d "$1" | grep -q "NEEDED.*$2"; }
is_static() { ! readelf -l "$1" | grep -q INTERP; }

@test "with no link choice a CMake project links as it always did" {
    use_fixture fixture
    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    [ -f build/Debug/src/libs/mylib/libmylib.a ]
    [ ! -f build/Debug/cup-link.cmake ]
    run is_static build/Debug/bin/hello
    [ "$status" -ne 0 ]
}

@test "--libs=dynamic builds shared libs, for that build only" {
    use_fixture fixture
    run "$CUP_BIN" test --libs=dynamic
    [ "$status" -eq 0 ]
    [ -f build/Debug/src/libs/mylib/libmylib.so ]
    needs_shared build/Debug/bin/mylib_test libmylib.so

    # The choice is not remembered: the next plain build is static again.
    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    [ -f build/Debug/src/libs/mylib/libmylib.a ]
    [ ! -f build/Debug/cup-link.cmake ]
}

@test "[link] in cup.toml applies to every build, and an option overrides it" {
    use_fixture fixture-modules
    printf '\n[link]\n  libs = "dynamic"\n' >> cup.toml
    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
    [ -f build/Debug/lib/libmylib.so ]
    [ ! -f build/Debug/lib/libmylib.a ]

    run "$CUP_BIN" build --libs static
    [ "$status" -eq 0 ]
    [ -f build/Debug/lib/libmylib.a ]
}

@test "--apps=static builds executables that need no shared library" {
    use_fixture fixture
    run "$CUP_BIN" run --apps=static hello
    [ "$status" -eq 0 ]
    is_static build/Debug/bin/hello
}

@test "static apps with dynamic libs are refused before anything is built" {
    use_fixture fixture
    run "$CUP_BIN" build --apps=static --libs=dynamic
    [ "$status" -eq 1 ]
    [[ "$output" == *"static apps cannot use dynamic libs"* ]]
    [ ! -d build ]
}

@test "a sanitizer mode refuses static apps" {
    use_fixture fixture
    printf '\n[link]\n  apps = "static"\n  libs = "static"\n' >> cup.toml
    run "$CUP_BIN" test Asan
    [ "$status" -eq 1 ]
    [[ "$output" == *"Asan cannot build static apps: add --apps=dynamic"* ]]
    [ ! -d build ]
}

@test "a sanitizer mode works once static apps are made dynamic" {
    # Alpine's musl GCC ships no sanitizer runtime (see sanitizers.bats).
    echo 'int main() {}' | "${CXX:-c++}" -fsanitize=address,undefined -x c++ - \
        -o "${BATS_TEST_TMPDIR}/probe" 2>/dev/null ||
        skip "this toolchain has no sanitizer runtime"
    use_fixture fixture
    printf '\n[link]\n  apps = "static"\n  libs = "static"\n' >> cup.toml
    run "$CUP_BIN" test Asan --apps=dynamic --libs=dynamic
    [ "$status" -eq 0 ]
    [ -f build/Asan/src/libs/mylib/libmylib.so ]
}

@test "an unknown linkage is refused, on the command line and in cup.toml" {
    use_fixture fixture
    run "$CUP_BIN" build --libs=shared
    [ "$status" -eq 1 ]
    [[ "$output" == *'--libs "shared": want static or dynamic'* ]]

    printf '\n[link]\n  apps = "maybe"\n' >> cup.toml
    run "$CUP_BIN" build
    [ "$status" -eq 1 ]
    [[ "$output" == *'link.apps "maybe"'* ]]
}

@test "a lib pinned STATIC in its CMakeLists is reported, not silently ignored" {
    use_fixture fixture
    sed -i 's/add_library(mylib)/add_library(mylib STATIC)/' src/libs/mylib/CMakeLists.txt
    run "$CUP_BIN" build --libs=dynamic
    [ "$status" -eq 0 ]
    [[ "$output" == *"lib mylib stays static"* ]]
    [ -f build/Debug/src/libs/mylib/libmylib.a ]
}

@test "a Make project switches between shared libs, static apps and the default" {
    use_fixture fixture-make
    run "$CUP_BIN" test --libs=dynamic
    [ "$status" -eq 0 ]
    [ -f build/Debug/lib/libmylib.so ]
    needs_shared build/Debug/bin/mylib_test libmylib.so
    # Found relative to the binary, not to the directory it is run from.
    (cd / && "$PROJECT_DIR/build/Debug/bin/mylib_test")

    run "$CUP_BIN" test --apps=static
    [ "$status" -eq 0 ]
    is_static build/Debug/bin/mylib_test

    run "$CUP_BIN" test
    [ "$status" -eq 0 ]
    run is_static build/Debug/bin/mylib_test
    [ "$status" -ne 0 ]
    run needs_shared build/Debug/bin/mylib_test libmylib.so
    [ "$status" -ne 0 ]

    # `test` builds no app, so finish the build; then nothing is recompiled.
    "$CUP_BIN" build >/dev/null
    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    [[ "$output" != *" -c "* ]]
}

@test "a Makefile that predates the link choice is refused instead of ignoring it" {
    use_fixture fixture-make
    printf 'all:\n\t@true\n' > Makefile
    run "$CUP_BIN" build --libs=dynamic
    [ "$status" -eq 1 ]
    [[ "$output" == *"does not read CUP_LINK_APPS, CUP_LINK_LIBS"* ]]

    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
}

# make_foo builds a tiny system-like library, in both kinds, under $PREFIX.
make_foo() {
    PREFIX="$BATS_TEST_TMPDIR/prefix"
    mkdir -p "$PREFIX/lib"
    echo 'int foo() { return 0; }' > "$PREFIX/foo.cpp"
    "${CXX:-c++}" -fPIC -c "$PREFIX/foo.cpp" -o "$PREFIX/foo.o"
    ar rcs "$PREFIX/lib/libfoo.a" "$PREFIX/foo.o"
    "${CXX:-c++}" -shared -Wl,-soname,libfoo.so "$PREFIX/foo.o" -o "$PREFIX/lib/libfoo.so"
    printf 'int foo();\nint main() { return foo(); }\n' > src/apps/hello/hello.cpp
}

@test "--dependencies picks the kind of a system library, and switches back" {
    use_fixture fixture
    make_foo
    export CMAKE_PREFIX_PATH="$PREFIX"
    sed -i 's/^add_subdirectory(src\/libs)/find_library(FOO_LIBRARY foo REQUIRED)\n&/' CMakeLists.txt
    echo 'target_link_libraries(hello PRIVATE ${FOO_LIBRARY})' >> src/apps/hello/CMakeLists.txt

    run "$CUP_BIN" run
    [ "$status" -eq 0 ]
    needs_shared build/Debug/bin/hello libfoo.so

    run "$CUP_BIN" run --dependencies=static
    [ "$status" -eq 0 ]
    run needs_shared build/Debug/bin/hello libfoo.so
    [ "$status" -ne 0 ]

    # A static app takes the static version without being told to.
    run "$CUP_BIN" run --apps=static
    [ "$status" -eq 0 ]
    is_static build/Debug/bin/hello

    run "$CUP_BIN" run
    [ "$status" -eq 0 ]
    needs_shared build/Debug/bin/hello libfoo.so

    run "$CUP_BIN" build --apps=static --dependencies=dynamic
    [ "$status" -eq 1 ]
    [[ "$output" == *"static apps cannot use dynamic dependencies"* ]]
}

@test "--dependencies picks the kind of one built from source, apart from the libs" {
    use_fixture fixture
    mkdir -p third_party/bar
    echo 'int bar() { return 0; }' > third_party/bar/bar.cpp
    # An old policy version and an option() of its own: what real ones look like.
    cat > third_party/bar/CMakeLists.txt <<'CMAKE'
cmake_minimum_required(VERSION 3.5)
project(bar CXX)
option(BUILD_SHARED_LIBS "shared" OFF)
add_library(bar bar.cpp)
CMAKE
    echo 'add_subdirectory(bar)' > third_party/CMakeLists.txt
    sed -i 's/^add_subdirectory(src\/libs)/add_subdirectory(third_party)\n&/' CMakeLists.txt

    run "$CUP_BIN" build --dependencies=dynamic
    [ "$status" -eq 0 ]
    [ -f build/Debug/third_party/bar/libbar.so ]
    [ -f build/Debug/src/libs/mylib/libmylib.a ]

    "$CUP_BIN" clean >/dev/null
    run "$CUP_BIN" build --libs=dynamic --dependencies=static
    [ "$status" -eq 0 ]
    [ -f build/Debug/third_party/bar/libbar.a ]
    [ -f build/Debug/src/libs/mylib/libmylib.so ]
}

@test "--dependencies picks the kind of what CUP_TP_LIBS links (Make)" {
    use_fixture fixture-make
    make_foo
    mkdir -p third_party
    echo "CUP_TP_LIBS += -L$PREFIX/lib -lfoo" > third_party/third_party.mk

    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    needs_shared build/Debug/bin/hello libfoo.so

    run "$CUP_BIN" run --dependencies=static
    [ "$status" -eq 0 ]
    run needs_shared build/Debug/bin/hello libfoo.so
    [ "$status" -ne 0 ]
}
