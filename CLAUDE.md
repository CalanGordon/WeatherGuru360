# An Xbox 360 homebrew app, built with xSDK

This repository is, or was made from, `x360-app-template`: an app for a modified Xbox 360, written in C against
[xSDK](https://github.com/xenosworks/xsdk), an open-source SDK that builds `.xex` titles for the retail kernel. Nothing
here uses Microsoft's XDK or leaked SDK material, and nothing may: facts about the kernel, the GPU or the `.xex` come
from xsdk's docs, Xenia or libxenon.

## The split (the most important rule)

**The Mac only edits, pushes, watches and deploys. Everything Xbox-related is built on GitHub.**

- **On the Mac:** only what macOS ships: git, curl, zsh/sh, osascript, the `security` CLI and the Keychain, plutil,
  openssl, awk, sed. The Mac's work is editing code, committing and pushing, watching the GitHub build, downloading
  the built `.xex`, copying it to the console over FTP, and notifying the user. **Never install a toolchain, a
  compiler, a Homebrew package, Docker or a VM on the Mac, and never try to compile the app there.** If something
  seems to need an install, stop and ask the user first.
- **On GitHub:** the xSDK toolchain, `libxsdk.a`, compiling and packing the `.xex` run only in GitHub Actions on
  `ubuntu-latest` (x86-64, free for public repositories). Never use larger or paid runners.
- **Mac scripts** (`mac/`) are POSIX `sh` and must work with macOS's BSD tools and stock shells: `sed -i ''`, BSD
  `date`, no GNU-only flags, no bash-only syntax, no Python, no `gh`, no `jq` (JSON is read with `plutil -extract`).
- **Secrets:** never commit an IP address, a password or a token. The console's address lives in `mac/.env`, which git
  ignores; the FTP password in the macOS Keychain (`mac/setup-keychain.sh`); the GitHub token in the Keychain through
  git's credential helper, read with `git credential fill`. Never print or log the token or the password, never pass
  either as a command-line argument, and never ask the user to paste one into the chat.

## How the build works

1. `.xsdk-version` pins xsdk to one commit: `9e6de98f6b5d737bce0fecd2864edae94bdd2637` (2026-11-16) as this is written;
   the file decides.
2. `.github/workflows/toolchain.yml` (run by hand) builds xsdk's GCC 15.3, binutils and newlib for `powerpc-xsdk-elf`
   and `libxsdk.a` at that commit, about an hour, and publishes them as the release `toolchain-<xsdk short sha>`. It
   follows xsdk's `docs/GETTING_STARTED.md`, sections 1, 2, 3, 5 and 8.
3. `.github/workflows/build.yml` (every push, or by hand) downloads that release from `CalanGordon/x360-app-template`,
   so copies of the template reuse it and never build a toolchain; unpacks it at `/opt/xsdk`; builds the app with CMake
   (`CMakeLists.txt`, `-DCMAKE_TOOLCHAIN_FILE=/opt/xsdk/xsdk/cmake/xsdk.cmake`, `xsdk_add_xex(app)`); and publishes
   `default.xex` on the rolling release `latest`, with `build.txt` (the commit and the SHA-256) and `NOTICES.txt`.
4. A build that finds no toolchain release fails saying so. The fix is to run the Toolchain workflow in the template
   repository once (`mac/toolchain.sh` there, or its Actions tab), not to build a toolchain anywhere else.

**Moving to another xsdk commit:** change `.xsdk-version` in the template repository, run its Toolchain workflow, then
push. A copy that needs a commit the template has no release for can run its own Toolchain workflow: `build.yml` looks
for the release in its own repository first.

**Not in the toolchain release:** glslang. An app that draws text (`xsdk/text.h`) or clears the screen needs no
shaders of its own, but `xsdk_add_shaders` needs glslang, and HLSL needs glslang-xenon (xsdk's
`docs/GETTING_STARTED.md`, section 4). Adding it means a step in `toolchain.yml` and a new release: agree it with the
user first.

## Where to look in xsdk

Don't guess an API. Clone xsdk into a temporary folder outside this repository, as a read-only reference, at the
pinned commit, and read it there (reading needs no toolchain):

```
git clone https://github.com/xenosworks/xsdk.git "$TMPDIR/xsdk" && git -C "$TMPDIR/xsdk" checkout "$(cat .xsdk-version)"
```

- `docs/GUIDE.md`: the calls by task, in the order a title makes them. Start here.
- `docs/PITFALLS.md`: what breaks a title on the console and not on a PC. Read it before writing code.
- `include/xsdk/*.h`: every call, with a comment each. `samples/` and `tests/`: code that runs on the console.
- `samples/template/AGENTS.md`: xsdk's own rules for an assistant working on a title.
- `docs/GETTING_STARTED.md`: the build the workflows follow. `docs/PARITY.md`: what a title gets and what's missing.
  `docs/HARDWARE.md`: what each console run settled.

The rules the console enforces without a word, from those docs:

- **The CPU is big-endian.** Data made on a PC, in files or arrays, needs its byte order swapped.
- **A resolve undoes the render target, the shaders and texture slot 0.** Set them again every frame, as `src/main.c`
  does with `xsdk_gpu_set_target`.
- **GPU memory takes `volatile uint32_t` stores** or xsdk's `memcpy`; call `xsdk_gpu_invalidate` after writing it.
- **Paths are relative to `game:\`,** the folder the `.xex` was launched from, or name a drive (`game:/data/a.bin`,
  `hdd:`, `usb:`). A path starting with `/` is a kernel device path, not a POSIX one.
- **End on a button the app reads,** never by itself while the Guide may be open: that hangs the console.
  `src/main.c`'s `exit_pressed` shows how.
- **Keep big arrays off the stack** (1 MB); pace frames with `xsdk_present_begin`, not sleeps; keep 32-bit colours
  out of enums.
- Check every call that can fail and log it with its status as `0x%08X`. Code builds with `-Wall -Wextra -Werror`.

## Files on the console

- **FATX names hold 42 characters at most,** files and folders alike (xsdk's `docs/HARDWARE.md`, "Shaders compiled as
  the game asks": a 44-character name failed with `0xC0000033`). A download written as `<name>.part` leaves 37.
- **FATX takes a limited set of characters.** Keep names to ASCII letters, digits, `-`, `_` and `.`; it refuses, among
  others, `< > : " / \ | ? * + , ; =` and anything outside ASCII.
- **Apps go in `Hdd1:\Apps\<name>\`,** one folder each, the `.xex` named `default.xex`. `<name>` is the repository's
  name, which `mac/deploy.sh` reads from the git remote, so the repository's name must be a FATX name too.
- **The log is beside the `.xex`, named after it:** `Hdd1:\Apps\<name>\default.log` (`game:\default.log` to the app).
- Aurora finds the app once `Hdd1:\Apps` is among its scan paths; its file browser launches it either way.

## Shipping

`mac/ship.sh` is the whole loop: push the branch, follow the build, copy `default.xex` to the console, notify.
Commit first; only commits ship.

| Script | What it does |
|---|---|
| `mac/ship.sh [--rebuild] [--no-deploy] [ip]` | `git push`, then `watch-build.sh` |
| `mac/watch-build.sh [--rebuild] [--no-deploy] [ip]` | follows the build of `HEAD` (`--rebuild` starts a new one first), prints a failed build's log up to its first error, runs `deploy.sh` on success, notifies |
| `mac/deploy.sh [ip]` | downloads `latest`'s `default.xex`, checks its SHA-256, FTPs it to `Hdd1/Apps/<repo>/default.xex` |
| `mac/log.sh [ip]` | prints `default.log` from the console |
| `mac/toolchain.sh [--force]` | starts and follows the Toolchain workflow (template repository only) |
| `mac/setup-keychain.sh` | once: stores the console's FTP password in the Keychain |

Aurora's FTP server only runs while Aurora is on screen, so deploy and read the log with the app closed. A running
`.xex` can't be replaced.

## The console is the real test

A build that passes on GitHub proves only that the code compiles and links. Nothing here can run the app: there is no
emulator in the loop, and Xenia has no display controller and gets much else wrong. So:

- **The user launches the app** from Aurora and says what the screen shows. Ask for a run when a change needs the
  console to settle it, and say what they should see and do.
- **The log is how you see it.** After the user leaves the app, `mac/log.sh` prints it. xsdk writes the first and
  last lines; a log without `exit: status <n>` at its end hung or crashed where it stops.
- **Have the app check itself.** `src/main.c` reads its first frame back and logs `PASS:` or `FAIL:` for what it can
  tell, then `checks: <n> passed, <m> failed`. Add a check for each thing a change must get right, and make each one
  able to fail.
- A change is done when the console's log shows its checks passing and the user has seen it on the screen, not when
  the build is green.
