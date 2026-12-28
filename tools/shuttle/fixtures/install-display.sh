#!/usr/bin/env bash
# assets/install.sh on Linux without a display: warns before installing, goes on unattended, changes the closing hint.
. "$(dirname "$0")/lib.sh"
INSTALL=$SCRIPTS/../assets/install.sh
LOG=$FIXTURE_TMP/calls; export LOG
unset DISPLAY WAYLAND_DISPLAY
stub uname 'case $1 in -s) echo Linux ;; -m) echo x86_64 ;; -n) echo testhost ;; esac'
stub id 'echo 1000'
stub sudo 'exec "$@"'
stub curl 'echo key'
stub install 'exit 0'; stub tee 'cat >/dev/null'; stub chmod 'case "$*" in */etc/*) ;; *) exec /bin/chmod "$@" ;; esac'   # no writes to /etc
stub apt-get 'echo "apt-get $*" >> "$LOG"'
if PATH=${PATH#*:} command -v shuttle >/dev/null; then echo "skipped: shuttle is installed here"; exit 0; fi

# SHUTTLE_LAUNCH=no: never asks, also when this fixture runs on a terminal
SHUTTLE_LAUNCH=no expect 0 bash "$INSTALL"
expect_out "No display found. Is this a remote server (testhost)?"; expect_out "shuttle --headless"
[[ $OUT == *"No display found"*"Installing shuttle"* ]] || { echo "warning not before the install"; failures=$((failures + 1)); }
[[ $OUT != *"Start it:"* ]] || { echo "start hint without a display"; failures=$((failures + 1)); }
grep -q "install -y -q shuttle" "$LOG" || { echo "unattended install didn't go on"; failures=$((failures + 1)); }

DISPLAY=:0 SHUTTLE_LAUNCH=no expect 0 bash "$INSTALL"
expect_out "Start it: shuttle"
[[ $OUT != *"No display"* ]] || { echo "warning with a display"; failures=$((failures + 1)); }

stub shuttle 'echo "Shuttle 1"'                                         # already installed: an update, no warning
SHUTTLE_LAUNCH=no expect 0 bash "$INSTALL"
[[ $OUT != *"No display found"* ]] || { echo "warning on an update"; failures=$((failures + 1)); }
expect_out "Installed Shuttle 1"

rm "$FIXTURE_TMP/bin/shuttle"                                           # provisioning without HOME
SHUTTLE_LAUNCH=no expect 0 env -u HOME bash "$INSTALL"
expect_out "Installed Shuttle"
done_fixture
