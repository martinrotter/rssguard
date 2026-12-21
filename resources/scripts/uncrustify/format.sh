#!/usr/bin/env bash
# Formats RSS Guard C++ sources with the pinned uncrustify and the repository's uncrustify.cfg.
#
# Usage:
#   format.sh [--check] [--base REF] [FILE...]
#   format.sh [--check] --all
#
# With no FILE, formats C++ files under src/ and tests/ that differ from the merge base with
# master (committed, staged, unstaged and untracked). Third-party code is never touched.
#
#   --check     Change nothing; list files that need formatting and exit with 1 if any do.
#   --all       Use every tracked C++ file under src/ and tests/.
#   --base REF  Compare against REF instead of master.
#
# On Windows the bundled bin/uncrustify.exe is used. Elsewhere install uncrustify
# PINNED_VERSION, or point the UNCRUSTIFY environment variable at it.

set -euo pipefail

readonly PINNED_VERSION="0.84.0"

check=false
all=false
base_ref=""
files=()

while (($# > 0)); do
  case "$1" in
    --check) check=true ;;
    --all) all=true ;;
    --base)
      base_ref="${2:?--base needs a git reference}"
      shift
      ;;
    -h | --help)
      sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    -*)
      echo "Unknown option: $1" >&2
      exit 2
      ;;
    *) files+=("${1//\\//}") ;;
  esac
  shift
done

if $all && ((${#files[@]} > 0)); then
  echo "Use either --all or a list of files, not both." >&2
  exit 2
fi

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# Let the shell spell the path, so it matches the paths resolved below (C:/ versus /c/ on Windows).
repo_root="$(cd "$(git -C "$script_dir" rev-parse --show-toplevel)" && pwd)"

# Resolve the given files before leaving the caller's directory.
relative_files=()
for file in "${files[@]+"${files[@]}"}"; do
  if [[ ! -f "$file" ]]; then
    echo "Not a file: $file" >&2
    exit 2
  fi

  absolute="$(cd "$(dirname "$file")" && pwd)/$(basename "$file")"
  relative_files+=("${absolute#"$repo_root"/}")
done

cd "$repo_root"

if [[ -n "${UNCRUSTIFY:-}" ]]; then
  uncrustify="$UNCRUSTIFY"
else
  case "$(uname -s)" in
    MINGW* | MSYS* | CYGWIN*) uncrustify="$script_dir/bin/uncrustify.exe" ;;
    *) uncrustify="$(command -v uncrustify || true)" ;;
  esac
fi

if [[ -z "$uncrustify" || ! -x "$uncrustify" ]]; then
  echo "uncrustify $PINNED_VERSION was not found. Install it or set UNCRUSTIFY." >&2
  exit 2
fi

version="$("$uncrustify" --version | sed -n 's/^Uncrustify-\([0-9.]*\).*/\1/p')"
if [[ "$version" != "$PINNED_VERSION" ]]; then
  echo "uncrustify $PINNED_VERSION is required, but $uncrustify is version ${version:-unknown}." >&2
  echo "Other versions format differently." >&2
  exit 2
fi

is_formattable() {
  [[ "$1" =~ ^(src|tests)/ && "$1" =~ \.(cpp|h)$ && "$1" != */3rd-party/* && -f "$1" ]]
}

candidates=()
if $all; then
  mapfile -t candidates < <(git ls-files -- src tests)
elif ((${#relative_files[@]} > 0)); then
  candidates=("${relative_files[@]}")
else
  if [[ -z "$base_ref" ]]; then
    if git rev-parse --verify --quiet master >/dev/null; then
      base_ref="master"
    else
      base_ref="origin/master"
    fi
  fi

  merge_base="$(git merge-base HEAD "$base_ref")"
  mapfile -t candidates < <(
    # Ignore permission-only changes, common in Windows checkouts.
    git -c core.fileMode=false diff --name-only --diff-filter=ACMR "$merge_base" -- src tests
    git ls-files --others --exclude-standard -- src tests
  )
fi

selected=()
for file in "${candidates[@]+"${candidates[@]}"}"; do
  if is_formattable "$file"; then
    selected+=("$file")
  elif ((${#relative_files[@]} > 0)); then
    echo "Skipped (third-party or not C++ under src/ or tests/): $file" >&2
  fi
done

if ((${#selected[@]} == 0)); then
  echo "No C++ files to format."
  exit 0
fi

list="$(mktemp)"
trap 'rm -f "$list"' EXIT
printf '%s\n' "${selected[@]}" | sort -u >"$list"

if $check; then
  if "$uncrustify" -c uncrustify.cfg -l CPP -q --check -F "$list"; then
    echo "$(wc -l <"$list" | tr -d ' ') file(s) are formatted."
  else
    echo "Run resources/scripts/uncrustify/format.sh to format the files listed above." >&2
    exit 1
  fi
else
  "$uncrustify" -c uncrustify.cfg -l CPP -q --replace --no-backup -F "$list"
  echo "Formatted $(wc -l <"$list" | tr -d ' ') file(s)."
fi
