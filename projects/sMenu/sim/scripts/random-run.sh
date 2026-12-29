#!/bin/bash
# Presses, taps and drags at random in the simulator, sealed off from this PC:
# no window, no sound, no network, the disk read-only, idle priority.
#
#   scripts/random-run.sh SIM OUT_DIR LAYOUT SEED STEPS [settings lines...]
#   for m in 0 1 2 4 5 6 7 8 9 10; do scripts/random-run.sh ./slaunch-asan /tmp/out $m 1 300; done
#
# SIM should be built with the checkers, outside the source folder:
#   make CXX="g++ -fsanitize=address,undefined -fno-omit-frame-pointer" BUILD=DIR/build TARGET=DIR/slaunch-asan
# The same LAYOUT, SEED and STEPS give the same input again. LAYOUT is ui_mode's
# number. NAV=... runs those steps instead of random ones, and CARD=FOLDER copies
# that folder's contents to the card first (a retroarch/ one). Prints one line and
# exits 1 if the program crashed or a checker spoke up; OUT_DIR has the log.
[ $# -ge 5 ] || { sed -n '2,15p' "$0"; exit 2; }
repo=$(cd "$(dirname "$0")/../../../.." && pwd)
sim=$(realpath "$1"); mkdir -p "$2"; out=$(cd "$2" && pwd); mode=$3 seed=$4 steps=$5; shift 5
label=layout$mode-$seed
run=$(mktemp -d "$out/run-XXXXXX"); trap 'rm -rf -- "$run"' EXIT

nav=${NAV:-....$(python3 - "$seed" "$steps" <<'PY'
import random, sys
r = random.Random(int(sys.argv[1]))
for _ in range(int(sys.argv[2])):
    k = r.random()
    if k < 0.35:      # the hints along the bottom are worth more than their share
        s = '@%d,%d' % (r.randrange(1280), r.choice([694, r.randrange(720), r.randrange(720)]))
    elif k < 0.50:
        s = '@%d,%d:%d,%d' % tuple(r.randrange(v) for v in (1280, 720, 1280, 720))
    else:
        s = r.choice('uuudddllrraaaaabbbxxxyypm[]..')
    print(s, end='')
PY
)}

# A card of its own: what the menu ships with, nothing it has written.
card="$run/sdmc:/slaunch"; mkdir -p "$card/cache" "$card/config/users"
for d in "$repo"/SdOut-qext/slaunch/*; do
    case ${d##*/} in bin|config|cache) ;; *) cp -rL -- "$d" "$card/" ;; esac
done
cp "$repo"/assets/lang/*.txt "$card/lang/"
for u in default 0000000053494D550000000000000001; do
    mkdir -p "$card/config/users/$u"
    { echo "ui_mode=$mode"; echo show_hints=1; for x in "$@"; do echo "$x"; done; } > "$card/config/users/$u/settings.txt"
done
[ -z "$CARD" ] || cp -r -- "$CARD"/. "$run/sdmc:/"
cat > "$run/bus.conf" <<'X'
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
X
cat > "$run/go.sh" <<X
#!/bin/bash
cd '$run'; export ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=print_stacktrace=1
'$sim' --sd '$run' --scale 1 --offline --shot --nav '$nav' > '$run/log' 2>&1; echo "exit \$?" >> '$run/log'
X
chmod +x "$run/go.sh"; mkdir -m 700 "$run/rt"
export SDL_AUDIO_DRIVER=dummy PULSE_SERVER=none PIPEWIRE_REMOTE=none
unset DISPLAY WAYLAND_DISPLAY
chrt --idle 0 ionice -c3 nice -n 19 timeout "${T:-900}" \
    bwrap --ro-bind / / --dev-bind /dev /dev --proc /proc --tmpfs /run --tmpfs /tmp --ro-bind "$repo" "$repo" \
          --ro-bind "$(dirname "$sim")" "$(dirname "$sim")" --bind "$run" "$run" \
          --setenv XDG_RUNTIME_DIR "$run/rt" --unshare-net --unshare-pid --die-with-parent \
    dbus-run-session --config-file="$run/bus.conf" -- \
    kwin_wayland --virtual --width 1280 --height 720 --exit-with-session "$run/go.sh" >/dev/null 2>&1
cp "$run/log" "$out/$label.log" 2>/dev/null || echo "exit none" > "$out/$label.log"
end=$(tail -n 1 "$out/$label.log"); bad=$(grep -c 'runtime error\|AddressSanitizer:' "$out/$label.log")
echo "$label: $end, $bad reports"
[ "$end" = "exit 0" ] && [ "$bad" = 0 ]
