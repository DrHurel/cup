#!/usr/bin/env bats
# Black-box coverage of `cup link` / `cup unlink`: scaffold targets, wire them,
# write sources that use each other, and let the real build say whether the
# wiring holds. Network-independent: the third-party package is a CMake config
# file this suite writes itself.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

use_fixture() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    cp -R "${BATS_TEST_DIRNAME}/$1" "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

add_app() { printf '%s\n\n' "$1" | "$CUP_BIN" add app >/dev/null; }

@test "a modules app linked to a lib that links another builds and runs" {
    use_fixture fixture-modules
    # add lib's answers: name, template kind and symbol (blank = default). With
    # libs already there, the name question is a numbered list: "[new…]" is last.
    printf 'base\n\n\n' | "$CUP_BIN" add lib >/dev/null
    printf '2\nmid\n\n\n' | "$CUP_BIN" add lib >/dev/null
    add_app hello

    printf 'export module base;\nexport int base_value() { return 40; }\n' > src/libs/base/base.cppm
    printf 'export module mid;\nexport import base;\nexport int mid_value() { return base_value() + 2; }\n' \
        > src/libs/mid/mid.cppm
    printf 'import mid;\nint main() { return mid_value() == 42 && base_value() == 40 ? 0 : 1; }\n' \
        > src/apps/hello/hello.cpp

    run "$CUP_BIN" link mid base
    [ "$status" -eq 0 ]
    [[ "$output" == *"import base;"* ]]
    grep -qx 'target_link_libraries(mid PUBLIC base)' src/libs/mid/CMakeLists.txt

    run "$CUP_BIN" link hello mid
    [ "$status" -eq 0 ]
    grep -qx 'target_link_libraries(hello PRIVATE mid)' src/apps/hello/CMakeLists.txt

    run "$CUP_BIN" run
    [ "$status" -eq 0 ]

    run "$CUP_BIN" link base mid
    [ "$status" -eq 1 ]
    [[ "$output" == *"cycle"* ]]
}

@test "a registered system package links into an app, and unregister unwires it" {
    use_fixture fixture
    add_app hello
    mkdir -p "$BATS_TEST_TMPDIR/prefix/lib/cmake/Foo" "$BATS_TEST_TMPDIR/prefix/include"
    echo '#define FOO_OK 0' > "$BATS_TEST_TMPDIR/prefix/include/foo.h"
    cat > "$BATS_TEST_TMPDIR/prefix/lib/cmake/Foo/FooConfig.cmake" <<CMAKE
add_library(Foo::Foo INTERFACE IMPORTED)
set_target_properties(Foo::Foo PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "$BATS_TEST_TMPDIR/prefix/include")
CMAKE
    export CMAKE_PREFIX_PATH="$BATS_TEST_TMPDIR/prefix"
    printf '3\nFoo\n\nn\n' | "$CUP_BIN" register >/dev/null
    printf '#include <foo.h>\nint main() { return FOO_OK; }\n' > src/apps/hello/hello.cpp

    run "$CUP_BIN" link hello Foo
    [ "$status" -eq 0 ]
    grep -qx 'target_link_libraries(hello PRIVATE Foo::Foo)' src/apps/hello/CMakeLists.txt

    run "$CUP_BIN" run
    [ "$status" -eq 0 ]

    run bash -c "printf 'y\n' | '$CUP_BIN' unregister Foo"
    [ "$status" -eq 0 ]
    run grep 'Foo::Foo' src/apps/hello/CMakeLists.txt
    [ "$status" -ne 0 ]
}

@test "unlink takes the line out again" {
    use_fixture fixture
    printf 'base\n\n\n' | "$CUP_BIN" add lib >/dev/null
    add_app hello
    "$CUP_BIN" link hello base

    run "$CUP_BIN" unlink hello base
    [ "$status" -eq 0 ]
    run grep target_link_libraries src/apps/hello/CMakeLists.txt
    [ "$status" -ne 0 ]

    run "$CUP_BIN" unlink hello base
    [ "$status" -eq 1 ]
}

@test "Make: a lib uses another whatever their order, with nothing to wire" {
    use_fixture fixture-make
    # "zeta" needs "alpha", which the link line lists first.
    mkdir -p src/libs/alpha src/libs/zeta src/apps/hello
    echo 'int alpha();' > src/libs/alpha/alpha.hpp
    printf '#include "alpha.hpp"\nint alpha() { return 0; }\n' > src/libs/alpha/alpha.cpp
    echo 'int zeta();' > src/libs/zeta/zeta.hpp
    printf '#include "zeta.hpp"\n#include "alpha.hpp"\nint zeta() { return alpha(); }\n' > src/libs/zeta/zeta.cpp
    printf '#include "zeta.hpp"\nint main() { return zeta(); }\n' > src/apps/hello/hello.cpp

    run "$CUP_BIN" link zeta alpha
    [ "$status" -eq 0 ]
    [[ "$output" == *"nothing to wire"* ]]

    run "$CUP_BIN" run
    [ "$status" -eq 0 ]
}
