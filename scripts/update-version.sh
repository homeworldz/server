#!/usr/bin/env bash
# Rewrite the VERSION file as 0.<progress>.<yymmddnn>-<channel>. Run it once
# for each push.
#
# During the 0.x cycle the middle field is the sum of the two overall progress
# bars in docs/ROADMAP.md — legacy Firestorm-compatible services plus the modern
# client back end. It is not a percentage of anything and does not need to be:
# it only has to move with real progress. The last field is the local date and a
# counter that starts at 00 each day, so it says how old a build is at a glance
# and still tells two builds of one day apart. It only ever goes up.
#
# The middle field never decreases. Adding roadmap entries lowers a percentage
# without undoing any work, and a version that walks backwards is worse than one
# that is slightly generous, so a smaller sum is kept rather than applied.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
roadmap="$root/docs/ROADMAP.md"
file="$root/VERSION"
channel=
date_stamp=$(date +%y%m%d)

while (($#)); do
  case "$1" in
    --channel) channel=$2; shift 2 ;;
    --date)    date_stamp=$2; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

[[ -f "$roadmap" ]] || { echo "no roadmap at $roadmap" >&2; exit 1; }

# The two overall bars carry class="roadmap-overall-progress"; the per-phase
# rows carry roadmap-phase-progress and must not be counted.
progress=$(awk '
  /roadmap-overall-progress/ { want = 1; next }
  want && match($0, /value="[0-9]+"/) {
    value = substr($0, RSTART + 7, RLENGTH - 8)
    total += value
    found++
    want = 0
  }
  END { if (found < 2) exit 3; print total }
' "$roadmap") || {
  echo "could not read both overall progress bars from $roadmap" >&2
  exit 1
}

build=${date_stamp}00
current_channel=
if [[ -f "$file" ]]; then
  current=$(tr -d '[:space:]' < "$file")
  # 0.<progress>.<yymmddnn>[-channel]
  current_progress=$(printf '%s' "$current" | cut -d. -f2)
  current_build=$(printf '%s' "$current" | cut -d. -f3 | cut -d- -f1)
  current_channel=$(printf '%s' "$current" | cut -s -d- -f2-)
  if [[ "$current_progress" =~ ^[0-9]+$ ]] && ((current_progress > progress)); then
    echo "roadmap sums to $progress, keeping $current_progress: the version does not go backwards"
    progress=$current_progress
  fi
  if [[ "$current_build" =~ ^[0-9]{8}$ ]] && ((current_build >= build)); then
    if [[ "$current_build" == *99 ]]; then
      echo "$current_build is the last build number of its day" >&2
      exit 1
    fi
    build=$((current_build + 1))
  fi
fi

[[ -n "$channel" ]] || channel=$current_channel
version="0.$progress.$build"
[[ -n "$channel" ]] && version="$version-$channel"

printf '%s\n' "$version" > "$file"
echo "$version"
