#!/bin/sh
# Morpheus menu for Linux: double-click > run, or ./morpheus.sh [ROM.zip] in a terminal
me=$(readlink -f "$0"); d=$(dirname "$me")
if [ "$1" = --window ]; then shift; hold=1
elif [ ! -t 0 ] && [ -n "$DISPLAY$WAYLAND_DISPLAY" ] && [ "$1" != --check ]; then    # started from the file manager: open a terminal window
    for t in konsole gnome-terminal ptyxis kgx xfce4-terminal mate-terminal xterm; do
        command -v $t >/dev/null || continue
        case $t in
            gnome-terminal|ptyxis|kgx) exec $t -- "$me" --window "$@" ;;
            xfce4-terminal|mate-terminal) exec $t -x "$me" --window "$@" ;;
            *) exec $t -e "$me" --window "$@" ;;
        esac
    done
fi
if command -v python3 >/dev/null; then python3 "$d/morpheus_menu.py" "$@"; r=$?
else echo "Install Python 3 first, for example: sudo apt install python3"; r=1; fi
if [ -n "$hold" ]; then printf '\nPress Enter to close this window. '; read -r _; fi
exit $r
