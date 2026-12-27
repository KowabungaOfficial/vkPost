#!/usr/bin/env bash
# Checks that libraries need no glibc newer than a version: the release files have to load on Ubuntu 22.04 (glibc 2.35).
# It prints the newest version each library needs.
#
# usage: packaging/check-glibc.sh <newest allowed version, e.g. 2.35> <library>...
set -euo pipefail

allowed="${1:?usage: check-glibc.sh <version> <library>...}"
shift
[ "$#" -gt 0 ] || { echo "no libraries given" >&2; exit 1; }
failed=0
for library in "$@"; do
    needed="$(objdump -T "$library" | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n1)"
    if [ -z "$needed" ]; then
        echo "$library: needs no versioned glibc symbol, that's unexpected" >&2
        failed=1
    elif [ "$(printf '%s\n%s\n' "$needed" "$allowed" | sort -V | tail -n1)" != "$allowed" ]; then
        echo "$library needs glibc $needed, newer than $allowed:" >&2
        objdump -T "$library" | grep -E "GLIBC_$needed( |\)|$)" | sed 's/^/    /' >&2
        failed=1
    else
        echo "$library: glibc $needed"
    fi
done
exit "$failed"
