#!/bin/bash
# Double-click in Finder (or use Card Pull > Check for Updates…) to download the
# latest Card Pull from GitHub, rebuild it, and reinstall it in Applications.
#
# First run only: links this folder to GitHub and signs you in to GitHub once
# in your browser (the repository is private).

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

# 2. GitHub sign-in (only needed once). Uses GitHub's own command-line tool,
#    downloaded into ~/Library/Application Support/CardPull if it isn't installed.
SUPPORT="$HOME/Library/Application Support/CardPull"
find_gh() {
  if command -v gh >/dev/null 2>&1; then command -v gh; return 0; fi
  for p in /opt/homebrew/bin/gh /usr/local/bin/gh "$SUPPORT"/gh/*/bin/gh; do
    [[ -x "$p" ]] && { echo "$p"; return 0; }
  done
  return 1
}
can_reach_repo() { GIT_TERMINAL_PROMPT=0 git ls-remote "$REPO_URL" "$BRANCH" >/dev/null 2>&1; }

if ! can_reach_repo; then
  echo "Card Pull's code is in a private GitHub repository, so this Mac needs to"
  echo "sign in to GitHub once. Your browser will open for that."
  echo
  GH="$(find_gh)"
  if [[ -z "$GH" ]]; then
    echo "Downloading GitHub's command-line tool (one time)…"
    mkdir -p "$SUPPORT/gh"
    URL="$(curl -fsSL https://api.github.com/repos/cli/cli/releases/latest \
          | grep -o '"browser_download_url": *"[^"]*_macOS_universal\.zip"' | head -1 | sed 's/.*"\(https[^"]*\)"/\1/')"
    if [[ -z "$URL" ]]; then
      ARCH="$(uname -m)"; [[ "$ARCH" == "x86_64" ]] && ARCH=amd64
      URL="$(curl -fsSL https://api.github.com/repos/cli/cli/releases/latest \
            | grep -o "\"browser_download_url\": *\"[^\"]*_macOS_${ARCH}\.zip\"" | head -1 | sed 's/.*"\(https[^"]*\)"/\1/')"
    fi
    if [[ -z "$URL" ]] || ! curl -fsSL "$URL" -o "$SUPPORT/gh.zip" || ! ditto -x -k "$SUPPORT/gh.zip" "$SUPPORT/gh"; then
      echo "Couldn't download it. Check your internet connection and try again."
      finish 1
    fi
    rm -f "$SUPPORT/gh.zip"
    GH="$(find_gh)"
    [[ -z "$GH" ]] && { echo "Couldn't set up GitHub's command-line tool."; finish 1; }
  fi
  echo
  echo "Follow the prompts: choose to log in with a web browser, then enter the"
  echo "one-time code GitHub shows you."
  echo
  "$GH" auth login --hostname github.com --git-protocol https --web || { echo "Sign-in didn't complete."; finish 1; }
  "$GH" auth setup-git --hostname github.com >/dev/null 2>&1
  if ! can_reach_repo; then
    echo
    echo "Signed in, but this GitHub account can't see $REPO_URL."
    echo "Sign in with the account that owns the repository (or has access to it) and try again."
    finish 1
  fi
  echo
  echo "Signed in. Future updates won't ask again."
  echo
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
