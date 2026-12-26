#!/bin/sh
# What CI runs for a change: reads the changed files, one path a line, and
# prints the outputs of ci.yml's `changes` job:
#
#   models=["<model>",...]   the stick models (fw/models/) whose jobs run
#   code=true|false          whether anything but docs changed
#   reference=true|false     whether docs/odi-reference.md changed
#
#   git diff --name-only --no-renames <base> HEAD | sh tools/ci-changes.sh
#   sh tools/ci-changes.sh --all    as if everything changed
#
# Docs are *.md, an img/ under docs/, LICENSE, .gitignore and .git-blame-ignore-revs.
# Anything else is code and runs every model, so a new path does until it is
# listed here; only a model's own directory and its board's files run less.
# Docs that a check reads stay with that check: fw/odi/coverage.md
# (tests/coverage.sh compares it with coverage.tsv, in every odi job) and
# docs/odi-reference.md (the reference job). The lint job always runs: its
# tools/check-shell.sh reads README.md, AGENTS.md and docs/, and
# tools/check-links.py every Markdown file and the doc paths in all others.
set -eu

FW=$(cd "$(dirname "$0")/../fw" && pwd)
case $#:${1:-} in 0: | 1:--all) ;; *) echo "usage: $0 [--all] < changed files" >&2; exit 2 ;; esac

# "<model> <its board>" a line
known=
for conf in "$FW"/models/*/model.conf; do
	m=${conf%/model.conf} m=${m##*/}
	# the names go into JSON as they are; also a glob that matched nothing
	case $m in *[!A-Za-z0-9._-]*) echo "ci-changes: no model, or a bad name: '$m'" >&2; exit 1 ;; esac
	# shellcheck source=../fw/models/model.sh disable=SC2034 # model.sh reads MODEL
	board=$(MODEL=$m; . "$FW/models/model.sh"; echo "$MODEL_BOARD")
	known="$known$m $board
"
done

code=false reference=false picked=' '
all() { code=true; while read -r m _; do picked="$picked$m "; done <<-END
	$known
	END
}
# pick <model or empty> <board or empty>: the models of that name or board;
# all of them when there is none (a deleted model, a board nothing uses).
pick() {
	hit=
	while read -r m b; do
		if [ -n "$m" ] && { [ "$m" = "$1" ] || [ "$b" = "$2" ]; }; then picked="$picked$m " hit=1; fi
	done <<-END
		$known
	END
	if [ -n "$hit" ]; then code=true; else all; fi
}

if [ $# = 1 ]; then
	all
	reference=true
else
	while IFS= read -r f || [ -n "$f" ]; do
		case $f in
		'') ;;
		docs/odi-reference.md) reference=true ;;
		fw/odi/coverage.md) all ;;
		*.md | docs/img/* | docs/*/img/* | LICENSE | .gitignore | .git-blame-ignore-revs) ;;
		fw/models/*/*) m=${f#fw/models/}; pick "${m%%/*}" '' ;;
		fw/odi/src/board_*/*) all ;;
		fw/odi/src/board_*.*) b=${f#fw/odi/src/board_}; pick '' "${b%%.*}" ;;
		*) all ;;
		esac
	done
fi

models=
while read -r m _; do
	case $picked in *" $m "*) [ -z "$m" ] || models="$models${models:+,}\"$m\"" ;; esac
done <<-END
	$known
END
echo "models=[$models]"
echo "code=$code"
echo "reference=$reference"
