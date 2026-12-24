#!/bin/sh
# Run every test here (after `make` and `make desktop`). Exit status is non-zero if any failed.
cd "$(dirname "$0")/../.." || exit 1
rc=0
for t in tools/tests/*_test.sh; do echo "== $t"; sh "$t" || rc=1; done
for t in tools/tests/*_test.py; do echo "== $t"; python3 -I "$t" || rc=1; done
if command -v node >/dev/null && NODE_PATH=$(npm root -g 2>/dev/null) node -e "require('playwright')" 2>/dev/null; then
    for t in tools/tests/*_ui.js; do echo "== $t"; NODE_PATH=$(npm root -g) node "$t" 2>&1 | grep -v '^\[agent-proxy\]\|connect_rejected' || rc=1; done
else echo "SKIP window tests (needs node with playwright)"; fi
exit $rc
