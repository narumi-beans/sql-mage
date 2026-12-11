#!/bin/sh
# Starts or removes the SSH server used by tests/tst_ssh.cpp.
#   ci/ssh-test-env.sh up    network + build + run (127.0.0.1:12222)
#   ci/ssh-test-env.sh down  removes the sshd container, image and network
# The MySQL container (mage-test-mysql) is joined to the network but never removed.
# Test-only keys are generated once into .ssh-test/ (git-ignored) and reused, so the
# host key entry ssh adds to known_hosts stays valid across rebuilds.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
NET=mage-test-net
MYSQL=mage-test-mysql
SSHD=mage-test-sshd
IMAGE=mage-test-sshd
PORT=12222
KEYS="$ROOT/.ssh-test"

case "${1:-}" in
up)
    mkdir -p "$KEYS"
    [ -f "$KEYS/id_ed25519_test" ] || ssh-keygen -q -t ed25519 -N '' -C mage-test-only -f "$KEYS/id_ed25519_test"
    [ -f "$KEYS/ssh_host_ed25519_key_test" ] || ssh-keygen -q -t ed25519 -N '' -C mage-test-hostkey -f "$KEYS/ssh_host_ed25519_key_test"
    docker network inspect "$NET" >/dev/null 2>&1 || docker network create "$NET" >/dev/null
    if ! docker inspect -f '{{json .NetworkSettings.Networks}}' "$MYSQL" | grep -q "\"$NET\""; then
        docker network connect "$NET" "$MYSQL"
    fi
    docker build -q -t "$IMAGE" -f "$ROOT/ci/sshd/Dockerfile" "$KEYS" >/dev/null
    docker rm -f "$SSHD" >/dev/null 2>&1 || true
    docker run -d --name "$SSHD" --network "$NET" -p "127.0.0.1:$PORT:22" "$IMAGE" >/dev/null
    echo "sshd: 127.0.0.1:$PORT (MySQL inside the network: $MYSQL:3306)"
    echo "MAGE_TEST_SSH=127.0.0.1:$PORT:mage:magepass:$KEYS/id_ed25519_test:$MYSQL:3306"
    ;;
down)
    docker rm -f "$SSHD" >/dev/null 2>&1 || true
    docker image rm "$IMAGE" >/dev/null 2>&1 || true
    if docker network inspect "$NET" >/dev/null 2>&1; then
        docker network disconnect "$NET" "$MYSQL" >/dev/null 2>&1 || true
        docker network rm "$NET" >/dev/null
    fi
    ;;
*)
    echo "usage: $0 up|down" >&2
    exit 2
    ;;
esac
