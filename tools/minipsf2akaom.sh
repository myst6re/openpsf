#!/usr/bin/env bash
# Converts the .minipsf files of a folder to .akaom files, with akaopack.py from-psf.
#
#   minipsf2akaom.sh [-g ff7|ff8] [-l lib] [-w owa-lib] [-o output-folder] folder
#
#   -g  game (default: ff7)
#   -l  _lib tag of the songs (default: ff7.akaoi or ff8.akaoi)
#   -w  FF7: _lib tag of One-Winged Angel (default: ff7-owa.akaoi)
#   -o  output folder (default: the folder of the .minipsf files)
#
# The _lib paths are relative to the .akaom files: the .akaoi files go in the output folder.
# FF8: the concert-*.akaom songs share their bank in concert.akaoi (akaopack.py share-bank).

set -u

game=ff7
lib=
owa_lib=ff7-owa.akaoi
out=
while getopts "g:l:w:o:h" opt; do
    case $opt in
    g) game=$OPTARG ;;
    l) lib=$OPTARG ;;
    w) owa_lib=$OPTARG ;;
    o) out=$OPTARG ;;
    *) sed -n '2,13s/^# \{0,1\}//p' "$0"; exit 2 ;;
    esac
done
shift $((OPTIND - 1))
if [ $# -ne 1 ] || [ ! -d "$1" ]; then
    sed -n '2,13s/^# \{0,1\}//p' "$0"
    exit 2
fi
case $game in
ff7 | ff8) ;;
*) echo "unknown game: $game (ff7 or ff8)" >&2; exit 2 ;;
esac
in=$1
lib=${lib:-$game.akaoi}
out=${out:-$in}
mkdir -p "$out" || exit 1

akaopack="$(dirname "$0")/akaopack.py"
options=(--game "$game" --lib "$lib")
if [ "$game" = ff7 ]; then
    options+=(--owa-lib "$owa_lib")
fi

ok=0
failed=0
concerts=()
while IFS= read -r -d '' psf; do
    name=$(basename "$psf")
    akaom="$out/${name%.*}.akaom"
    if python3 "$akaopack" from-psf "${options[@]}" -o "$akaom" "$psf" > /dev/null; then
        echo "$name -> $akaom"
        ok=$((ok + 1))
        case $name in
        [Cc]oncert-*) concerts+=("$akaom") ;;
        esac
    else
        echo "FAILED: $name" >&2
        failed=$((failed + 1))
    fi
done < <(find -L "$in" -maxdepth 1 -type f -iname '*.minipsf' -print0 | sort -z)

if [ "$game" = ff8 ] && [ ${#concerts[@]} -ge 2 ]; then
    if python3 "$akaopack" share-bank "$out/concert.akaoi" "${concerts[@]}" > /dev/null; then
        echo "${#concerts[@]} concert songs -> $out/concert.akaoi"
    else
        echo "FAILED: concert.akaoi" >&2
        failed=$((failed + 1))
    fi
fi

echo "$ok converted, $failed failed"
[ "$failed" -eq 0 ]
