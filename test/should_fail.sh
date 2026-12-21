#!/usr/bin/env bash
# Makes one small mistake at a time, in a copy, and checks that Rattle refuses
# it. Needs `rattle-run` on the path.
#
#   bash should_fail.sh [NAME..]     runs all of them, or only these
#
# Each one is a whole proof, so all of them take a while.
set -u
game="$(cd "$(dirname "$0")/../game" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
failed=0

# mistake NAME FILE FROM TO: replaces the only FROM in FILE, and in the file $also.
mistake() {
    local name="$1" file="$2" copy="$work/$1/unbeatable"
    if [ -n "${wanted:-}" ] && [[ " $wanted " != *" $name "* ]]; then return; fi
    mkdir -p "$work/$name" && cp -r "$game" "$copy"
    python3 - "$copy/$file" "$3" "$4" ${also:+"$copy/$also"} <<'PY' || { echo "$name: couldn't make the change"; failed=1; return; }
import sys
path, old, new, *more = sys.argv[1:]
for path in [path, *more]:
    text = open(path, encoding="utf-8").read()
    assert text.count(old) == 1, f"{text.count(old)} matches"
    open(path, "w", encoding="utf-8").write(text.replace(old, new))
PY
    if (cd "$work/$name" && rattle-run --proved --build-only -o out unbeatable) > "$work/$name/log" 2>&1; then
        echo "$name: ACCEPTED, and it should not be"
        failed=1
    elif ! grep -q '^error' "$work/$name/log"; then
        echo "$name: stopped for some other reason"; tail -3 "$work/$name/log"
        failed=1
    else
        echo "$name: refused"
        grep -m1 -A3 -i 'error' "$work/$name/log" | sed 's/^/    /'
    fi
}

# Without a mistake, it has to be accepted. Otherwise a refusal means nothing.
mkdir -p "$work/none" && cp -r "$game" "$work/none/unbeatable"
if (cd "$work/none" && rattle-run --proved --build-only -o out unbeatable) > "$work/none/log" 2>&1; then
    echo "no mistake: accepted"
else
    echo "no mistake: REFUSED, so the rest would mean nothing"; tail -3 "$work/none/log"; exit 1
fi

wanted="$*"
# The program doesn't see one of the diagonals.
mistake diagonal src/main.rt ' || line(8, cells)' ''
# Where you'd win, the program prints that it did.
mistake words src/main.rt 'Outcome::HumanWins => &YOU_WIN' 'Outcome::HumanWins => &I_WIN'
# The columns have seven rows.
mistake rows src/main.rt 'let mut left: u64 = 6;' 'let mut left: u64 = 7;'
# One table entry says another column. It's the change that the page makes.
mistake table src/table.rt ' 1651515595777,' ' 1651515595776,'
# The same, and the proof's own copy of the table has the change too.
also="proofs/Table/T009.antt" mistake both src/table.rt '1651515595777' '1651515595776'
# The claim says that you win.
mistake claim specs/Lib.antt 'opening 0 moves ≢ HumanWins)' 'opening 0 moves ≡ HumanWins)'
# The claim says that every game is over after ten of your moves.
mistake sooner specs/Lib.antt '× (20 < length moves' '× (10 < length moves'
exit $failed
