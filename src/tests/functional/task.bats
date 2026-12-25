#!/usr/bin/env bats
# Black-box test of `cup task`: tasks declared in cup.toml, run by the real
# shell, and completed by the real shells — a shell that isn't installed skips
# its case.
: "${CUP_BIN:=${BATS_TEST_DIRNAME}/../../../build/Debug/bin/cup}"

setup() {
    PROJECT_DIR="${BATS_TEST_TMPDIR}/proj"
    mkdir -p "$PROJECT_DIR/sub/dir"
    cd "$PROJECT_DIR"
    cat > cup.toml <<'TOML'
name = "demo"
cpp_standard = 17
build_tool = "make"

[[task]]
  name = "show"
  command = "printf '<%s>'"
  description = "print the arguments"

[[task]]
  name = "where"
  command = "pwd"

[[task]]
  name = "fail"
  command = "echo out; echo err >&2; exit 42"

[[task]]
  name = "build"
  command = "echo task-build"
TOML
    # The completion scripts call plain `cup`.
    PATH="$(dirname "$CUP_BIN"):$PATH"
}

@test "task lists every task with its description" {
    run "$CUP_BIN" task
    [ "$status" -eq 0 ]
    [ "${lines[0]}" = "  show   print the arguments" ]
    [ "${lines[1]}" = "  where" ]
    [ "${#lines[@]}" -eq 4 ]
}

@test "task runs from the project root and adds nothing to the output" {
    cd sub/dir
    run "$CUP_BIN" task where
    [ "$status" -eq 0 ]
    [ "$output" = "$(cd "$PROJECT_DIR" && pwd -P)" ]
}

@test "task appends the extra arguments, each kept whole" {
    run "$CUP_BIN" task show --flag "a b" '$(id)' ''
    [ "$status" -eq 0 ]
    [ "$output" = '<--flag><a b><$(id)><>' ]
}

@test "task exits with the command's exit code, its output shown as is" {
    "$CUP_BIN" task fail > stdout 2> stderr || code=$?
    [ "$code" -eq 42 ]
    [ "$(cat stdout)" = "out" ]
    [ "$(cat stderr)" = "err" ]
}

@test "an unknown task lists the available ones and exits 1" {
    run "$CUP_BIN" task nope
    [ "$status" -eq 1 ]
    [[ "$output" == *'no such task "nope" (available: show, where, fail, build)'* ]]
}

@test "a task named like a built-in command leaves that command alone" {
    printf 'all:\n\t@echo real-build\n' > Makefile
    run "$CUP_BIN" task build
    [ "$output" = "task-build" ]
    run "$CUP_BIN" build
    [ "$status" -eq 0 ]
    [[ "$output" == *"real-build"* ]]
    [[ "$output" != *"task-build"* ]]
}

@test "task outside a cup project says so and exits 1" {
    cd "$BATS_TEST_TMPDIR"
    run "$CUP_BIN" task
    [ "$status" -eq 1 ]
    [[ "$output" == *"not inside a cup project"* ]]
}

@test "bash completes the task names, only right after task" {
    source <("$CUP_BIN" completion bash)
    COMP_WORDS=(cup task "")
    COMP_CWORD=2
    _cup
    [ "${COMPREPLY[*]}" = "show where fail build" ]
    COMP_WORDS=(cup task sh)
    _cup
    [ "${COMPREPLY[*]}" = "show" ]
    COMP_WORDS=(cup task show "")
    COMP_CWORD=3
    COMPREPLY=()
    _cup
    [ "${#COMPREPLY[@]}" -eq 0 ]
}

@test "zsh completes the task names" {
    command -v zsh > /dev/null || skip "zsh not installed"
    "$CUP_BIN" completion zsh > _cup
    # compadd only works inside the line editor: print its arguments instead.
    run zsh -fc 'compdef() { : }; compadd() { print -r -- "$@" }
                 source ./_cup; words=(cup task ""); CURRENT=3; _cup'
    [ "$output" = "-- show where fail build" ]
}

@test "fish completes the task names, only right after task" {
    command -v fish > /dev/null || skip "fish not installed"
    "$CUP_BIN" completion fish > cup.fish
    run fish --no-config -c 'source cup.fish; complete -C "cup task "'
    [ "$(sort <<< "$output" | xargs)" = "build fail show where" ]
    for name in build docker init; do
        run fish --no-config -c "source cup.fish; complete -C 'cup task $name '"
        [ -z "$output" ]
    done
    run fish --no-config -c 'source cup.fish; complete -C "cup docker "'
    [ "$(sort <<< "$output" | xargs)" = "build new push" ]
}

@test "PowerShell completes the task names" {
    command -v pwsh > /dev/null || skip "PowerShell not installed"
    "$CUP_BIN" completion powershell > cup.ps1
    run pwsh -NoProfile -Command '. ./cup.ps1
        (TabExpansion2 "cup task " 9).CompletionMatches.CompletionText -join " "
        (TabExpansion2 "cup task sh" 11).CompletionMatches.CompletionText -join " "'
    [ "${lines[0]}" = "show where fail build" ]
    [ "${lines[1]}" = "show" ]
}
