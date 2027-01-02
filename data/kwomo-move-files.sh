#!/bin/sh
# Moves kWomo's settings and last playlist to where the XDG rules put them. Before 0.18.0 both were kept with your skins
# and modules, which stay where they are. Nothing is overwritten. -n says what it would do, and does nothing.
set -eu

dry=
case "${1-}" in
    '') ;;
    -n|--dry-run) dry=1 ;;
    *) echo "usage: kwomo-move-files [-n]"; [ "$1" = -h ] || [ "$1" = --help ] && exit 0; exit 2 ;;
esac
[ -n "${HOME-}" ] || { echo "kwomo-move-files: HOME isn't set" >&2; exit 1; }

# An XDG variable that isn't a full path is to be ignored.
xdg() { case "$1" in /*) echo "$1" ;; *) echo "$2" ;; esac; }
data=${XDG_DATA_HOME:-$HOME/.local/share}/kwomo
config=$(xdg "${XDG_CONFIG_HOME-}" "$HOME/.config")/kwomo
state=$(xdg "${XDG_STATE_HOME-}" "$HOME/.local/state")/kwomo

found=0 left=0
move() {                                         # name, folder it goes to
    [ -f "$data/$1" ] || return 0
    found=1
    if [ -e "$2/$1" ]; then
        echo "Left $data/$1: there's already one at $2/$1" >&2
        left=1
    elif [ "$dry" ]; then
        echo "Would move $data/$1 to $2/$1"
    else
        mkdir -p "$2"
        mv "$data/$1" "$2/$1"
        echo "Moved $data/$1 to $2/$1"
    fi
}
move settings "$config"
move last.xspf "$state"
move last.m3u8 "$state"
[ "$found" = 1 ] || echo "Nothing to move."
exit "$left"
