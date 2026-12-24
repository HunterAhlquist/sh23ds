# Sourced by smoke.sh and tests/ui/capture.sh: screenshot runs side by side, each on its own virtual SD.
# Before sourcing: SD (the main SD's sh23ds folder), OUT (results), JOBS (runs at a time).
#
#   par <name> <function> <args...>   run "function name args..." in the background once a place is free;
#                                     what it prints is kept for par_done
#   sd_for <name>                     make that run's SD, print its folder for LR3DS_SAVE
#   par_done                          wait, print every result in order, fail unless all begin with "ok"

rm -rf "$OUT/sd" "$OUT/res"
mkdir -p "$OUT/sd" "$OUT/res"
PAR_N=100

# the pack's folders are linked, the files (saves, options) copied
sd_for() {
	local save="$OUT/sd/$1" d e
	d="$save/Azahar/sdmc/3ds/sh23ds"
	mkdir -p "$d"
	cp "$SD/../dspfirm.cdc" "$d/.."
	for e in "$SD"/*; do
		case ${e##*/} in debug.txt|textcheck.txt|frame_*|perf.txt|ptlog.txt|stall.txt) continue ;; esac
		if [ -d "$e" ]; then ln -s "$e" "$d/"; else cp "$e" "$d/"; fi
	done
	echo "$save"
}

par() {
	local name=$1 fn=$2
	shift 2
	while [ "$(jobs -r | wc -l)" -ge "$JOBS" ]; do sleep 0.1; done
	PAR_N=$((PAR_N + 1))
	"$fn" "$name" "$@" > "$OUT/res/$PAR_N.$name" &
}

par_done() {
	wait
	local f bad=0
	for f in "$OUT"/res/*; do
		[ -f "$f" ] || continue
		cat "$f"
		head -1 "$f" | grep -q "^ok " || bad=1
	done
	rm -rf "$OUT/sd" "$OUT/res"
	return $bad
}
