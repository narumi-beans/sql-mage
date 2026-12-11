# Linux build, test and DEB packaging environment (Ubuntu 24.04, distro Qt 6.4).
# ci/linux/verify-package.sh drives it. To use it by hand:
#   docker build -f ci/linux/Dockerfile -t mage-pkg-build .
#   docker run --rm --add-host=host.docker.internal:host-gateway \
#       -e MAGE_TEST_MYSQL=host.docker.internal:13306:root:magetest mage-pkg-build
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
# git and ca-certificates: CMake FetchContent clones MariaDB Connector/C.
# libssl-dev, libzstd-dev: Connector/C. libsecret-1-dev and Qt D-Bus (in qt6-base-dev): QtKeychain.
# qt6-tools-dev, qt6-l10n-tools: LinguistTools and lrelease. file, dpkg-dev: cpack -G DEB.
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config git ca-certificates file dpkg-dev \
        qt6-base-dev qt6-svg-dev qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools libgl-dev \
        libssl-dev libzstd-dev libsecret-1-dev \
        openssh-client \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build \
    && cd /build && cpack
ENV QT_QPA_PLATFORM=offscreen
CMD ["ctest", "--test-dir", "/build", "--output-on-failure"]
