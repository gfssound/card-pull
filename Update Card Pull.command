#!/bin/bash
# Double-click in Finder (or use Card Pull > Check for Updates…) to download the
# latest Card Pull from GitHub, rebuild it, and reinstall it in Applications.
#
# The repository is public, so no GitHub account or sign-in is needed. The first
# run links this folder to GitHub if it was a plain copy.

REPO_URL="https://github.com/gfssound/card-pull.git"
BRANCH="main"

# Run from a temporary copy so updating this very file can't confuse bash.
# (Passed as arguments, not environment variables: those would leak into the
# Card Pull app opened at the end, and from there into the next update.)
unset CARDPULL_UPDATER_COPY CARDPULL_SRC
if [[ "${1:-}" != "--from-copy" ]]; then
  SRC="$(cd "$(dirname "$0")" && pwd)"
  TMP="$(mktemp -t cardpull-update)" || exit 1
  cp "$0" "$TMP" && chmod +x "$TMP"
  exec /bin/bash "$TMP" --from-copy "$SRC"
fi
SRC="$2"
COPY="$0"
cd "$SRC" || exit 1
set -o pipefail
clear
echo "=== Updating Card Pull ==="
echo

finish() {
  [[ "$COPY" != "$SRC/"* ]] && rm -f "$COPY" 2>/dev/null   # the temporary copy, never the real updater
  echo
  read -r -p "Press Return to close this window. " _
  exit "$1"
}

# 1. Apple's Command Line Tools (git + Swift).
if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find swift >/dev/null 2>&1; then
  echo "Apple's Command Line Tools aren't installed yet."
  echo "A window will appear: click Install, wait for it to finish, then run this again."
  xcode-select --install >/dev/null 2>&1
  finish 1
fi

# 2. GitHub. The repository is public, so no sign-in is needed.
if ! GIT_TERMINAL_PROMPT=0 git ls-remote "$REPO_URL" "$BRANCH" >/dev/null 2>&1; then
  echo "Couldn't reach GitHub. Check your internet connection and try again."
  finish 1
fi

# 3. Link this folder to GitHub the first time (it may have been a plain copy).
if [[ ! -d .git ]]; then
  echo "Linking this folder to GitHub…"
  git init -q -b "$BRANCH" && git remote add origin "$REPO_URL" || { echo "Couldn't set up git here."; finish 1; }
fi

# 4. Download and apply the latest code.
OLD="$(git rev-parse -q --verify HEAD 2>/dev/null)"
echo "Checking for updates…"
git fetch -q origin "$BRANCH" || { echo "Couldn't download updates from GitHub."; finish 1; }
NEW="$(git rev-parse "origin/$BRANCH")"
INSTALLED_APP=""
for d in /Applications "$HOME/Applications"; do
  for n in "Card Pull.app" "CardPull.app"; do
    [[ -z "$INSTALLED_APP" && -d "$d/$n" ]] && INSTALLED_APP="$d/$n"
  done
done
INSTALLED_COMMIT=""
[[ -n "$INSTALLED_APP" ]] && INSTALLED_COMMIT="$(/usr/libexec/PlistBuddy -c 'Print :CardPullCommit' "$INSTALLED_APP/Contents/Info.plist" 2>/dev/null)"

if [[ "$OLD" == "$NEW" && -n "$INSTALLED_COMMIT" && "$NEW" == "$INSTALLED_COMMIT"* ]]; then
  echo
  echo "Card Pull is up to date (build $(git rev-list --count HEAD), ${NEW:0:7})."
  finish 0
fi

git reset -q --hard "origin/$BRANCH" && git branch -q --set-upstream-to="origin/$BRANCH" 2>/dev/null
chmod +x "Build Card Pull.command" "Update Card Pull.command" build_app.sh 2>/dev/null

if [[ -n "$OLD" && "$OLD" != "$NEW" ]]; then
  echo
  echo "What's new:"
  git log --format='  • %s' "$OLD..$NEW"
fi
echo

# 5. Build and install.
LOG="build-log.txt"
echo "Building (this takes a minute or two)…"
if ./build_app.sh --install >"$LOG" 2>&1; then
  APP="$(cat build/installed-path.txt)"
  echo "Installed $APP (build $(git rev-list --count HEAD), ${NEW:0:7}). Opening it now."
  open "$APP"
  finish 0
else
  tail -20 "$LOG"
  echo
  echo "The build failed. The full output is saved in:"
  echo "  $SRC/$LOG"
  echo "Send that file to Claude to get it fixed. Your previous Card Pull is still installed."
  open -R "$LOG"
  finish 1
fi
