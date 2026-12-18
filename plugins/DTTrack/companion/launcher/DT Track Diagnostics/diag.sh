#!/bin/sh
# DT Track Diagnostics: an MPC 3.11 launcher.
#
# Pressing the "DT TRACK DIAG" tile in the MPC mode menu runs this script (by
# BusyBox ash, as root, detached from MPC, no arguments). It writes one plain
# text report about the MPC, its USB devices, ALSA, DT Track and the MPC log to
#
#   <first writable USB/SD drive>/DT Track Diagnostics/<YYYY-MM-DD HH-MM-SS>.txt
#
# or, without such a drive, to the same folder on the internal drive. MPC shows
# nothing while it runs (a few seconds); the report file is the only result.
# Problems are logged to diag-error.log next to this script (or /tmp).
#
# The report never contains MPC.settings itself: only its "Enhancements." lines,
# and any line of the report that mentions a password is dropped.
#
# Testing on a computer: DTDIAG_ROOT=<fake root> prefixes every absolute path
# the script reads or writes (see ../test_diag.sh). It is empty on the MPC.
# DTDIAG_TOTAL_LIMIT and DTDIAG_CMD_LIMIT shorten the time limits for tests.
#
# POSIX sh only (BusyBox ash). No set -e: a failing section must not stop the
# report.

R="${DTDIAG_ROOT:-}"
VERSION=1
PATH="$PATH:/usr/sbin:/usr/bin:/sbin:/bin"
export PATH

dir="${AZ0X_SCRIPT_SRCDIR:-$(pwd)}"
lock="$R/tmp/dttrack-diag.lock"
TOTAL_LIMIT="${DTDIAG_TOTAL_LIMIT:-150}"   # seconds for the whole run
CMD_LIMIT="${DTDIAG_CMD_LIMIT:-}"          # tests: override every command's limit
stage="start"
work=""
cp=""
dogpid=""
locked=0

ts=$(date '+%Y-%m-%d %H-%M-%S')

# ---------------------------------------------------------------- helpers

log_error() {
    msg="$(date '+%Y-%m-%d %H:%M:%S') diag.sh v$VERSION: $*"
    if ! { echo "$msg" >> "$dir/diag-error.log"; } 2>/dev/null; then
        echo "$msg" >> "$R/tmp/dttrack-diag-error.log" 2>/dev/null
    fi
}

# watchdog SECS PID: in the background, TERM the process PID after SECS
# seconds. Kill the watchdog (its pid is $!) to cancel it; it then also stops
# its own sleep, so nothing lingers.
watchdog() {
    (
        sp=""
        trap 'kill "$sp" 2>/dev/null; exit 0' TERM
        sleep "$1" &
        sp=$!
        wait "$sp" && kill "$2" 2>/dev/null
    ) &
}

# run_limited SECS OUTFILE CMD...: run an external command with its output in
# OUTFILE, killed after SECS seconds. Never hangs.
run_limited() {
    t=${CMD_LIMIT:-$1}; out=$2; shift 2
    "$@" > "$out" 2>&1 < /dev/null &
    cp=$!
    watchdog "$t" "$cp"
    wp=$!
    wait "$cp"
    rc=$?
    kill "$wp" 2>/dev/null
    wait "$wp" 2>/dev/null
    cp=""
    [ "$rc" -gt 128 ] && echo "(stopped after ${t}s)" >> "$out"
    return "$rc"
}

cleanup() {
    [ -n "$cp" ] && kill "$cp" 2>/dev/null
    [ -n "$dogpid" ] && kill "$dogpid" 2>/dev/null
    [ -n "$work" ] && rm -rf "$work"
    [ "$locked" = 1 ] && rm -rf "$lock"
}

on_signal() {
    log_error "stopped by a signal (time limit ${TOTAL_LIMIT}s?) during: $stage"
    exit 1
}

section() {
    stage=$1
    printf '\n===== %s =====\n' "$1"
}

# show FILE [LINES]: print the first LINES lines of FILE (a full path,
# already prefixed with $R), or a placeholder.
show() {
    if [ -r "$1" ] && [ -f "$1" ]; then
        head -n "${2:-200}" "$1" | cut -c1-300
    else
        echo "(not found: $1)"
    fi
}

# can_write DIR: create DIR and prove a file can be written in it. [ -w ] is
# no use here: root passes it even on a read-only mount.
can_write() {
    mkdir -p "$1" 2>/dev/null || return 1
    probe="$1/.dtdiag-probe.$$"
    { echo ok > "$probe"; } 2>/dev/null || return 1
    rm -f "$probe"
    return 0
}

