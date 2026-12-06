# Notes for working on Card Pull

## Keep the manual's screenshots current

The pictures in `docs/manual/images` must match the current version of the app. Whenever a change
alters what the window looks like (anything in `Sources/desktop/ui.html`, or a Mac change that
the Windows/Linux window mirrors), retake them in the same change:

    sh tools/manual/shots.sh

It builds Card Pull, drives the Windows/Linux window with the test cards, retakes every picture
the manual uses, and updates `docs/manual/images/SCREENS` (the fingerprint of the window they
show). The test material is too big for the repo; the variables at the top of `shots.sh` say
what it needs. Look over the new pictures before committing, and update the captions in
`docs/manual/README.md` if what they show has changed. A new screen or dialog the manual
describes gets a picture: add it to `tools/manual/shots.js` and the manual.

CI warns ("Manual screenshots are out of date") when `ui.html` has changed since the pictures
were taken.

## Versions and releases

Every push to `main` builds and publishes the next numbered release (see
`.github/workflows/build.yml`). To check a build without releasing, push a branch and run the
workflow on it (`gh workflow run build.yml --ref <branch>`): the release job only runs on `main`.
