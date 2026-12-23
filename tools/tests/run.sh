#!/bin/sh
# Run every test here (after `make` and `make desktop`). Exit status is non-zero if any failed.
cd "$(dirname "$0")/../.." || exit 1
rc=0
for t in tools/tests/*_test.sh; do echo "== $t"; sh "$t" || rc=1; done
for t in tools/tests/*_test.py; do echo "== $t"; python3 -I "$t" || rc=1; done
exit $rc
