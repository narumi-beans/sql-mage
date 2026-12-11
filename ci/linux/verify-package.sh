#!/bin/sh
# Builds MAGE in Docker, runs the tests, builds the DEB and checks the DEB in a clean
# ubuntu:24.04 container. CI and people run the same script.
#
#   ci/linux/verify-package.sh [output dir, default build-linux]
#
# Set MAGE_TEST_MYSQL=host:port:user:password to run the database tests. Use the host name
# host.docker.internal for a server that listens on this machine. Without the variable the
# script stops, because the database tests would be skipped. MAGE_SKIP_DB_TESTS=1 allows that.
set -eu

cd "$(dirname "$0")/../.."
out=${1:-build-linux}
image=mage-pkg-build

docker build -f ci/linux/Dockerfile -t "$image" .

if [ -n "${MAGE_TEST_MYSQL:-}" ]; then
    # ctest reports a skipped test binary as passed, so the totals are read from each binary.
    docker run --rm --add-host=host.docker.internal:host-gateway -e MAGE_TEST_MYSQL="$MAGE_TEST_MYSQL" "$image" sh -ec '
        for t in tst_core tst_db tst_e2e; do
            /build/tests/$t > /tmp/$t.log 2>&1 || { cat /tmp/$t.log; exit 1; }
            totals=$(grep "^Totals:" /tmp/$t.log)
            echo "$t: $totals"
            case $totals in (*" 0 failed,"*) ;; (*) cat /tmp/$t.log; exit 1 ;; esac
            # The server is host.docker.internal here, so only the cases that need it on
            # loopback may skip; any other skip means the tests did not really run.
            if grep "^SKIP" /tmp/$t.log | grep -v "only reach.* a server on this machine"; then
                exit 1
            fi
        done'
elif [ -n "${MAGE_SKIP_DB_TESTS:-}" ]; then
    docker run --rm "$image" /build/tests/tst_core
else
    echo "MAGE_TEST_MYSQL is not set. Set it, or set MAGE_SKIP_DB_TESTS=1 to run only tst_core." >&2
    exit 1
fi

mkdir -p "$out"
out=$(cd "$out" && pwd)
rm -f "$out"/mage_*.deb
docker run --rm -v "$out:/out" "$image" sh -c 'cp /build/mage_*.deb /out/'

docker run --rm -v "$out:/pkg:ro" -v "$PWD/ci/linux/check-installed-package.sh:/check.sh:ro" \
    ubuntu:24.04 sh /check.sh

echo "verified: $(ls "$out"/mage_*.deb)"
