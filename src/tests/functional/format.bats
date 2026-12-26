#!/usr/bin/env bats
# End-to-end black-box test of `cup format`: the compiled cup binary driving
# the real clang-format. Skipped where clang-format isn't installed, except
# for the test of that very case; the Ubuntu CI image installs it.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

UGLY='int   main( ){return   0;}'

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/demo"
    mkdir -p "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

need_clang_format() {
    command -v clang-format > /dev/null || skip "clang-format is not installed"
}

init_project() {
    printf 'project(demo CXX)\nset(CMAKE_CXX_STANDARD 20)\n' > CMakeLists.txt
    "$CUP_BIN" init
}

@test "format rewrites src/ and leaves third_party/, build/ and dot-directories alone" {
    need_clang_format
    init_project
    mkdir -p src/apps/tool third_party/x build/Debug .hidden
    for f in src/apps/tool/tool.cpp third_party/x/x.cpp build/Debug/gen.cpp .hidden/h.cpp; do
        echo "$UGLY" > "$f"
    done

    run "$CUP_BIN" format
    [ "$status" -eq 0 ]
    [[ "$output" == *"src/apps/tool/tool.cpp"* ]]
    [ "$(cat src/apps/tool/tool.cpp)" = $'int main() {\n    return 0;\n}' ]
    for f in third_party/x/x.cpp build/Debug/gen.cpp .hidden/h.cpp; do
        [ "$(cat "$f")" = "$UGLY" ]
    done
}

@test "format applies a hand-edited .clang-format" {
    need_clang_format
    init_project
    echo "$UGLY" > src/tool.cpp
    sed -i 's/^IndentWidth: 4$/IndentWidth: 7/' .clang-format

    run "$CUP_BIN" format
    [ "$status" -eq 0 ]
    grep -q '^       return 0;$' src/tool.cpp
}

@test "format --check lists unformatted files, changes nothing, and fails" {
    need_clang_format
    init_project
    echo "$UGLY" > src/bad.cpp
    printf 'int x;\n' > src/fine.cpp

    run "$CUP_BIN" format --check
    [ "$status" -ne 0 ]
    [[ "$output" == *"src/bad.cpp"* ]]
    [[ "$output" != *"src/fine.cpp"* ]]
    [ "$(cat src/bad.cpp)" = "$UGLY" ]

    "$CUP_BIN" format
    run "$CUP_BIN" format --check
    [ "$status" -eq 0 ]
}

@test "format without clang-format names the missing tool and changes nothing" {
    init_project
    echo "$UGLY" > src/tool.cpp

    mkdir "${BATS_TEST_TMPDIR}/empty"
    PATH="${BATS_TEST_TMPDIR}/empty" run "$CUP_BIN" format
    [ "$status" -ne 0 ]
    [[ "$output" == *"clang-format not found"* ]]
    [[ "$output" == *"apt install clang-format"* ]]
    [ "$(cat src/tool.cpp)" = "$UGLY" ]
}

@test "what cup add scaffolds is already formatted" {
    need_clang_format
    for std in 17 20; do
        mkdir "p$std"
        cd "p$std"
        printf 'project(demo CXX)\n' > CMakeLists.txt
        "$CUP_BIN" init --std "$std"
        printf 'hello\n\n' | "$CUP_BIN" add app
        # One lib per built-in kind. From the second on, add lib first offers
        # the existing libs, with "new" last: choice number $kind.
        for kind in 1 2 3 4 5; do
            [ "$kind" -eq 1 ] || printf '%s\n' "$kind" > answers
            printf 'lib%s\n%s\nThing\n' "$kind" "$kind" >> answers
            "$CUP_BIN" add lib < answers
            rm answers
        done
        run "$CUP_BIN" format --check
        [ "$status" -eq 0 ]
        cd ..
    done
}
