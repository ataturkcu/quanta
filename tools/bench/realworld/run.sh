#!/usr/bin/env bash
# Runs each real-world-style workload in its own process and reports its checksum line, wall time and peak RSS.
#   tools/bench/realworld/run.sh ENGINE [runs]      ENGINE is a quanta binary or `node`; the checksums must match between engines.
# The medians of the runs are printed. Each workload is prelude.js + <name>.js joined into one script, so the engine needs no load().
set -uo pipefail
BIN=$1; RUNS=${2:-3}
DIR="$(cd "$(dirname "$0")" && pwd)"
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
case "$(uname)" in Darwin) TIMEFLAG=-l ;; *) TIMEFLAG=-v ;; esac
printf 'name\tcheck\tseconds\tpeak_rss_mb\n'
for w in json vdom text app parse image; do
  cat "$DIR/prelude.js" "$DIR/$w.js" > "$TMP/$w.js"
  ts=(); ms=(); line=""
  for r in $(seq "$RUNS"); do
    line=$(/usr/bin/time $TIMEFLAG "$BIN" "$TMP/$w.js" 2> "$TMP/time" | tail -1)
    case "$(uname)" in
      Darwin) m=$(awk '/maximum resident set size/ {printf "%.1f", $1/1048576}' "$TMP/time"); t=$(awk '/real/ {print $1}' "$TMP/time") ;;
      *) m=$(awk -F: '/Maximum resident/ {printf "%.1f", $2/1024}' "$TMP/time"); t=$(awk -F': ' '/Elapsed/ {n=split($2,a,":"); s=0; for(i=1;i<=n;i++) s=s*60+a[i]; printf "%.2f", s}' "$TMP/time") ;;
    esac
    ts+=("$t"); ms+=("$m")
  done
  med() { printf '%s\n' "$@" | sort -n | awk '{a[NR]=$1} END{print a[int((NR+1)/2)]}'; }
  printf '%s\t%s\t%s\t%s\n' "$w" "$(echo "$line" | cut -d' ' -f2-)" "$(med "${ts[@]}")" "$(med "${ms[@]}")"
done
