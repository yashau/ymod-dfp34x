#!/bin/sh
# Tests of tools/ci-changes.sh, on a scratch tree of made-up models: one and
# two share board b1, three has b2 to itself.
#
#   sh tools/test-ci-changes.sh        (from anywhere)
set -u
unset MODEL

REPO=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "${TMPDIR:-.}/ci-changes.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
fails=0 n=0

mkdir -p "$T/tools" "$T/fw/models/no-conf"
cp "$REPO/tools/ci-changes.sh" "$T/tools/"
cp "$REPO/fw/models/model.sh" "$T/fw/models/"
echo one >"$T/fw/models/default"
model() { mkdir -p "$T/fw/models/$1"; echo "MODEL_BOARD=$2" >"$T/fw/models/$1/model.conf"; }
model one b1
model two b1
model three b2

ALL='["one","three","two"]' # sorted, as the shell's glob
# is <what> <want: models code reference> <got>
is() {
	n=$((n + 1))
	got=$(printf '%s\n' "$3" | tr '\n' ' ')
	want="models=${2%% *} code=$(echo "$2" | cut -d' ' -f2) reference=$(echo "$2" | cut -d' ' -f3) "
	[ "$got" = "$want" ] || { fails=$((fails + 1)); echo "FAIL: $1: '$got', want '$want'" >&2; }
}
# runs <want> <changed file>...
runs() {
	want=$1; shift
	is "$*" "$want" "$(printf '%s\n' "$@" | sh "$T/tools/ci-changes.sh" 2>&1)"
}
none='[] false false'
all="$ALL true false"

# docs only
for f in README.md docs/monitoring.md fw/README.md fw/models/one/notes.md LICENSE .gitignore .git-blame-ignore-revs \
	docs/img/ram.svg docs/models/one/img/ram.svg docs/olts/img/x.png docs/design/img/y.svg; do runs "$none" "$f"; done
runs '[] false true' docs/odi-reference.md
runs '[] false true' README.md docs/odi-reference.md
is "an empty list" "$none" "$(sh "$T/tools/ci-changes.sh" </dev/null 2>&1)"
is "a blank line" "$none" "$(echo | sh "$T/tools/ci-changes.sh" 2>&1)"

# one model's own files
runs '["one"] true false' fw/models/one/model.conf
runs '["three"] true false' fw/models/three/patches/x.patch
runs '["one","two"] true false' fw/models/two/keep fw/models/one/keep fw/models/two/keep
runs '["one"] true true' README.md fw/models/one/keep docs/odi-reference.md
is "no newline at the end" '["one"] true false' \
	"$(printf 'README.md\nfw/models/one/keep' | sh "$T/tools/ci-changes.sh" 2>&1)"

# a board's files
runs '["one","two"] true false' fw/odi/src/board_b1.c
runs '["three"] true false' fw/odi/src/board_b2.h
runs "$all" fw/odi/src/board_b1.c fw/models/three/keep

# everything else
for f in fw/models/default fw/models/model.sh fw/models/deleted/model.conf fw/models/no-conf/keep fw/models/on/keep \
	fw/odi/src/board.h fw/odi/src/board_deleted.c fw/odi/src/board_b1.d/x.c fw/odi/src/board_b1 fw/odi/src/board_b.c \
	fw/odi/src/apply.c fw/odi/coverage.md fw/odi/coverage.tsv fw/build/Dockerfile tools/ci-changes.sh \
	.github/workflows/model.yml docs/models/one/setup.sh docs/x.svg new/path new-file '"fw/models/one/\303\251"'; do
	runs "$all" "$f"
done
runs "$all" fw/models/one/keep fw/odi/src/apply.c
runs "$all" fw/odi/src/apply.c README.md
is "--all" "$ALL true true" "$(sh "$T/tools/ci-changes.sh" --all </dev/null 2>&1)"

# refused, with nothing on stdout: a name JSON can't take as it is, no models
refused() {
	n=$((n + 1))
	if out=$(echo README.md | sh "$T/tools/ci-changes.sh" 2>/dev/null) || [ -n "$out" ]; then
		fails=$((fails + 1)); echo "FAIL: $1: accepted: $out" >&2
	fi
}
model 'a"b' b1
refused "a quote in a model's name"
rm -r "$T/fw/models"/*/
refused "no models"

# this repo's own models
n=$((n + 1))
want=$(cd "$REPO/fw/models" && for d in */model.conf; do printf '"%s",' "${d%/model.conf}"; done)
sh "$REPO/tools/ci-changes.sh" --all | grep -qxF "models=[${want%,}]" ||
	{ fails=$((fails + 1)); echo "FAIL: this repo's models: want $want" >&2; }

echo "ci-changes: $n checks, $fails failed"
[ $fails = 0 ]
