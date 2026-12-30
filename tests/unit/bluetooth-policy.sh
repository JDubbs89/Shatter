#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export XDG_CONFIG_HOME="$tmp/test config" XDG_DATA_HOME="$tmp/test data"
export PATH="$tmp:$PATH"
cat > "$tmp/wireplumber" <<'VERSION'
#!/bin/sh
echo "Linked with libwireplumber $VERSION"
VERSION
chmod +x "$tmp/wireplumber"
policy="$root/packaging/wireplumber"
helper="$policy/configure-bluetooth.sh"
conf="$XDG_CONFIG_HOME/wireplumber/wireplumber.conf.d/90-shatter-bluetooth.conf"
script="$XDG_DATA_HOME/wireplumber/scripts/shatter-bluetooth.lua"
VERSION=0.4.17 sh "$helper" auto
test ! -e "$conf"
export VERSION=0.5.19
sh "$helper" auto
sh "$helper" enable
cmp "$conf" "$policy/90-shatter-bluetooth.conf"
cmp "$script" "$policy/shatter-bluetooth.lua"
grep -F 'bluez5.roles = [ a2dp_sink a2dp_source bap_sink bap_source ]' "$conf"
grep -F 'bluetooth.autoswitch-to-headset-profile = false' "$conf"
grep -F 'shatter.playback = required' "$conf"
grep -F 'wants = [ hooks.shatter.bluetooth ]' "$conf"
if command -v spa-json-dump >/dev/null; then spa-json-dump "$conf" >/dev/null; fi
echo '# user change' >>"$conf"
if sh "$helper" disable; then exit 1; fi
sh "$helper" auto
grep -F '# user change' "$conf"
test -f "$script"
cp "$policy/90-shatter-bluetooth.conf" "$conf"
sh "$helper" disable
test ! -e "$conf"
test ! -e "$script"
