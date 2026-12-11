# How to build and release the MAGE packages

This guide is for the person who publishes a MAGE release. It covers the package for each platform, the signing steps that are still manual, and the Flathub submission.

CI (`.github/workflows/build.yml`) builds the DEB, the dmg, the Windows ZIP, and the Windows installer on every push and keeps them as workflow artifacts. CI does not publish a release and does not sign with a real identity, because the project has no certificates yet.

## Prepare the version

1. Set the version in `CMakeLists.txt`, in the line `project(MAGE VERSION 0.1.0 LANGUAGES CXX)`.
2. Add a `<release>` entry for the same version to `packaging/linux/mage.metainfo.xml.in`. The Linux configure step fails without the entry.
3. Commit, then tag the commit `v<version>`.

## Build the macOS dmg

```sh
brew install cmake qt openssl@3
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build -j
cd build && cpack
```

`cpack` writes `build/MAGE-<version>-macos-<arch>.dmg`. During packaging, `packaging/macos/deploy-bundle.sh` copies Qt, `libmariadb`, and OpenSSL into `MAGE.app`, signs the bundle ad hoc, and runs `packaging/macos/verify-bundle.sh`. The verify script fails the build if a binary in the bundle refers to a path outside the bundle, if the signature is invalid, or if `MAGE --version` does not run.

To get the deployed `MAGE.app` without a dmg, run `cmake --install build --prefix <dir>`.

The dmg runs only on the architecture of the build machine. Its minimum macOS version is the highest minimum among the bundled binaries, and the deploy script writes that version to `LSMinimumSystemVersion`. Homebrew builds its libraries for the macOS release of the build machine, so a dmg that you build on macOS 15 needs macOS 15.

CI builds on the `macos-14` runner with Qt 6.11 from qt.io, which runs on macOS 13 and later. OpenSSL still comes from Homebrew there, so the dmg from CI needs macOS 14. To support an older macOS or Intel Macs, build OpenSSL from source for that target and pass `-DOPENSSL_ROOT_DIR=<prefix>`.

`packaging/macos/deploy-bundle.sh` works with a Homebrew Qt and with a Qt from qt.io.

### Sign and notarise the dmg

These steps are not automated and have not been run, because the project has no Developer ID certificate yet. You need an Apple Developer Program membership and a "Developer ID Application" certificate in your keychain.

1. Find the identity.

	```sh
	security find-identity -v -p codesigning
	```

2. Build the dmg with the identity. The deploy script then signs with the hardened runtime and a timestamp, which notarisation requires.

	```sh
	cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qt)" \
	    -DMAGE_CODESIGN_IDENTITY="Developer ID Application: <NAME> (<TEAM_ID>)"
	cmake --build build -j
	cd build && cpack
	```

3. Sign the dmg.

	```sh
	codesign --force --timestamp --sign "Developer ID Application: <NAME> (<TEAM_ID>)" MAGE-<version>-macos-arm64.dmg
	```

4. Store the notarisation credentials in the keychain. You do this once. Create the app-specific password at appleid.apple.com.

	```sh
	xcrun notarytool store-credentials mage-notary --apple-id <APPLE_ID> --team-id <TEAM_ID> --password <APP_SPECIFIC_PASSWORD>
	```

5. Submit the dmg and wait for the result.

	```sh
	xcrun notarytool submit MAGE-<version>-macos-arm64.dmg --keychain-profile mage-notary --wait
	```

	If the status is `Invalid`, read the log: `xcrun notarytool log <SUBMISSION_ID> --keychain-profile mage-notary`.

6. Staple the ticket to the dmg and check the result as Gatekeeper does.

	```sh
	xcrun stapler staple MAGE-<version>-macos-arm64.dmg
	spctl --assess --type open --context context:primary-signature --verbose MAGE-<version>-macos-arm64.dmg
	```

The deploy script signs with `codesign --deep`. If notarisation rejects a nested library, sign the libraries in `MAGE.app/Contents/Frameworks` and `MAGE.app/Contents/PlugIns` one by one with the same options, then sign `MAGE.app` last.

## Build the Windows ZIP and installer

The Windows packaging has not been run on a Windows machine yet. Treat the first run as a test.

