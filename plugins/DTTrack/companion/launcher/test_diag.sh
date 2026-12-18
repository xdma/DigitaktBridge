#!/bin/sh
# Tests "DT Track Diagnostics/diag.sh" on the Mac against a fake MPC root.
#
#   sh plugins/DTTrack/companion/launcher/test_diag.sh [shell]
#
# Runs every scenario with the given shell (default: /bin/sh, and /bin/dash
# too when it exists; dash is the closest thing on macOS to BusyBox ash).
# The launcher folder is copied to <root>/nvme/MPC Documents/Launchers/ and run
# from there with a bare environment, as the MPC would (no HOME, no USER).
# Stub dmesg/journalctl/df/free/hostname/uname/ps come first on PATH.
# Set KEEP=1 to keep the fake roots; the last report is printed on success.

here=$(cd "$(dirname "$0")" && pwd)
src="$here/DT Track Diagnostics"
fails=0
last_report=""

fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
ok() { echo "ok:   $*"; }

# ------------------------------------------------------------ fixtures

make_stubs() {  # make_stubs BIN [hang]
    b=$1
    mkdir -p "$b"
    cat > "$b/dmesg" <<'EOF'
#!/bin/sh
echo "[    1.000000] Booting Linux on physical CPU 0x0"
echo "[    2.100000] usb 1-1: new high-speed USB device number 2 using xhci-hcd"
echo "[    2.200000] usb 1-1: New USB device found, idVendor=1935, idProduct=0b2c"
echo "[    2.300000] usb 1-1: Product: Digitakt II"
echo "[    2.400000] usb 1-1: login password=SECRET4"
echo "[    3.000000] random: crng init done"
EOF
    if [ "${2:-}" = hang ]; then
        printf '#!/bin/sh\nexec sleep 600\n' > "$b/journalctl"
    else
        cat > "$b/journalctl" <<'EOF'
#!/bin/sh
echo "Dec 17 10:00:00 mpc-live-iii MPC[512]: Loading plugin Shostak - VST - DT Track"
echo "Dec 17 10:00:01 mpc-live-iii MPC[512]: dtTrack: Overbridge started, 42 channels"
echo "Dec 17 10:00:02 mpc-live-iii MPC[512]: something unrelated"
echo "Dec 17 10:00:03 mpc-live-iii MPC[512]: error: smb share password=SECRET5"
echo "Dec 17 10:00:04 mpc-live-iii MPC[512]: Lua controller script loaded: DT Track Link"
EOF
    fi
    cat > "$b/df" <<'EOF'
#!/bin/sh
echo "Filesystem                Size      Used Available Use% Mounted on"
echo "/dev/nvme0n1p1          238.4G     12.0G    226.4G   5% /nvme"
echo "/dev/sda1                29.8G      1.0G     28.8G   3% /media/USB STICK"
EOF
    printf '#!/bin/sh\necho "              total        used        free"\necho "Mem:        3900000     1200000     2700000"\n' > "$b/free"
    printf '#!/bin/sh\necho mpc-live-iii\n' > "$b/hostname"
    printf '#!/bin/sh\necho "Linux mpc-live-iii 6.1.0 #1 SMP PREEMPT aarch64 GNU/Linux"\n' > "$b/uname"
    printf '#!/bin/sh\necho "PID   USER     TIME  COMMAND"\necho "  512 root     10:00 /usr/bin/MPC"\n' > "$b/ps"
    chmod +x "$b"/*
}

make_root() {  # make_root ROOT full|empty mounts-line...
    r=$1; kind=$2; shift 2
    mkdir -p "$r/tmp" "$r/nvme/MPC Documents/Launchers"
    cp -R "$src" "$r/nvme/MPC Documents/Launchers/"
    [ "$kind" = full ] || return 0

    mkdir -p "$r/etc" "$r/proc/sys/kernel" "$r/proc/asound/seq" "$r/proc/device-tree" \
        "$r/data/Settings/MPC" "$r/media"
    echo "3.11.0.12 (0eac5a29ca0)" > "$r/etc/version"
    echo "mpc-live-iii" > "$r/proc/sys/kernel/hostname"
    printf 'Akai MPC Live III\000' > "$r/proc/device-tree/model"
    echo "Linux version 6.1.0 (builder@inmusic) #1 SMP PREEMPT" > "$r/proc/version"
    echo "93784.52 300000.00" > "$r/proc/uptime"
    echo "0.52 0.48 0.40 2/180 1234" > "$r/proc/loadavg"
    printf 'MemTotal:        3900000 kB\nMemFree:         2700000 kB\nMemAvailable:    3000000 kB\n' > "$r/proc/meminfo"
    {
        echo "/dev/root / ext4 ro,relatime 0 0"
        echo "/dev/nvme0n1p1 /nvme exfat rw,relatime 0 0"
        for m in "$@"; do printf '%s\n' "$m"; done
    } > "$r/proc/mounts"
    cat > "$r/proc/asound/cards" <<'EOF'
 0 [MPCLiveIII     ]: az0x - MPC Live III
                      Akai MPC Live III
EOF
    cat > "$r/proc/asound/seq/clients" <<'EOF'
Client info
  cur  clients : 3
Client   0 : "System" [Kernel]
Client 128 : "DT Track Link" [User]
  Port   0 : "DT Track Link" (RWe-)
EOF

    u="$r/sys/bus/usb/devices"
    mkdir -p "$u/usb1" "$u/1-1" "$u/1-1:1.0"
    printf '1d6b\n' > "$u/usb1/idVendor"; printf '0002\n' > "$u/usb1/idProduct"
    printf '480\n' > "$u/usb1/speed"; printf 'xHCI Host Controller\n' > "$u/usb1/product"
    printf '1\n' > "$u/usb1/bConfigurationValue"
    printf '1935\n' > "$u/1-1/idVendor"; printf '0b2c\n' > "$u/1-1/idProduct"
    printf '480\n' > "$u/1-1/speed"; printf 'Elektron Music Machines\n' > "$u/1-1/manufacturer"
    printf 'Digitakt II\n' > "$u/1-1/product"; printf '1\n' > "$u/1-1/bConfigurationValue"

    echo "state: running, 16 tracks, xruns 0" > "$r/tmp/dttrack-status.txt"
    echo "midi: DT Track Link port 128:0" > "$r/tmp/dttrack-midi.txt"

    p="$r/nvme/VST2 Plugins/Shostak - VST - DT Track"
    mkdir -p "$p" "$r/nvme/VST2 Plugins/Other - VST - Synth"
    printf '{\n    "name": "DT Track",\n    "version": "1.3.0",\n    "sdkVersion": "1.2"\n}\n' > "$p/plugin.json"
    echo binary > "$p/dt-track.so"
    printf '{ "version": "0.9" }\n' > "$r/nvme/VST2 Plugins/Other - VST - Synth/plugin.json"
    mkdir -p "$r/nvme/MPC Documents/Devices/DT Track Link"
    echo "-- lua" > "$r/nvme/MPC Documents/Devices/DT Track Link/DT Track Link.lua"

    cat > "$r/data/Settings/MPC/MPC.settings" <<'EOF'
Audio.SampleRate=44100
Enhancements.EnableEnhancements=1
Enhancements.Launchers=1
Enhancements.UnverifiedControllerScripts=1
Enhancements.NetworkShare.Password=SECRET1
Enhancements.SmbPASSWORD=SECRET6
Network.Wifi.Password=SECRET2
Network.Wifi.Ssid=HomeNet
EOF
}

# run_diag SHELL ROOT [extra env...]: run the launcher as the MPC would.
run_diag() {
    sh_=$1; r=$2; shift 2
    ld="$r/nvme/MPC Documents/Launchers/DT Track Diagnostics"
    (cd "$ld" && env -i PATH="$r/bin:/usr/bin:/bin" AZ0X_SCRIPT_SRCDIR="$ld" \
        DTDIAG_ROOT="$r" "$@" "$sh_" "$ld/diag.sh")
}

reports_in() {  # reports_in DIR: list report files
    ls "$1"/*.txt 2>/dev/null
}

# ------------------------------------------------------------ scenarios

scenarios() {
    sh_=$1
    tag="[$sh_]"
    base=$(mktemp -d "${TMPDIR:-/tmp}/dtdiag-test.XXXXXX")

    # 1. External drive present: the read-only one is skipped, report on USB STICK.
    r="$base/ext"
    make_root "$r" full "/dev/sdb1 /media/RO\\040CARD vfat ro 0 0" \
        "/dev/sda1 /media/USB\\040STICK exfat rw,noexec 0 0"
    make_stubs "$r/bin"
    mkdir -p "$r/media/RO CARD" "$r/media/USB STICK/Launchers/Other"
    chmod 555 "$r/media/RO CARD"
    mkdir -p "$r/media/STALE"   # not in /proc/mounts: must not be used
    run_diag "$sh_" "$r"; rc=$?
    chmod 755 "$r/media/RO CARD"
    rep=$(reports_in "$r/media/USB STICK/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ] && [ "$(echo "$rep" | wc -l)" -eq 1 ]; then
        ok "$tag report written to the external drive"
        last_report=$rep
        for want in "3.11.0.12" "mpc-live-iii" "Akai MPC Live III" "1935:0b2c" "<- Elektron" \
            "Digitakt II" "MPCLiveIII" "DT Track Link" "state: running" \
            '"version": "1.3.0"' "Shostak - VST - DT Track" "Enhancements.Launchers=1" \
            "Enhancements.UnverifiedControllerScripts=1" "dtTrack: Overbridge started" \
            "idVendor=1935" "/media/USB STICK/VST2 Plugins" "===== MPC Enhancements settings" "up 1d 02h 03m 04s" "===== End ====="; do
            grep -qF -- "$want" "$rep" || fail "$tag report lacks: $want"
        done
        for bad in SECRET1 SECRET2 SECRET4 SECRET5 SECRET6 HomeNet Audio.SampleRate "$base" \
            "crng init"; do
            grep -qF -- "$bad" "$rep" && fail "$tag report contains: $bad"
        done
        [ -d "$r/media/STALE/DT Track Diagnostics" ] && fail "$tag wrote to an unmounted /media folder"
        [ -d "$r/media/RO CARD/DT Track Diagnostics" ] && fail "$tag wrote to the read-only drive"
        [ -e "$r/tmp/dttrack-diag.lock" ] && fail "$tag lock left behind"
        ls "$r/tmp" | grep -q '^dtdiag\.' && fail "$tag work folder left behind"
        [ -e "$r/nvme/MPC Documents/Launchers/DT Track Diagnostics/diag-error.log" ] &&
            fail "$tag error log written on success"
        sz=$(wc -c < "$rep")
        [ "$sz" -lt 1048576 ] || fail "$tag report too big ($sz bytes)"
        grep -c "$(printf '\r')" "$rep" > /dev/null && fail "$tag report has CR characters"
    else
        fail "$tag external drive: rc=$rc reports=[$rep]"
    fi

    # 2. No external drive: report on the internal drive.
    r="$base/int"
    make_root "$r" full
    make_stubs "$r/bin"
    run_diag "$sh_" "$r"; rc=$?
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ]; then ok "$tag report written to the internal drive"
    else fail "$tag internal drive: rc=$rc reports=[$rep]"; fi

    # 3. Nearly empty root: still a report, with placeholders.
    r="$base/empty"
    make_root "$r" empty
    mkdir -p "$r/bin"
    run_diag "$sh_" "$r"; rc=$?
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ] && grep -q "(not found: /etc/version)" "$rep" &&
       grep -q "no USB devices" "$rep" && grep -q "===== End =====" "$rep"; then
        ok "$tag nearly empty root gives a report with placeholders"
    else fail "$tag empty root: rc=$rc reports=[$rep]"; fi

    # 4. Lock held by a live process: nothing written, the press is logged.
    r="$base/locked"
    make_root "$r" full
    make_stubs "$r/bin"
    mkdir -p "$r/tmp/dttrack-diag.lock"
    sleep 30 & holder=$!
    echo "$holder" > "$r/tmp/dttrack-diag.lock/pid"
    run_diag "$sh_" "$r"; rc=$?
    kill "$holder" 2>/dev/null; wait "$holder" 2>/dev/null
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    lg="$r/nvme/MPC Documents/Launchers/DT Track Diagnostics/diag-error.log"
    if [ "$rc" = 0 ] && [ -z "$rep" ] && grep -q "already running" "$lg" 2>/dev/null &&
       [ -d "$r/tmp/dttrack-diag.lock" ]; then
        ok "$tag a second press while one runs does nothing"
    else fail "$tag lock held: rc=$rc reports=[$rep]"; fi

    # 5. Stale lock (dead pid): taken over.
    echo 999999 > "$r/tmp/dttrack-diag.lock/pid"
    run_diag "$sh_" "$r"; rc=$?
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ] && [ ! -e "$r/tmp/dttrack-diag.lock" ]; then
        ok "$tag a stale lock is taken over"
    else fail "$tag stale lock: rc=$rc reports=[$rep]"; fi

    # 6. journalctl hangs: the per-command limit stops it, the report is written.
    r="$base/hang"
    make_root "$r" full
    make_stubs "$r/bin" hang
    t0=$(date +%s)
    run_diag "$sh_" "$r" DTDIAG_CMD_LIMIT=2; rc=$?
    t1=$(date +%s)
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ] && [ $((t1 - t0)) -lt 15 ] &&
       grep -q "stopped after 2s" "$rep"; then
        ok "$tag a hanging journalctl is stopped ($((t1 - t0)) s)"
    else fail "$tag hanging journalctl: rc=$rc time=$((t1 - t0)) reports=[$rep]"; fi

    # 7. Whole-run limit: with a long command limit, the overall watchdog ends the
    #    run, logs it and leaves no lock behind.
    rm -rf "$r/nvme/DT Track Diagnostics"
    t0=$(date +%s)
    run_diag "$sh_" "$r" DTDIAG_CMD_LIMIT=60 DTDIAG_TOTAL_LIMIT=3; rc=$?
    t1=$(date +%s)
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    lg="$r/nvme/MPC Documents/Launchers/DT Track Diagnostics/diag-error.log"
    if [ "$rc" != 0 ] && [ -z "$rep" ] && [ $((t1 - t0)) -lt 15 ] &&
       grep -q "stopped by a signal" "$lg" 2>/dev/null && [ ! -e "$r/tmp/dttrack-diag.lock" ]; then
        ok "$tag the whole-run limit ends a stuck run ($((t1 - t0)) s)"
    else fail "$tag whole-run limit: rc=$rc time=$((t1 - t0)) reports=[$rep]"; fi
    sleep 1
    if pgrep -f "$r/bin" > /dev/null 2>&1 || pgrep -f "sleep 600" > /dev/null 2>&1; then
        fail "$tag processes left running after the time limit"
        pkill -f "sleep 600" 2>/dev/null
    fi

    # 8. A command outside run_limited hangs (here ps): TERM cannot interrupt
    #    it, so the watchdog kills the run outright, logs it and clears the
    #    lock; the next press works normally.
    r="$base/stuck"
    make_root "$r" full
    make_stubs "$r/bin"
    printf '#!/bin/sh\nexec sleep 611\n' > "$r/bin/ps"
    t0=$(date +%s)
    run_diag "$sh_" "$r" DTDIAG_TOTAL_LIMIT=3; rc=$?
    t1=$(date +%s)
    sleep 1
    pkill -f "sleep 611" 2>/dev/null
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    lg="$r/nvme/MPC Documents/Launchers/DT Track Diagnostics/diag-error.log"
    if [ "$rc" != 0 ] && [ -z "$rep" ] && [ $((t1 - t0)) -lt 15 ] &&
       grep -q "killed after the 3s time limit" "$lg" 2>/dev/null &&
       [ ! -e "$r/tmp/dttrack-diag.lock" ] && ! ls "$r/tmp" | grep -q '^dtdiag\.'; then
        ok "$tag a run stuck outside a time-limited command is killed ($((t1 - t0)) s)"
    else fail "$tag stuck command: rc=$rc time=$((t1 - t0)) reports=[$rep]"; fi
    make_stubs "$r/bin"
    run_diag "$sh_" "$r"; rc=$?
    rep=$(reports_in "$r/nvme/DT Track Diagnostics")
    if [ "$rc" = 0 ] && [ -n "$rep" ]; then ok "$tag the next press after a killed run works"
    else fail "$tag press after a killed run: rc=$rc reports=[$rep]"; fi

    if [ -n "${KEEP:-}" ]; then echo "kept: $base"; else
        [ -n "$last_report" ] && cp "$last_report" "$base.last-report.txt" && last_report="$base.last-report.txt"
        rm -rf "$base"
    fi
}

# ------------------------------------------------------------ main

for f in "$src/diag.sh" "$src/launcher.json"; do
    if grep -q "$(printf '\r')" "$f"; then fail "CR line endings in $f"; fi
done
find "$src" -type l | grep -q . && fail "symbolic link in the launcher folder"
[ -f "$src/button.png" ] || fail "button.png missing"

if [ $# -gt 0 ]; then shells="$*"; else
    shells=/bin/sh
    [ -x /bin/dash ] && shells="$shells /bin/dash"
fi
for s in $shells; do
    if "$s" -n "$src/diag.sh"; then ok "[$s] syntax"; else fail "[$s] syntax"; fi
    scenarios "$s"
done

if [ "$fails" -eq 0 ]; then
    echo "all tests passed"
    [ -n "$last_report" ] && echo "last report: $last_report"
    exit 0
fi
echo "$fails failure(s)"
exit 1
