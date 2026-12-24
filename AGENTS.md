# AGENTS.md

Guidance for AI coding agents (and humans) working in this repository.

## Git workflow

- **Agents must not push without permission.** Commit locally, then ask before running `git push`,
  opening a PR, or anything else that changes the remote. Permission covers that one push; ask again
  next time.
- **Every change goes to `develop` through a pull request.** Never push directly to `main` or `develop`.
  1. Branch from the latest `origin/develop`: `git fetch && git switch -c <type>/<short-name> origin/develop`.
     Use `feature/`, `fix/`, `docs/` or `ci/` as the prefix.
  2. Commit, push the branch, and open a PR with `develop` as the base: `gh pr create --base develop`.
  3. Keep follow-up fixes on the same branch until the PR is merged.
- `main` only moves when `develop` is merged into it for a release. Don't open feature PRs against `main`.
- Commit subjects start with the area they touch: `Keypad: ...`, `Flasher: ...`, `CI: ...`, `Docs: ...`.
  Use the imperative mood, keep the subject short, and explain the why in the body.
- Do not add AI attribution to commits or PRs (no `Co-Authored-By: Claude ...` trailers, no
  "Generated with ..." lines).
- Never commit build output: `.pio/`, `dist/`, `flasher/.pio/` are ignored and should stay that way.

## Repository layout

| Path                     | What it is |
| ------------------------ | ---------- |
| `src/`, `include/`       | Keypad firmware for the CH32V003F4U6 (WCH noneos SDK, PlatformIO env `keimesh_keypad`) |
| `include/protocol.h`     | I2C register map and key codes, shared with the Meshtastic driver |
| `include/config.h`       | Pins and timing for the KeiMesh V0.1 PCB |
| `flasher/`               | Temporary nRF52840 Arduino firmware that programs the keypad over SWIO (env `keimesh_flasher`) |
| `flasher/scripts/`       | `embed_keypad.py` builds and embeds the keypad image; `make_uf2.py` makes the UF2 and enforces the flash limit |
| `scripts/make_dist.sh`   | Builds both firmwares and packs the release zip into `dist/` |
| `.github/workflows/`     | CI build and release upload |

## Building

```sh
pio run                    # keypad firmware -> .pio/build/keimesh_keypad/firmware.bin
cd flasher && pio run      # flasher UF2 (rebuilds and embeds the keypad image)
./scripts/make_dist.sh     # both, packed into dist/<name>.zip
```

- Both projects build with `-Werror`. Fix warnings; don't silence them.
- Run `./scripts/make_dist.sh` before opening a PR that touches firmware, the flasher or the build scripts.
  CI runs the same script on every PR.

## Constraints to respect

- **CH32V003 is tiny:** 16 KB flash, 2 KB RAM. Watch the size report after building; avoid printf, floats
  and large tables in the keypad firmware.
- **The I2C protocol is a contract.** `include/protocol.h` must stay in sync with Meshtastic's
  `src/input/KeiMeshKeypad.h`. Don't renumber registers or change key codes. If you add or change
  behaviour the host can see, bump `KM_FW_VERSION` and call out the Meshtastic side in the PR.
- **The flasher must never touch Meshtastic's storage.** It is linked at `0x26000` and `make_uf2.py`
  fails the build if the image reaches `0xEA000`. Don't change those limits.
- The keypad firmware runs a ~1 s independent watchdog; long blocking work in the main loop will reset it.

## Documentation

Keep the docs in step with the code in the same PR:

- `README.md`: key map, I2C register table, flasher menu and serial commands, pins.
- `scripts/make_dist.sh`: the `INSTALL.txt` text shipped in every release.
- Code comments at the top of each file describe its role; update them if that changes.

## Testing

There are no automated tests; CI only checks that everything builds. Behaviour has to be checked on
hardware (KeiMesh board with the keypad, JP1 fitted for SWIO). If you couldn't test on hardware, say so
in the PR and list what should be checked: key map and multi-tap, I2C reads from the host, and a full
flash and verify with the flasher.

## CI and releases

- `.github/workflows/build.yml` builds on pushes to `main` and `develop` and on every PR, and keeps the
  files as a build artifact.
- Publishing a GitHub release builds its tag and attaches the zip, flasher UF2, keypad `.bin`/`.hex`
  and `SHA256SUMS`. It can also be run by hand with a tag (`gh workflow run build.yml -f tag=v1.0.0`).
- Releases are made from `main`, after `develop` has been merged into it.