# Mount points under /media from /proc/mounts, one per line, with the
# kernel's \040 escapes for spaces in labels decoded. Not prefixed with $R.
media_mounts() {
    [ -r "$R/proc/mounts" ] || return 0
    awk '$2 ~ /^\/media\// { print $2 }' "$R/proc/mounts" |
        sed -e 's/\\040/ /g' -e 's/\\011/	/g'
}

# ---------------------------------------------------------------- setup

trap cleanup EXIT
trap on_signal INT TERM HUP

# One run at a time: a second press while a report is being written does
# nothing. The lock is a directory (mkdir is atomic) holding the owner's pid;
# a lock left by a dead process is taken over.
mkdir -p "$R/tmp" 2>/dev/null
if ! mkdir "$lock" 2>/dev/null; then
    old=$(cat "$lock/pid" 2>/dev/null)
    if [ -z "$old" ]; then
        # The owner may have made the lock and not yet written its pid.
        sleep 1
        old=$(cat "$lock/pid" 2>/dev/null)
    fi
    if [ -n "$old" ] && kill -0 "$old" 2>/dev/null; then
        log_error "already running (pid $old); this press was ignored"
        exit 0
    fi
    rm -rf "$lock"
    if ! mkdir "$lock" 2>/dev/null; then
        log_error "cannot create lock $lock"
        exit 1
    fi
fi
locked=1
echo $$ > "$lock/pid"

work=$(mktemp -d "$R/tmp/dtdiag.XXXXXX" 2>/dev/null)
if [ -z "$work" ] || [ ! -d "$work" ]; then
    work="$R/tmp/dtdiag.$$"
    mkdir -p "$work" || { log_error "cannot create work folder $work"; exit 1; }
fi

# Whole-run limit. A trapped TERM only takes effect once the command the
# script is waiting on returns, so if the script is still alive 5 s after it,
# it is killed outright and this watchdog does the cleanup itself.
main=$$
(
    sp=""
    trap 'kill "$sp" 2>/dev/null; exit 0' TERM
    sleep "$TOTAL_LIMIT" &
    sp=$!
    wait "$sp" || exit 0
    kill -TERM "$main" 2>/dev/null || exit 0
    sleep 5 &
    sp=$!
    wait "$sp" || exit 0
    if kill -0 "$main" 2>/dev/null; then
        kill -9 "$main" 2>/dev/null
        log_error "killed after the ${TOTAL_LIMIT}s time limit (a command did not return)"
        rm -rf "$work" "$lock"
    fi
) &
dogpid=$!

