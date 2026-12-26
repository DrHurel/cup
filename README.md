# cup

[![CI](https://github.com/DrHurel/cup/actions/workflows/ci.yml/badge.svg)](https://github.com/DrHurel/cup/actions/workflows/ci.yml)
[![Quality Gate Status](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=alert_status)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Coverage](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=coverage)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Maintainability Rating](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=sqale_rating)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Reliability Rating](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=reliability_rating)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Security Rating](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=security_rating)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Bugs](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=bugs)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Code Smells](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=code_smells)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Vulnerabilities](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=vulnerabilities)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Duplicated Lines (%)](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=duplicated_lines_density)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Technical Debt](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=sqale_index)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)
[![Lines of Code](https://sonarcloud.io/api/project_badges/measure?project=DrHurel_cup&metric=ncloc)](https://sonarcloud.io/summary/new_code?id=DrHurel_cup)


`cup` scaffolds and manages C++ projects from a single binary — itself written
in C++23. Pick a standard when you create a project and `cup` scaffolds to
match it: **C++20/23**
projects are built from C++ modules (opt into `import std;` on C++23 — see
[Toolchain requirements](#toolchain-requirements)), while
**C++11/14/17** projects use classic headers. Either way the projects it creates
are *thin* — just source, a build file, and a `cup.toml` marker. All build and
scaffolding logic lives in `cup` itself, so one installed binary manages every
project.

## Build systems

`cup new` asks which build system to scaffold, recorded as `build_tool` in
`cup.toml`:

- **`cmake`** (default) — drives every standard, C++11 through C++23 (headers or
  modules). `cup add` registers each component with `add_subdirectory(...)` in a
  parent `CMakeLists.txt`.
- **`make`** — for the many projects still built with Makefiles. Make cannot
  robustly build C++20/23 modules, so it is offered only for the **headers
  family (C++11/14/17)**. The generated root `Makefile` **discovers** components
  by path (every `.cpp` under `src/libs` becomes an archive; each `src/apps/*`
  and `src/tests/*.cpp` a binary) and generates all its rules from that list.

Because the Make backend discovers components instead of listing them, `cup add`
writes **only files inside the new component's own directory** — it never edits
the root `Makefile`. Adding components on different branches therefore produces
no rebase/merge conflicts in a shared build file. Objects land under
`build/<mode>/obj`, archives under `build/<mode>/lib`, and binaries under
`build/<mode>/bin` — the same `build/<mode>` layout as the CMake backend, so
`cup build|run|test|clean [Debug|Release|Coverage|Asan|Tsan]` work identically either way.

## Supported platforms

- **Precompiled binary** (musl-static, x86-64): works on any Linux distro —
  static linking means no libc/version to match, glibc or musl alike.
- **Building from source**: CI-verified on **Ubuntu 24.04** (the GCC 15
  floor, plus a non-blocking GCC 16 canary), **Fedora 42**, and **Debian
  (sid)** — one job each in `.github/workflows/`, so "supports Fedora" is a
  real CI run, not untested prose. Any distro shipping GCC 15+ / CMake 3.28+
  / Ninja should work the same way even if it isn't in that CI matrix.
- **Windows** (x86-64): cup builds natively with MSYS2's UCRT64 GCC 15+ and
  manages projects there — see [Windows](#windows). CI builds it on every
  non-draft PR (`job-build-windows.yml`, non-blocking while it beds in) and
  uploads a single static `cup.exe` as the `cup-windows-x86_64` artifact; it
  is not attached to tagged releases yet.
- **Architecture**: x86-64 only, precompiled or from source. No ARM64 build
  yet.

## Install

Most people never need a compiler at all — three ways to get a build, all
produced by the same CI (see `.github/workflows/cpp.yml`) and attached to
every [tagged release](https://github.com/DrHurel/cup/releases/latest):

**musl-static binary** (any Linux, x86-64):

```sh
cp cup-linux-x86_64-musl ~/.local/bin/cup
chmod +x ~/.local/bin/cup      # any dir on PATH works
cup completion install         # detects your shell and wires it in (optional)
```

**`.deb` package** (Debian/Ubuntu — apt manages install/upgrade/removal):

```sh
sudo apt install ./cup_*.deb
cup completion install         # optional
```

Every push also builds both as CI artifacts (the `alpine musl-static` and
`build .deb` jobs), for testing a specific commit ahead of a tagged release.

### Building from source

Needs **GCC 15+** (named modules) and **CMake 3.28+** with **Ninja** (CMake's
Makefile generator has no dyndep support for modules — see [Toolchain
requirements](#toolchain-requirements)). Ubuntu 24.04's own archive tops out
at `g++-13`; add the toolchain PPA first, or use an OS that already ships
GCC 15+ (Fedora 42+, any rolling release):

```sh
sudo add-apt-repository -y ppa:ubuntu-toolchain-r/test
sudo apt-get update && sudo apt-get install -y g++-15 ninja-build cmake libcurl4-openssl-dev

./devtools/install.sh          # bootstrap-builds build/cup, then copies it
                                # onto PATH (~/.local/bin by default)
```

The bootstrap build is plain `cmake`/`ninja` because there is no `cup` yet to
build itself. From then on `build/cup build` drives the same cmake/ninja
invocation through cup's own config — see [Devtools
scripts](#devtools-scripts) and `docs/migration-cpp23.md`'s Phase 5.

A portable build environment (GCC 15 + CMake + Ninja, no local toolchain
install needed) is available via Docker:

```sh
./devtools/docker-build.sh
docker run --rm -v "$PWD:/work" cup-dev ./devtools/build.sh
```

### Windows

cup.exe is one self-contained file: it links its C++ runtime statically and
talks HTTP through the OS's own WinHTTP (no curl/OpenSSL). Build it with
[MSYS2](https://www.msys2.org)'s **UCRT64** environment, which ships GCC 15+,
CMake and Ninja:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja

cmake -B build/Release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXE_LINKER_FLAGS=-static
cmake --build build/Release   # -> build/Release/bin/cup.exe
```

Copy `cup.exe` anywhere on `PATH`. Projects it manages need a toolchain on
`PATH` the same way (`cup build` runs `cmake -G Ninja`, then the compiler
CMake finds):

- **MinGW-w64 GCC/Clang** (MSYS2 UCRT64, or any other MinGW distribution)
  works from any shell. A C++23 project's `std::println` needs MinGW's
  `libstdc++exp`; the generated `CMakeLists.txt` links it automatically.
- **MSVC** works from a *Developer* PowerShell/Command Prompt, where `cl` and
  its environment are already set up. cup's `[compiler]` floors guard GCC
  and Clang only, so MSVC builds are not version-checked.
- `cup run` launches `build/<mode>/bin/<app>.exe`.
- The **Make** backend's `Makefile` uses POSIX shell tools (`find`,
  `mkdir -p`), so it needs MSYS2 or Git Bash `make` rather than a bare
  `mingw32-make` from `cmd`.
- Completion: `cup completion powershell | Out-String | Invoke-Expression`
  (add the line to your `$PROFILE` to keep it); bash/zsh/fish completion
  works under MSYS2/Git Bash as on Linux.
- `cup register`'s apt-install offer to run `sudo apt-get` is Linux-only —
  answer no on Windows; the package still goes into the project's Docker
  build image, which is what `cup compiler verify` compiles in.

Not covered on Windows: the pty-driven `ui_test`/`platform_test`/
`interactive_signal_test` suites and the bats functional suite (see
the CMakeLists under `src/tests/`); every other Catch2 suite runs there, with
`process_test` exercising the Windows process layer and
`windows_platform_test` the Windows backend itself.

## Devtools scripts

- `./devtools/build.sh` — bootstrap-build `cup` (plain cmake/ninja) into `build/cup`
- `./devtools/test.sh` — configure, build, and run the Catch2 suite via ctest
- `./devtools/install.sh [dest]` — build.sh, then copy the result onto PATH
  (default `~/.local/bin`) as `cup`
- `./devtools/clean.sh` — remove `build/`
- `./devtools/docker-build.sh` — build the `cup-dev` utility image
- `./devtools/architecture.py` — generate the architecture page CI publishes
  (needs Graphviz)

## Docker build images

cup manages a project's build images under `docker/<image-name>/Dockerfile`, one
directory per image, tracked in the `[docker]` table of `cup.toml`. `cup new`
creates a **default build image** and asks for its base image, offering the tags
of whatever Docker Hub repository you name (e.g. `gcc`, `debian`, `silkeh/clang`).

The default image **updates itself**: when you register or remove an apt
third-party dependency, cup regenerates its Dockerfile to install the matching
system packages on top of the base. `cup compiler verify` builds and compiles the
project in this image, so the verify toolchain always matches the third parties
the project declares.

Images are **versioned by content**. `cup docker build` hashes the Dockerfile and
increments the image's version only when it changed since the last build, tagging
`<name>:<version>` (and `<name>:latest`). `cup docker push` publishes to the
registry stored in `[docker].registry` (prompted and saved on first push):

```sh
cup docker new              # add another image (e.g. a runtime/CI image)
cup docker build            # build all images; bumps versions on change
cup docker push             # tag <registry>/<name>:<version> and push
```

The generated default Dockerfile is a normal project artifact — commit it (and
`cup.toml`) so builds are reproducible for everyone.

## Commands

```
cup new [name]                     create a new C++ project (prompts for name + standard)
cup init [name] [--std N] [--build-tool cmake|make]
                                   turn the current directory's existing project into a cup project
cup add [app|lib|test]             scaffold a target (interactive if no arg)
cup configure [MODE]               generate the CMake build system
cup build [MODE]                   configure + compile
cup rebuild [MODE]                 wipe build/ then compile
cup run [MODE] [app] [-- args]     build then run an app
cup test [MODE]                    build then run the test suite (ctest)
cup retest [MODE]                  wipe build/ then run the test suite
cup format [--check]               format the project's sources with clang-format (--check: only list)
cup clean                          remove the build/ directory
cup compiler                       show the project's minimum compiler versions
cup compiler set <gcc|clang> <v>   change a floor (docker-verified before commit)
cup compiler verify                compile the project in the build image
cup docker new                     scaffold a new build image (prompts name + base)
cup docker build [name]            build image(s); bumps the version on a change
cup docker push [name]             push image(s) to the configured registry
cup register                       register a third-party dependency
cup unregister [name]              remove a third-party dependency
cup link [target] [dep...]         make an app, lib or test depend on a lib or a third-party dependency
cup unlink [target] [dep...]       undo a `cup link`
cup template list                  list library-component templates
cup template new [name]            add a project-local template
cup completion <install|bash|zsh|fish|powershell>  install or print shell completion
cup --version, -v                  print cup's version and the commit it was built from
```

`MODE` is `Debug` (default), `Release`, `Coverage`, `Asan`, or `Tsan`; each
gets its own `build/<MODE>` tree.

## Sanitizers

Two modes build the project with the compiler's sanitizers, so a bug the tests
run into fails them with a report instead of passing unnoticed:

```sh
cup test Asan       # memory errors, leaks and undefined behaviour (AddressSanitizer + UBSan)
cup test Tsan       # data races (ThreadSanitizer)
cup run Asan app    # an app works too
```

They are separate modes because ThreadSanitizer cannot be combined with
AddressSanitizer.

`cup new` also writes `.github/workflows/sanitizers.yml`, a GitHub Actions
workflow that runs the tests in both modes on every pull request and on pushes
to `main` or `master`. It needs no cup on the runner: it calls CMake or Make
directly with cup's flags, using GCC 15 (or the `[compiler]` GCC floor if that is
newer) and the project's apt dependencies. The file is yours to edit or delete;
cup never rewrites it. `cup init` only adds it when it creates the project's
build file. A project that opts into `import std;` has to add
`-DCMAKE_EXPERIMENTAL_CXX_IMPORT_STD=<value>` to its `cmake -B` line, for the
CMake on the runner.

- **Existing projects need no change.** cup passes the flags itself, so the
  modes also work in projects created before they existed or adopted with
  `cup init`. Build through `cup`: a bare `cmake -DCMAKE_BUILD_TYPE=Asan` or
  `make MODE=Asan` gets no sanitizer.
- **Adopted Makefiles** must compile and link with `$(CXXFLAGS_$(MODE))`, or
  handle `MODE=Asan`/`MODE=Tsan` themselves. cup refuses the mode otherwise,
  rather than run an uninstrumented build.
- **Dependencies** built with the project (submodule, CMake download) are
  instrumented too. Prebuilt ones (apt) are not, which can make ThreadSanitizer
  report races that aren't there.
- **Modules projects (C++20/23)**: some undefined-behaviour checks (integer
  overflow, shifts, division by zero, missing `return`) kill the program with
  "Illegal instruction" instead of printing a message, because GCC 15 crashes
  compiling the messages into a module. Run with
  `ASAN_OPTIONS=handle_sigill=1` to get the file and line.
- **Static linking** (`-static`) isn't supported by the sanitizers.
- **Windows** is untested: the sanitizers need runtime libraries that MSYS2's
  GCC may not ship. Alpine's GCC has none.

## Formatting

`cup format` rewrites the project's sources to its `.clang-format` style and
lists the files it changed. `cup format --check` changes nothing: it lists the
unformatted files and exits non-zero if there are any, so CI can call it.

- **Style.** `cup new` and `cup init` write a default `.clang-format` (LLVM-based,
  4-space indent, 100 columns). Edit it freely: cup never overwrites an existing
  one. In an older project that has none, `cup format` writes the default first.
- **Which files.** Every C and C++ source in the project, modules included, except
  under `build*/`, `third_party/`, `extern(al)/`, `vendor/`, `deps/`,
  dot-directories, CMake build trees and nested git repositories (submodules). A
  component in `src/libs/` or `src/apps/` is always formatted, whatever its name.
- **Requires `clang-format`** on `PATH`. cup does not install it; without it,
  `cup format` says how to get it and changes nothing.

## Wiring dependencies

`cup link <target> <dep>...` makes one of the project's apps, libs or tests
depend on something else, by adding a `target_link_libraries` line next to the
target's declaration. Without arguments it prompts.

```sh
cup link json text              # lib json uses lib text
cup link hello json             # app hello uses json, and text through it
cup link hello fmt              # a dependency registered with cup register
cup link json_test GTest::gtest_main  # one specific CMake target
cup unlink hello fmt            # take it out again
```

- **Libs** pass their dependencies on (`PUBLIC`, or `INTERFACE` for a
  header-only lib); apps and tests keep theirs `PRIVATE`. A dependency between
  libs that would close a cycle is refused.
- **Third-party** names stand for the CMake target the dependency usually
  provides: `Name::Name` for a system package (`find_package`), `name` for a
  submodule or a download. When it is called something else, give the target
  itself (`GTest::gtest_main`). `cup unregister` also removes the lines linking
  the dependency.
- **System packages need CMake ≥ 3.24** to be linked from `src/`: cup sets
  `CMAKE_FIND_PACKAGE_TARGETS_GLOBAL` in `third_party/CMakeLists.txt`, which
  older releases ignore.
- **Make** projects have nothing to wire: every app, lib and test already sees
  every lib. A third-party library's linker flags go in `CUP_TP_LIBS`.

cup writes the build side only; the `import` or `#include` is yours to add.

## Adopting an existing project

`cup init`, run from an existing project's root, turns it into a cup project
in place — nothing is moved or rewritten:

```sh
cd my-existing-project
cup init                      # detects the build system, name, and standard
cup add app                   # scaffold into it like any cup project
cup build && cup run
```

- **Detection.** A root `CMakeLists.txt` makes it a CMake project (the name
  comes from its `project()` call; the standard from `CMAKE_CXX_STANDARD`,
  `CXX_STANDARD`, `cxx_std_NN` or `-std=` anywhere in the project's own
  CMakeLists, not in `build*/`, `third_party/`, `extern(al)/`, `vendor/`, `deps/`
  or dot-directories). Otherwise a `Makefile` makes it a Make project
  (standard from `-std=`/`/std:`). The name falls back to the directory name
  made into an identifier (`my-tool` → `my_tool`); anything still unknown is
  prompted for. `[name]`, `--std` and `--build-tool` override detection.
- **CMake.** cup inserts an empty compiler-guard block after `project()` (so
  `cup compiler set` works later) and, where they don't exist yet, creates
  `src/libs` and `src/apps` and `add_subdirectory`s them for `cup add`. An
  existing `src/libs`/`src/apps` is left alone. `cup run` finds an app in
  `build/<mode>/bin/` or, for a CMakeLists that sets no output directory,
  CMake's default `build/<mode>/src/apps/<app>/`.
- **Make.** The `Makefile` is left exactly as is: `cup build`/`cup test` run
  `make MODE=<mode>` / `make MODE=<mode> test`. Since cup's Make backend is
  headers-only, a C++20/23 Makefile project has to come in as
  `--build-tool cmake`.
- **No build file at all.** cup scaffolds the same fresh tree `cup new` does,
  next to whatever files are already there.
- **Style.** A default `.clang-format` is written unless the project already has
  one (see [Formatting](#formatting)). No source is reformatted until you run
  `cup format`.
- **Not claimed.** No `[compiler]` floors and no Docker build image are
  recorded, since cup has never checked the project against either. Add them
  with `cup compiler set` and `cup docker new`. A `.gitignore` that already
  exists is merged (missing entries appended), never overwritten.

## Layout of a created project

```
myproj/
  cup.toml                 project marker (name, cup version, cpp_standard, std_module, [compiler])
  CMakeLists.txt           per-mode build tree, coverage; import std on C++23 if opted in
  .gitignore
  .clang-format            style `cup format` applies; edit it freely
  src/apps/<name>/         executables (one file per app dir)
  src/libs/<name>/         libraries — C++ modules or classic headers per standard
  src/tests/               ctest executables
  .github/workflows/       CI running the tests under Asan and Tsan (sanitizers.yml)
  third_party/             dependencies (created by cup register)
  .cup/templates/<kind>/   optional project-local template overrides / additions
```

Libraries scaffold differently per standard. On C++20/23 a lib is a module: a
primary interface (`<name>.cppm`) re-exports partition files (one per symbol). On
C++11/14/17 a lib is a header/source pair driven by a `<name>.hpp` aggregator.

A component file whose name would match its lib's primary interface ignoring
case is prefixed with the lib name instead: lib `utils`'s default first
component is `utils-Utils.cppm`, not `Utils.cppm`, because `Utils.cppm` and
`utils.cppm` are the same file on a case-insensitive filesystem (Windows,
macOS). The rule applies on every host, so a project scaffolded on Linux
still checks out on Windows.

## Module diagram

`cup` itself is organized as a layered set of C++20 modules. Each box is a
primary module interface under `src/libs/*` (every library sits directly in
`src/libs`, never in a subfolder); arrows point from a module to the modules it
imports. Each one also exports a `Library` class declaring those dependencies.

CI also generates this diagram from the code when it changes on `main`, with the
third-party dependencies and each module's partitions and files: see the
[architecture page](https://drhurel.github.io/cup/architecture/), published next
to the [coverage report](https://drhurel.github.io/cup/).

```mermaid
graph TD
    main["cup (executable)"] --> cmd[cmd]
    cmd --> library[library]
    cmd --> error[error]
    cmd --> project[project]
    cmd --> ui[ui]
    cmd --> scaffold[scaffold]
    cmd --> tmpl[tmpl]
    cmd --> platform[core]
    cmd --> log[logging]

    scaffold --> error
    scaffold --> ui
    scaffold --> platform
    scaffold --> tmpl

    ui --> error
    ui --> platform

    log --> error
    log --> platform
    platform --> error
    posix["posix"] -. "injected by<br/>PosixServices.cpp" .-> platform
    windows["windows"] -. "injected by<br/>WindowsServices.cpp" .-> platform
    project --> error
    tmpl --> error
```

The platform layer is three of those libraries, wired by
dependency injection. `src/libs/core` (module `core`) declares what cup needs
from the OS as a `Services` table (`services.cppm`). `src/libs/posix` and
`src/libs/windows` (modules `posix` and `windows`) are the backends that
implement it. Each backend also owns a *services file* (`PosixServices.cpp`,
`WindowsServices.cpp`) that injects that backend into `core` by defining
`make_platform_services()`. CMake adds exactly one backend directory, with its
services file, for the host (`if(WIN32)` in `src/libs/CMakeLists.txt`).
Nothing else in cup imports a backend or tests `_WIN32`, and tests can swap any
single service (`run_command_func()` etc.).

| Module | Partitions | Purpose |
| --- | --- | --- |
| `library` | — | The `Library` class contract (dependencies, `initialize()`/`finalize()`) and the code that initializes a library graph in dependency order. |
| `error` | `:error`, `:monad` | Error type and monadic `Result`/`Expected`-style helpers used everywhere else. |
| `logging` | `:log` | Structured logging (to `cup.log`) backed by spdlog. |
| `core` | `:services`, `:raw_mode`, `:terminal`, `:net`, `:process`, `:env` | The portable OS-facing API: terminal I/O, HTTP, subprocess execution, and per-user directories. Free of OS headers: every call goes through the `Services` table that a platform backend fills in. |
| `posix` | — | POSIX backend (fork+exec, termios, libcurl). Built only on non-Windows hosts. |
| `windows` | — | Windows backend (CreateProcessW, the console API, WinHTTP). Built only on Windows. |
| `project` | `:config`, `:io` | Reads/writes a project's `cup.toml` and derives on-disk paths from it. |
| `tmpl` | `:corpus`, `:resolve` | Built-in template corpus and template-path resolution for `cup add`/`cup template`. |
| `ui` | `:io`, `:color`, `:prompt`, `:select` | Terminal UI toolkit: colored output, prompts, and interactive selection. |
| `scaffold` | `:naming`, `:std`, `:render`, `:cmake`, `:compiler`, `:releases`, `:dockerhub` | Generates project/component files — naming conventions, CMake, Dockerfiles, compiler/toolchain setup, and GitHub release lookups. |
| `cmd` | `:build`, `:docker`, `:new_project`, `:init`, `:format`, `:add`, `:template_cmd`, `:completion`, `:compiler`, `:thirdparty`, `:link`, `:dispatch` | One partition per CLI subcommand (`cup build`, `cup new`, `cup add`, ...), plus `:dispatch` which routes parsed arguments to them. |

### Runtime flow: `cup new`

Every invocation follows the same shape: `main` hands the raw args to
`cmd`, which logs, dispatches to a subcommand partition, and calls back
into the lower-level modules to do the actual work. `cup new` is the most
representative example since it touches nearly every module in one run:

```mermaid
sequenceDiagram
    actor User
    participant main as main (cmd:dispatch)
    participant ui as ui
    participant scaffold as scaffold
    participant tmpl as tmpl
    participant project as project
    participant platform as core
    participant log as logging

    User->>main: cup new myproj
    main->>log: init()
    log-->>main: ok (or a swallowed warning)
    main->>main: dispatch "new" -> run_new()

    main->>scaffold: validate_ident(name)
    scaffold-->>main: ok

    main->>ui: select_one("build system?")
    main->>ui: select_one("c++ standard?")
    main->>ui: select_one("compiler floors / base image")
    ui-->>main: choices

    main->>project: write_config(root, config)
    project-->>main: cup.toml written
    main->>ui: wrote("cup.toml")

    main->>scaffold: render(root, family, "project", "CMakeLists.txt.tmpl", vars)
    scaffold->>tmpl: resolve("project", "CMakeLists.txt.tmpl")
    tmpl-->>scaffold: template contents
    scaffold-->>main: rendered CMakeLists.txt / .gitignore
    main->>scaffold: write_file(...)

    main->>platform: run_command(root, "git", ["init", "-q"])
    platform-->>main: exit status
    main->>ui: success("done."), next("cd myproj"), ...

    main->>log: user::info(command=new status=ok duration_ms=...)
    main-->>User: exit code
```

## Templates

`cup` ships built-in templates for the component kinds `class`, `interface`,
`enum`, `free-function`, and `templated-class`, plus `app` and `test` — in two
families, `modules` and `headers`, chosen automatically from the project's
standard. A project can add its own kind — or override a built-in — by dropping a
directory of the same shape into `.cup/templates/<kind>/`; `cup template new`
copies a built-in there to start from. A modules library kind needs a
`source.cppm.tmpl` and a `CMakeLists.txt.tmpl`; a headers kind uses
`source.h.tmpl` + `source.cpp.tmpl`. Placeholders use `{{name}}` syntax (`name`,
`filename`, `module`, `symbol`, `namespace`, `module_import`).

## Toolchain requirements

Requirements scale with the standard you pick:

- **C++20/23** named modules need **CMake ≥ 3.28**, using a `module;` +
  `#include <...>` global module fragment for standard-library facilities —
  this is what `cup new`/`cup add` scaffold by default, including for C++23.
- **C++23 with `import std;`** additionally needs **CMake ≥ 3.30** and a
  compiler shipping the std-module manifest (**GCC 15+**), and is opt-in (see
  below) rather than the default: CMake's `import std` support is gated behind
  a version-specific UUID (`CMAKE_EXPERIMENTAL_CXX_IMPORT_STD`) that it
  rotates almost every release and exposes no way to query. When opted in,
  `cup configure`/`cup build` detects the installed CMake and supplies the
  matching value itself, so the committed `CMakeLists.txt` doesn't go stale
  against whichever CMake actually builds it. A CMake release outside cup's
  known table (see `import_std_gate_uuid` in `src/libs/cmd/Build.cpp`)
  fails with a clear error instead of CMake's cryptic `CXX_MODULE_STD` one.
- **C++11/14/17** have no special requirements beyond a conforming compiler.

`import std;` is opt-in, set explicitly per project:

```toml
cpp_standard = 23
std_module = true
```

in `cup.toml` switches `cup add`'s C++23 sources from the default `module;` +
`#include <print>` global module fragment to `import std;`, and raises the
project's requirements to CMake ≥ 3.30 / GCC 15 as above. Leave `std_module`
out (or set it `false`) and every standard, C++23 included, scaffolds without
`import std;` — the same **CMake 3.28 / GCC 14** requirements C++20 modules
have. `cup new` has no prompt for it yet, so opt in by hand; cup's own
`cup.toml` leaves it out (the default), though it separately pins a GCC 15
floor of its own — an unrelated GCC 14 modules limitation, not a `std_module`
requirement; see `docs/migration-cpp23.md`'s Phase 4 note.

On an older toolchain `cup build` stops at CMake's version check — scaffolding
still works everywhere.

## Minimum compiler versions

A project can pin a **minimum GCC and/or Clang version** in the `[compiler]`
table of its `cup.toml`, and the generated root `CMakeLists.txt` enforces it: a
build with an older toolchain stops at a clear `FATAL_ERROR` instead of failing
deep in a compile. `cup new` first asks **which** compilers to pin — GCC, Clang,
or both — then, for each, the version. A compiler you don't pin is simply left
out of `cup.toml` and unenforced. The version picker offers the range from the
standard's baseline up to the newest released compiler:

- The **baseline** (lowest version that can build a standard — C++23 needs GCC
  15 for `import std;`) is a small curated map of stable language facts. It is
  only the *default*: a floor already pinned in `cup.toml` wins, so a C++23
  project with `std_module = false` can sit on GCC 14.
- The **ceiling** is discovered live from the GNU gcc release index and the LLVM
  GitHub releases, so the list never goes stale as new compilers ship. The
  result is cached (~/.cache/cup) for a week and falls back to a bundled default
  when offline, so project creation still works with no network.

When a compiler has a single valid version (e.g. GCC on C++23) it is chosen
without prompting.

```toml
[compiler]
gcc = 15
clang = 17
verify_image = "cup-cxx:latest"   # docker image cup builds in to verify a change
```

Change a floor with `cup compiler set`:

```sh
cup compiler                 # show the current floors and verify image
cup compiler set gcc 14      # lower the GCC floor to 14…
cup compiler verify          # …or just check the project still builds
```

A change is **docker-verified before it is committed**: cup writes the new floor
to `cup.toml` and the CMake guard, then compiles the project inside the project's
build image (source mounted read-only, build kept inside the container). If that
build fails, the change is **cancelled** — `cup.toml` and `CMakeLists.txt` are
restored byte-for-byte, so a floor can never claim more than what compiles.

The verify image is resolved in order: an explicit `--image REF`; the project's
**default build image** (see [Docker build images](#docker-build-images)), rebuilt
first so it carries the current apt dependencies; or a legacy `verify_image` in
`cup.toml`. Use `--no-verify` on `set` to skip the check when none is configured.

Because the default build image already installs the system packages of any
**apt-install** third party (a `find_package(...)` needs its package present at
build time), `cup compiler verify` tests against exactly the third parties the
project declares. Submodule and `cmake-download` dependencies build from source
inside the container and need no image changes.
