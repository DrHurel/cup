#!/usr/bin/env bats
# Black-box coverage of a template's name.pattern: `cup add` enforces it and
# `cup template list` shows it. No build is needed, only scaffolding.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"
FIXTURE="${BATS_TEST_DIRNAME}/fixture-modules"

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/project"
    cp -R "$FIXTURE" "$PROJECT_DIR"
    cd "$PROJECT_DIR"
}

# declare <kind> <pattern>
declare_pattern() {
    mkdir -p ".cup/templates/$1"
    printf '%s\n' "$2" > ".cup/templates/$1/name.pattern"
}

@test "add refuses a name the template's pattern rejects and creates nothing" {
    declare_pattern class 'C[A-Z][a-z]+'
    cp -R . "${BATS_TEST_TMPDIR}/before"

    # lib name, template kind (blank: class), primary symbol.
    run bash -c "printf 'shapes\n\nShape\n' | '$CUP_BIN' add lib"
    [ "$status" -eq 1 ]
    [[ "$output" == *'"Shape" does not match'*'C[A-Z][a-z]+'* ]]
    diff -r . "${BATS_TEST_TMPDIR}/before"
}

@test "add accepts a name the template's pattern matches" {
    declare_pattern class 'C[A-Z][a-z]+'

    run bash -c "printf 'shapes\n\nCShape\n' | '$CUP_BIN' add lib"
    [ "$status" -eq 0 ]
    [ -f src/libs/shapes/CShape.cppm ]
    [ -f src/libs/shapes/CMakeLists.txt ]
}

@test "add names the template and its invalid pattern and creates nothing" {
    declare_pattern app '([a-z'
    cp -R . "${BATS_TEST_TMPDIR}/before"

    run bash -c "printf 'hello\n\n' | '$CUP_BIN' add app"
    [ "$status" -eq 1 ]
    [[ "$output" == *'"app"'*'([a-z'* ]]
    diff -r . "${BATS_TEST_TMPDIR}/before"
}

@test "template list shows a pattern only for the kinds that declare one" {
    run "$CUP_BIN" template list
    [ "$status" -eq 0 ]
    [[ "$output" != *"name pattern"* ]]

    declare_pattern interface 'I[A-Z]\w*'
    declare_pattern app '[a-z_]+'
    run "$CUP_BIN" template list
    [ "$status" -eq 0 ]
    [ "$(grep -c 'name pattern' <<<"$output")" -eq 2 ]
    grep -qE '^  interface +project +name pattern: I\[A-Z\]\\w\*$' <<<"$output"
    grep -qE '^  app +project +name pattern: \[a-z_\]\+$' <<<"$output"
    grep -qE '^  class +built-in$' <<<"$output"
}
