# Devtools

Helper scripts for building, testing, and packaging the `cup` CLI.

## Usage

- `./devtools/build.sh` — bootstrap-build `cup` (plain `cmake -G Ninja`, since
  there is no `cup` yet to build itself) into `build/cup`
- `./devtools/test.sh` — configure, build and run the full Catch2 suite via
  `ctest` in a separate Debug tree; `build/cup test` does the same thing
  through cup itself once you have a built binary
- `./devtools/clean.sh` — remove the local `build/` tree
- `./devtools/install.sh [dest]` — build.sh, then copy the result onto PATH
  (default `~/.local/bin`) as `cup`, so the installed binary always reflects
  the latest local build
- `./devtools/docker-build.sh [tag]` — build the utility dev image (default tag `cup-dev`) from `docker/Dockerfile`
- `python3 devtools/architecture.py <targets.dot> <output-dir>` — generate the
  architecture page CI publishes, from the sources' module imports and the
  target graph `cmake --graphviz=<targets.dot>` writes; needs Graphviz
- `python3 devtools/site_nav.py <site-dir>` — add the navigation menu to every
  page of the assembled site; a new page is listed in the script's `PAGES`

## Docker utility image

`docker/Dockerfile` is a portable C++23-modules build environment (GCC 15 +
CMake + Ninja, matching CI's floor job). It does **not** copy the project
in — mount your working tree at `/work` and run the scripts against it:

```sh
./devtools/docker-build.sh
docker run --rm -v "$PWD:/work" cup-dev ./devtools/build.sh
docker run --rm -it -v "$PWD:/work" cup-dev            # interactive shell
```

## Built artifact

The local executable is placed in:

```sh
build/cup
```
