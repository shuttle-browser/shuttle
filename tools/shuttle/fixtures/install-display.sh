#!/usr/bin/env bash
# assets/install.sh on Linux: the closing hint fits a machine with and without a display.
. "$(dirname "$0")/lib.sh"
INSTALL=$SCRIPTS/../assets/install.sh
unset DISPLAY WAYLAND_DISPLAY
stub uname 'case $1 in -s) echo Linux ;; -m) echo x86_64 ;; esac'
stub id 'echo 1000'
stub sudo 'exec "$@"'
stub curl 'echo key'
stub apt-get 'exit 0'
stub install 'exit 0'; stub tee 'cat >/dev/null'                        # no writes to /etc
stub chmod 'case "$*" in */etc/*) ;; *) exec /bin/chmod "$@" ;; esac'

SHUTTLE_LAUNCH=no expect 0 bash "$INSTALL"
expect_out "shuttle --headless"
[[ $OUT != *"Start it:"* ]] || { echo "start hint without a display"; failures=$((failures + 1)); }

DISPLAY=:0 SHUTTLE_LAUNCH=no expect 0 bash "$INSTALL"
expect_out "Start it: shuttle"
[[ $OUT != *"--headless"* ]] || { echo "headless hint with a display"; failures=$((failures + 1)); }
done_fixture
