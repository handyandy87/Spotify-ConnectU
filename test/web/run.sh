#!/bin/sh
# Runs the page test: the page against the fake bridge in a headless WebKit. Needs Node 22 and
# playwright-core with its WebKit build:
#
#   mkdir -p /tmp/pw && cd /tmp/pw && npm install playwright-core@1.63.0 && npx playwright-core install webkit
#   PLAYWRIGHT_DIR=/tmp/pw sh run.sh
#
# On Linux, `install --with-deps webkit` also gets the libraries WebKit needs.

set -eu

here=$(cd "$(dirname "$0")" && pwd)
: "${PLAYWRIGHT_DIR:?set PLAYWRIGHT_DIR to the folder holding node_modules/playwright-core}"
node "$here/frame-cost.test.mjs"
node "$here/controls.test.mjs"
node "$here/pressed.test.mjs"
node "$here/modes.test.mjs"
node "$here/lyrics-sync.test.mjs"
node "$here/emoji.test.mjs"
exec node "$here/page.test.mjs" "$@"
