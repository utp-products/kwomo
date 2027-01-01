# Making a release

1. Set the version in `CMakeLists.txt` and `README.md`. In `CHANGELOG.md`, rename **Next** to
   the version: that part becomes the release notes. Commit and push.
2. Tag it and push the tag: `git tag v0.15.0 && git push origin v0.15.0`.
3. The mirror carries the tag to GitHub, where the **Release** action builds, tests and installs a package for Debian 13 and
   Ubuntu 26.04, builds a package in a FreeBSD VM, and builds the Windows installer and zip and tries them on a real Windows. If any of them fails, there's no draft.
4. On GitHub's releases page there's now a **draft** with the packages. Read it over and press **Publish**. Until then only
   people who can edit the repo can see it.

To try the packages without a release, use **Run workflow** on the Actions page.

## If it goes wrong

- **What shows it:** a failed build emails you. If nothing runs at all, there's no draft: look about 15 minutes after pushing the tag.
- **Who hears:** whoever GitHub thinks pushed the tag. Through the mirror, that's the owner of the mirror's token.
- **How often:** once for each tag. Nothing runs on a timer.

The mirror's token needs permission to write **Workflows** as well as **Contents**, or GitHub refuses the whole sync once this
file is in it.

## Windows

The **Windows** action builds the installer and the zip and tries them on a real Windows. A release runs it too. By itself it makes no release: use **Run workflow** on
the Actions page. Both, and a picture of kWomo playing there, are at the bottom of the finished run's page. `sh packaging/windows.sh` builds the
same ones on Linux. `packaging/kwomo.nsi` is the installer: if kWomo learns to play another kind of file on Windows, add its ending there.

## Adding another system

Add its container to `matrix.on` in `.github/workflows/release.yml` if it uses `.deb`. Try `sh packaging/deb.sh` on it first.

## A new recording of Uncle Tallest

Replace `welcome.mp3` or `skip.mp3` in `assets/sounds`. They're one channel at 96 kbit/s:
`ffmpeg -i new.wav -map_metadata -1 -b:a 96k assets/sounds/welcome.mp3`. For a new welcome, add one to `kEdition` in `src/App.cpp` too,
and everyone hears it once. Keep the original recordings: these are smaller copies.
