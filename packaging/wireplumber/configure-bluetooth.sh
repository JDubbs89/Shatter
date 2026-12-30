#!/bin/sh
set -eu

source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
config=${XDG_CONFIG_HOME:-"$HOME/.config"}/wireplumber/wireplumber.conf.d/90-shatter-bluetooth.conf
script=${XDG_DATA_HOME:-"$HOME/.local/share"}/wireplumber/scripts/shatter-bluetooth.lua
mode=${1:-}
case "$mode" in
    auto|enable)
        if ! wireplumber --version 2>/dev/null | grep -Eq 'Linked with libwireplumber 0\.5\.'; then
            [ "$mode" != auto ] || exit 0
            echo "Shatter Bluetooth policy requires WirePlumber 0.5." >&2
            exit 1
        fi
        ;;
    disable) ;;
    *) echo "Usage: $0 auto|enable|disable" >&2; exit 2 ;;
esac

# Check both paths before making changes. Never replace or delete local edits.
# Only the exact original quality-only hook is eligible for migration.
upgrade=false
for target in "$config" "$script"; do
    if [ "$target" = "$script" ] && [ ! -L "$target" ] && [ -f "$target" ] &&
       [ "$(sha256sum < "$target" | cut -d ' ' -f 1)" = a42b68eda056f55575576a5e222e13dce65bf3ebc9fa90603b5414a75b0029a8 ]; then
        upgrade=true
        continue
    fi
    if [ -L "$target" ] || { [ -e "$target" ] &&
        { [ ! -f "$target" ] || ! cmp -s "$source_dir/${target##*/}" "$target"; }; }; then
        echo "Leaving existing Bluetooth policy untouched — check $target" >&2
        [ "$mode" = auto ] && exit 0
        exit 1
    fi
done

if [ "$mode" = disable ]; then
    rm -f -- "$config" "$script"
    echo "Removed Shatter's Bluetooth playback policy."
else
    # Make the script available before publishing the fragment that loads it.
    for target in "$script" "$config"; do
        if [ -e "$target" ] && { [ "$target" != "$script" ] || ! "$upgrade"; }; then continue; fi
        mkdir -p -- "${target%/*}"
        temp=$(mktemp "$target.XXXXXX")
        trap 'rm -f -- "$temp"' EXIT
        cp -- "$source_dir/${target##*/}" "$temp"
        if [ "$target" = "$script" ] && "$upgrade"; then
            mv -fT -- "$temp" "$target"
        else
            ln -- "$temp" "$target"
            rm -f -- "$temp"
        fi
        trap - EXIT
    done
    echo "Enabled Bluetooth playback settings in Shatter. Classic Bluetooth headset microphones are disabled across this user session."
fi
echo "Restart WirePlumber (systemctl --user restart wireplumber) and reconnect Bluetooth devices to apply."
