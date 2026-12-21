---
name: uncrustify
description: Format C++ after editing src/ or tests/, before finishing or committing, or when asked to format.
---

Run from the repo root:

- `bash resources/scripts/uncrustify/format.sh` formats C++ files changed since `master`, including uncommitted ones.
- Add file paths to format only those, or `--check` to only list files needing it (exit 1).

Do not call uncrustify or clang-format directly, or use `--all` unless asked. Format before building and testing. If the script reports uncrustify missing or the wrong version, stop and tell the user.
