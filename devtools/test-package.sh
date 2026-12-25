#!/usr/bin/env sh
set -eu
# Installs a built package in clean distro containers and smoke-tests the
# installed cup, the way a user who downloaded it would:
#
#   ./devtools/test-package.sh <cup_X.Y.Z_amd64.deb | static binary> <image>...
#
# A .deb goes through `apt-get install`, so its Depends: is resolved from the
# image's own archive -- unlike in the CI image that built it, where every
# dependency is already present. Anything else is taken for the static binary
# and copied onto PATH. EXPECTED_VERSION, when set, is what `cup --version`
# must print. Run by job-test-packages.yml; needs docker.
if [ $# -lt 2 ]; then
    echo "usage: $0 <package> <image>..." >&2
    exit 2
fi
package="$(realpath "$1")"
shift

for image in "$@"; do
    echo "==> $(basename "$package") on $image"
    docker run --rm -i \
        -v "$package:/package/$(basename "$package"):ro" \
        -e PACKAGE="/package/$(basename "$package")" \
        -e EXPECTED_VERSION="${EXPECTED_VERSION:-}" \
        "$image" sh -eu <<'CONTAINER'
case "$PACKAGE" in
    *.deb)
        export DEBIAN_FRONTEND=noninteractive
        apt-get update -qq
        # The apt output only matters when the install fails.
        apt-get install -y "$PACKAGE" > /tmp/apt.log 2>&1 || { cat /tmp/apt.log; exit 1; }
        test "$(command -v cup)" = /usr/bin/cup
        test -s /usr/share/doc/cup/copyright
        ;;
    *)
        cp "$PACKAGE" /usr/local/bin/cup
        chmod +x /usr/local/bin/cup
        ;;
esac

version="$(cup --version)"
echo "$version"
if [ -n "$EXPECTED_VERSION" ] && [ "$version" != "$EXPECTED_VERSION" ]; then
    echo "ERROR: expected '$EXPECTED_VERSION'" >&2
    exit 1
fi
cup --help > /dev/null

# Scaffolding needs no compiler, and exercises the embedded templates.
mkdir /tmp/demo
cd /tmp/demo
cup init demo --std 17 --build-tool make < /dev/null
test -f cup.toml
test -f Makefile

case "$PACKAGE" in
    *.deb)
        apt-get remove -y cup > /dev/null 2>&1
        test ! -e /usr/bin/cup
        ;;
esac
CONTAINER
done
