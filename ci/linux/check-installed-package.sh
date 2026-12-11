#!/bin/sh
# Runs inside a clean ubuntu:24.04 container with the DEB in /pkg (see verify-package.sh).
# Installs the DEB with apt and fails unless the installed application is complete.
set -eu
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq /pkg/mage_*.deb > /tmp/apt.log 2>&1 || { cat /tmp/apt.log; exit 1; }
echo "ok   apt installed $(dpkg-query -W -f '${Package} ${Version} ${Architecture}' mage)"
echo "     Depends: $(dpkg-query -W -f '${Depends}' mage)"

version=$(mage --version)
case $version in
    ("MAGE "[0-9]*) echo "ok   mage --version prints '$version'" ;;
    (*) echo "FAIL mage --version printed '$version'"; exit 1 ;;
esac

for binary in /usr/bin/mage /usr/lib/mage/libmariadb.so.3 /usr/lib/mage/libsybdb.so.5.1.0; do
    if ldd "$binary" | grep "not found"; then
        echo "FAIL $binary has unresolved libraries"; exit 1
    fi
done
ldd /usr/bin/mage | grep -q "libmariadb.so.3 => /usr/.*lib/mage/libmariadb.so.3" || {
    echo "FAIL mage does not load its own libmariadb:"; ldd /usr/bin/mage | grep mariadb; exit 1; }
echo "ok   ldd resolves every library, libmariadb from /usr/lib/mage"

desktop=$(dpkg -L mage | grep '/usr/share/applications/.*\.desktop$')
metainfo=$(dpkg -L mage | grep '/usr/share/metainfo/.*\.metainfo\.xml$')
app_id=$(basename "$desktop" .desktop)
[ "$(basename "$metainfo" .metainfo.xml)" = "$app_id" ] || { echo "FAIL desktop file and metainfo have different ids"; exit 1; }

apt-get install -y -qq --no-install-recommends desktop-file-utils appstream > /tmp/apt.log 2>&1 || { cat /tmp/apt.log; exit 1; }
desktop-file-validate "$desktop"
echo "ok   desktop-file-validate $desktop"
appstreamcli validate --no-net "$metainfo"
echo "ok   appstreamcli validate $metainfo"

for size in 16 24 32 48 64 128 256 512; do
    icon=/usr/share/icons/hicolor/${size}x${size}/apps/$app_id.png
    [ -s "$icon" ] || { echo "FAIL missing $icon"; exit 1; }
done
echo "ok   hicolor icons for $app_id from 16 to 512 px"
[ -s /usr/share/licenses/mage/LICENSE ] || { echo "FAIL missing /usr/share/licenses/mage/LICENSE"; exit 1; }
echo "ok   licences: $(ls /usr/share/licenses/mage | tr '\n' ' ')"

# --print-language prints the language that MAGE chose and the word "Cancel" from the
# Qt catalogue of that language.
export QT_QPA_PLATFORM=offscreen
while read -r lang expected; do
    actual=$(LANG=$lang LANGUAGE= LC_ALL= mage --print-language 2>/dev/null)
    [ "$actual" = "$expected" ] || { echo "FAIL LANG=$lang: expected '$expected', got '$actual'"; exit 1; }
    echo "ok   LANG=$lang gives '$actual'"
done <<'EOF'
ja_JP.UTF-8 ja キャンセル
en_US.UTF-8 en Cancel
zh_CN.UTF-8 zh_CN 取消
es_ES.UTF-8 es Cancelar
ko_KR.UTF-8 ko 취소
pt_BR.UTF-8 pt_BR Cancelar
EOF

status=0
LANG=es_ES.UTF-8 timeout 5 mage > /tmp/mage.log 2>&1 || status=$?
if [ "$status" -ne 124 ]; then
    echo "FAIL mage exited with status $status within 5 seconds:"; cat /tmp/mage.log; exit 1
fi
echo "ok   mage stays up for 5 seconds on the offscreen platform"
