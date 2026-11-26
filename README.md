# Syncthing for MustardOS

An installable MustardOS application that downloads, runs and updates [Syncthing](https://syncthing.net), with a
small SDL2 screen to manage it from the device.

- Downloads the official Syncthing release for the device from GitHub and checks it against the release's SHA-256
  list before installing. Syncthing itself is never bundled.
- Turns Syncthing on or off, and changes the web port.
- Uses MustardOS user hook scripts to start with the device, rescan when content closes or the network connects, and
  let changes finish syncing before sleep and shutdown. Each automatic sync can be turned off.
- Shows the status, web address and device ID needed to pair it with another Syncthing device.

## Layout

- `app/Syncthing` holds the application folder as it is installed in `MUOS/application`.
- `app/Syncthing/syncthing.sh` does the work: `start`, `stop`, `scan`, `enable`, `disable`, `update`, `info` and the
  hook actions.
- `src/syncthing-ui.c` is the SDL2 screen, which calls `syncthing.sh` for every action.

## Building

```sh
./build.sh
```

This cross-compiles the screen with the aarch64 toolchain in `~/x-tools/aarch64-buildroot-linux-gnu` and writes
`dist/Syncthing-<version>.muxapp`. Set `XTOOL`, `CROSS_COMPILE` or `CC` to use another toolchain.

The device needs SDL2, SDL2_ttf, curl, tar and sha256sum, which every MustardOS image includes.

## Releasing

GitHub Actions builds the package on every push and pull request, natively on an ARM64 runner, and keeps it as a
workflow artifact.

To publish a release, set `VERSION` to the new version, commit it, then push a matching tag:

```sh
git tag v1.0.0
git push origin v1.0.0
```

The workflow checks that the tag matches `VERSION`, builds `Syncthing-<version>.muxapp` and attaches it to a new GitHub
release.