You need Visual Studio 2022 with the C++ workload, CMake, Ninja, Git, Qt 6 for MSVC 2022 64-bit, and [NSIS](https://nsis.sourceforge.io) 3. Run the commands in the **x64 Native Tools Command Prompt for VS 2022**. Replace the Qt path with yours.

SQL Server support also needs OpenSSL with MSVC import libraries, which the Win64 OpenSSL installer provides: `winget install ShiningLight.OpenSSL.Dev`. CMake finds it in `C:\Program Files\OpenSSL-Win64` and then builds FreeTDS from its release archive. Without OpenSSL the build still works, without SQL Server; pass `-DMAGE_SQLSERVER=ON` to make a missing OpenSSL an error instead.

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.11.3\msvc2022_64
cmake --build build
cd build
cpack
```

`cpack` writes `MAGE-<version>-windows-x64.zip` and `MAGE-<version>-windows-x64.exe`. Both contain `MAGE.exe`, the Qt DLLs and plugins from `windeployqt`, `libmariadb.dll`, FreeTDS's `sybdb.dll` with the OpenSSL DLLs it loads, and the MSVC runtime DLLs. The installer adds a Start menu entry, an uninstaller, and an entry with the version in **Apps & features**.

To build only one of the two, run `cpack -G ZIP` or `cpack -G NSIS`.

### Sign the Windows packages

These steps are not automated and have not been run, because the project has no code-signing certificate yet. `signtool` is part of the Windows SDK.

1. Build MAGE, then sign `MAGE.exe` before you run `cpack`, so that both packages contain the signed file.

	```bat
	cmake --build build
	signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /n "<CERTIFICATE_SUBJECT_NAME>" build\MAGE.exe
	```

2. Build the packages, then sign the installer.

	```bat
	cd build
	cpack
	signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /n "<CERTIFICATE_SUBJECT_NAME>" MAGE-<version>-windows-x64.exe
	```

3. Check both signatures.

	```bat
	signtool verify /pa /v MAGE.exe
	signtool verify /pa /v MAGE-<version>-windows-x64.exe
	```

If the certificate is on a hardware token or in a cloud HSM, replace `/n "<CERTIFICATE_SUBJECT_NAME>"` with the options of your provider.

## Build the Linux DEB

```sh
MAGE_TEST_MYSQL=host.docker.internal:13306:root:magetest ci/linux/verify-package.sh
```

The script needs Docker and a MySQL server for the tests (see the Tests section of the README). It builds MAGE in an Ubuntu 24.04 container, runs the tests, and writes `build-linux/mage_<version>_<arch>.deb`. Then it installs the DEB in a clean `ubuntu:24.04` container and checks `mage --version`, the library dependencies, the desktop file, the AppStream metainfo, the icons, and the language selection.

The DEB depends on the Qt 6 packages of the distribution and contains only `mage`, its private `libmariadb.so.3`, and the desktop integration files. Build it on the oldest Ubuntu release that you want to support.

To build the DEB without Docker on an Ubuntu 24.04 machine, install the packages listed in `ci/linux/Dockerfile`, then run:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
cd build && cpack
```

## Build the Flatpak

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --install --force-clean --install-deps-from=flathub \
    build-flatpak packaging/flatpak/io.github.narumi_beans.MAGE.yml
flatpak run io.github.narumi_beans.MAGE
```

The Flatpak build has no network access. `flatpak-builder` downloads the sources listed in the manifest first, and CMake receives them through `FETCHCONTENT_SOURCE_DIR_<NAME>`. When `CMakeLists.txt` gains another FetchContent dependency, add a `type: git` source with a `dest` and the matching `-DFETCHCONTENT_SOURCE_DIR_<NAME>` option to the manifest. QtKeychain is the next one.

### Submit MAGE to Flathub

Do these steps once. They have not been run yet.

1. Check the requirements that are still open:
	- The repository `https://github.com/narumi-beans/mage` is public and has the release tag. The application id `io.github.narumi_beans.MAGE` is only valid for that repository.
	- `packaging/linux/mage.metainfo.xml.in` has real screenshots. The file has a placeholder block in a comment. Flathub rejects an application without a screenshot.
2. Copy `packaging/flatpak/io.github.narumi_beans.MAGE.yml` to a working directory. In the copy, replace the `type: dir` source with the release tag:

	```yaml
	      - type: git
	        url: https://github.com/narumi-beans/mage.git
	        tag: v<version>
	        commit: <FULL_COMMIT_HASH_OF_THE_TAG>
	```

3. Build the copy into a repository and run the Flathub linter on the manifest and on the build.

	```sh
	flatpak install --user -y flathub org.flatpak.Builder
	flatpak run org.flatpak.Builder --user --force-clean --install-deps-from=flathub --repo=repo build-flatpak io.github.narumi_beans.MAGE.yml
	flatpak run --command=flatpak-builder-lint org.flatpak.Builder manifest io.github.narumi_beans.MAGE.yml
	flatpak run --command=flatpak-builder-lint org.flatpak.Builder repo repo
	```

4. Fork `https://github.com/flathub/flathub`. Create a branch from the `new-pr` branch, add the manifest copy, and open a pull request against `new-pr`.
5. Answer the review. Reviewers ask about each permission in `finish-args`, and the comments in the manifest give the reasons. Comment `bot, build` on the pull request to get a test build.
6. After the merge, Flathub creates the repository `flathub/io.github.narumi_beans.MAGE`. To publish a new version, open a pull request there that updates `tag` and `commit`.