# The internal drive: the drive this launcher is on when it is in
# "<drive>/MPC Documents/Launchers/<name>" (or "Force Documents") or in
# "<drive>/Launchers/<name>" off /media; else /nvme (MPC Live III).
case "$dir" in
    */*" Documents/Launchers/"*)
        internal=${dir%/*" Documents/Launchers/"*}
        docs=${dir%/Launchers/*} ;;
    "$R/media/"*)
        internal="$R/nvme" ;;
    */Launchers/*)
        internal=${dir%/Launchers/*} ;;
    *)
        internal="$R/nvme" ;;
esac
[ -n "$internal" ] || internal="$R/nvme"
[ -n "${docs:-}" ] || docs="$internal/MPC Documents"

# Where the report goes: the first mounted drive under /media that takes a
# file, else the internal drive, else /tmp.
outdir=""
mounts=$(media_mounts)
if [ -n "$mounts" ]; then
    while IFS= read -r mp; do
        [ -n "$mp" ] || continue
        [ "$R$mp" = "$internal" ] && continue
        if can_write "$R$mp/DT Track Diagnostics"; then
            outdir="$R$mp/DT Track Diagnostics"
            break
        fi
    done <<EOF
$mounts
EOF
fi
if [ -z "$outdir" ] && can_write "$internal/DT Track Diagnostics"; then
    outdir="$internal/DT Track Diagnostics"
fi
if [ -z "$outdir" ] && can_write "$R/tmp/DT Track Diagnostics"; then
    outdir="$R/tmp/DT Track Diagnostics"
    log_error "no writable drive; report written to /tmp/DT Track Diagnostics"
fi
if [ -z "$outdir" ]; then
    log_error "no writable place for the report"
    exit 1
fi

report="$outdir/$ts.txt"
part="$work/report.txt"

# Drives to look on for plugins and launchers: internal first, then /media.
drives="$internal"
if [ -n "$mounts" ]; then
    while IFS= read -r mp; do
        [ -n "$mp" ] && [ "$R$mp" != "$internal" ] && drives="$drives
$R$mp"
    done <<EOF
$mounts
EOF
fi

# ---------------------------------------------------------------- sections

s_header() {
    echo "DT Track diagnostics report (diag.sh v$VERSION)"
    echo "Written:       $ts"
    echo "Launcher:      $dir"
    echo "Internal drive: $internal"
    echo "Report:        $report"
}

s_date() {
    section "Date"
    date
    date -u
}

s_system() {
    section "MPC version (/etc/version)"
    show "$R/etc/version" 5
    section "Model"
    if [ -r "$R/proc/sys/kernel/hostname" ]; then
        echo "hostname: $(cat "$R/proc/sys/kernel/hostname")"
    else
        echo "hostname: $(hostname 2>&1)"
    fi
    for f in "$R/proc/device-tree/model" "$R/sys/firmware/devicetree/base/model"; do
        if [ -r "$f" ]; then
            echo "device-tree model: $(tr -d '\000' < "$f")"
            break
        fi
    done
    section "uname -a"
    uname -a 2>&1
    show "$R/proc/version" 3
    section "Uptime and load"
    if [ -r "$R/proc/uptime" ]; then
        awk '{ s = int($1); printf "up %dd %02dh %02dm %02ds (%s s)\n",
               s / 86400, (s % 86400) / 3600, (s % 3600) / 60, s % 60, $1 }' "$R/proc/uptime"
    else
        command -v uptime > /dev/null 2>&1 && uptime 2>&1
    fi
    show "$R/proc/loadavg" 1
}

s_memory() {
    section "Memory"
    if [ -z "$R" ] && command -v free > /dev/null 2>&1; then
        free 2>&1
    fi
    show "$R/proc/meminfo" 6
    section "Disks (df)"
    run_limited 10 "$work/df" df -h
    cut -c1-300 "$work/df" | head -n 60
    section "Mounts (/nvme, /data, /media)"
    if [ -r "$R/proc/mounts" ]; then
        awk '$2 ~ /^\/(nvme|data|media)/ || $2 == "/" ' "$R/proc/mounts" | cut -c1-300 | head -n 40
    else
        echo "(not found: $R/proc/mounts)"
    fi
}

s_usb() {
    section "USB devices"
    n=0
    for d in "$R"/sys/bus/usb/devices/*; do
        [ -r "$d/idVendor" ] || continue
        n=$((n + 1))
        v=$(cat "$d/idVendor" 2>/dev/null)
        p=$(cat "$d/idProduct" 2>/dev/null)
        sp=$(cat "$d/speed" 2>/dev/null)
        cfg=$(cat "$d/bConfigurationValue" 2>/dev/null)
        mf=$(cat "$d/manufacturer" 2>/dev/null)
        pr=$(cat "$d/product" 2>/dev/null)
        mark=""
        [ "$v" = "1935" ] && mark="  <- Elektron"
        printf '%-10s %s:%s  %5s Mbps  cfg %-2s %s / %s%s\n' \
            "${d##*/}" "$v" "$p" "${sp:-?}" "${cfg:--}" "${mf:--}" "${pr:--}" "$mark"
    done
    [ "$n" -gt 0 ] || echo "(no USB devices under /sys/bus/usb/devices)"
}

s_alsa() {
    section "ALSA cards (/proc/asound/cards)"
    show "$R/proc/asound/cards" 60
    section "ALSA sequencer clients (/proc/asound/seq/clients)"
    show "$R/proc/asound/seq/clients" 250
}

s_dttrack() {
    for f in "$R/tmp/dttrack-status.txt" "$R/tmp/dttrack-midi.txt"; do
        section "DT Track: ${f##*/}"
        if [ -f "$f" ]; then
            ls -l "$f" 2>&1
            show "$f" 300
        else
            echo "(not found: $f - DT Track has not run since the MPC started?)"
        fi
    done
}

s_plugins() {
    section "VST2 plugins"
    while IFS= read -r drv; do
        [ -n "$drv" ] || continue
        pd="$drv/VST2 Plugins"
        echo "--- $pd"
        if [ ! -d "$pd" ]; then
            echo "(no VST2 Plugins folder)"
            continue
        fi
        found=0
        for p in "$pd"/*; do
            [ -d "$p" ] || continue
            found=1
            echo "${p##*/}"
            if [ -f "$p/plugin.json" ]; then
                grep -iE '"(version|sdkVersion)"' "$p/plugin.json" 2>/dev/null |
                    head -n 3 | sed 's/^[[:space:]]*/    /' | cut -c1-200
            else
                echo "    (no plugin.json)"
            fi
            case "${p##*/}" in
                *"DT Track"*)
                    find "$p" -maxdepth 3 2>/dev/null | sort | head -n 60 |
                        while IFS= read -r x; do ls -ld "$x" 2>&1; done | cut -c1-300
                    if command -v md5sum > /dev/null 2>&1; then
                        find "$p" -maxdepth 3 -type f -name '*.so' 2>/dev/null | head -n 8 |
                            while IFS= read -r x; do md5sum "$x" 2>&1; done
                    fi ;;
            esac
        done
        [ "$found" = 1 ] || echo "(empty)"
    done <<EOF
$drives
EOF
}

# list_tree DIR: the folder and two levels below it, with sizes and dates.
list_tree() {
    echo "--- $1"
    if [ ! -d "$1" ]; then
        echo "(not found)"
        return 0
    fi
    find "$1" -maxdepth 2 2>/dev/null | sort | head -n 120 |
        while IFS= read -r x; do ls -ld "$x" 2>&1; done | cut -c1-300
}

s_folders() {
    section "Controller scripts (MPC Documents/Devices)"
    list_tree "$docs/Devices"
    section "Launchers"
    list_tree "$docs/Launchers"
    while IFS= read -r drv; do
        [ -n "$drv" ] && [ -d "$drv/Launchers" ] && list_tree "$drv/Launchers"
    done <<EOF
$drives
EOF
}

s_settings() {
    section "MPC Enhancements settings (secrets removed)"
    sf="$R/data/Settings/MPC/MPC.settings"
    if [ -r "$sf" ]; then
        # Only lines naming an Enhancements. setting, and none that mention a
        # password anywhere. If the file is not line-based, nothing is shown.
        grep 'Enhancements\.' "$sf" 2>/dev/null | grep -vi 'password' |
            cut -c1-200 | head -n 80
        echo "($(grep -c 'Enhancements\.' "$sf" 2>/dev/null) Enhancements lines in the file before filtering)"
    else
        echo "(not found: $sf)"
    fi
}

s_dmesg() {
    section "Kernel log (dmesg: usb, snd, xhci, Elektron; last 150)"
    run_limited 15 "$work/dmesg" dmesg
    grep -iE 'usb|snd|xhci|elektron|digitakt|digitone|overbridge|audio' "$work/dmesg" |
        tail -n 150 | cut -c1-300
}

s_journal() {
    section "MPC app log (journalctl -u acvs: DT Track, Overbridge, errors, USB; last 200)"
    if ! command -v journalctl > /dev/null 2>&1; then
        echo "(journalctl not available)"
        return 0
    fi
    run_limited 30 "$work/journal" journalctl -u acvs --no-pager -n 5000
    grep -iE 'dt ?track|dttrack|overbridge|elektron|digitakt|digitone|shostak|error|fail|crash|segfault|usb|lua' \
        "$work/journal" | tail -n 200 | cut -c1-300
    section "MPC app log (last 40 lines, unfiltered)"
    tail -n 40 "$work/journal" | cut -c1-300
}

s_procs() {
    section "Processes (MPC app, launchers)"
    ps 2>&1 | grep -iE 'PID|mpc|acvs|az0|systemd-run|diag' | grep -v grep | cut -c1-200 | head -n 30
}

# ---------------------------------------------------------------- run

{
    s_header
    s_date
    s_system
    s_memory
    s_usb
    s_alsa
    s_dttrack
    s_plugins
    s_folders
    s_settings
    s_dmesg
    s_journal
    s_procs
    printf '\n===== End =====\n'
} > "$part" 2>&1

stage="finishing"

# Final pass: show device paths (strip a test root), drop any line that
# mentions a password, cap the size (3000 lines of up to 300 characters).
awk -v r="$R" '{
        if (r != "") while ((i = index($0, r)) > 0)
            $0 = substr($0, 1, i - 1) substr($0, i + length(r))
        print
    }' "$part" | grep -vi 'password' | cut -c1-300 | head -n 3000 > "$work/final.txt"

# Copy with cat, not mv: /tmp to a FAT/exFAT drive is a cross-filesystem move
# that may fail on owner/mode. The rename is then within one folder.
if cat "$work/final.txt" > "$outdir/.$ts.txt.part" 2>/dev/null &&
   mv "$outdir/.$ts.txt.part" "$report" 2>/dev/null; then
    run_limited 20 "$work/sync" sync
else
    log_error "cannot write $report"
    rm -f "$outdir/.$ts.txt.part" 2>/dev/null
    exit 1
fi

exit 0
