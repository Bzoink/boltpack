# Release Workflow

BoltPack releases use the version in `VERSION` for the GitHub tag and asset
names. `RELEASE-NOTES.md` supplies the release description. The release helper
supports draft releases, incremental asset uploads, checksums, and publication.
When a draft release is published, GitHub Actions builds an Intel and Apple
Silicon macOS CLI, combines them into a universal binary, and uploads the
macOS package to that release, refreshing `SHA256SUMS.txt` to include it. This
runs only on publication, not on each push or pull request. It can also be
started manually from the GitHub Actions tab; manual runs attach the package as
a downloadable workflow artifact for verification.

## Authenticate

The helper accepts `GITHUB_TOKEN` or an authenticated GitHub CLI session. For a
local session, use:

```sh
gh auth login
```

Alternatively, set `GITHUB_TOKEN` for the current shell to a token with release
write access. Avoid saving tokens in shell startup files.

## Release steps

1. Update `VERSION` and prepare the matching section in `RELEASE-NOTES.md`.
2. Create a draft release:

   ```sh
   ./scripts/release.sh create
   ```

3. Build the desired Makefile targets and create packages:

   ```sh
   make modern arm64 win32 win64
   make micro-binaries
   bash scripts/create-packages.sh
   ```

   Add or omit targets according to available toolchains. Atari and Amiga
   packages also need the assembly-optimized builds for their Optimized folders
   (`make atari atari-optimized amiga amiga-optimized`), and Classic Mac 68k
   needs them for its separate optimized packages (`make macos9-68k
   macos9-68k-optimized`), as do the Sinclair QL (`make ql ql-optimized`) and
   the Sharp X68000 (`make x68k x68k-optimized`);
   packaging stops if they are missing.
   `scripts/build-and-release.sh` builds them automatically. Native
   source kits are created separately with `bash scripts/create-source-kits.sh`.
   Use `bash scripts/create-packages.sh micro` to package just the four 8-bit
   builds.
4. Upload packages and review the draft:

   ```sh
   ./scripts/release.sh upload
   ./scripts/release.sh status
   ```

   Uploading replaces an asset with the same filename. Upload again after adding
   packages or correcting an asset.
5. Publish only after checking the draft and its assets:

   ```sh
   ./scripts/release.sh publish
   ```

`./scripts/build-and-release.sh <targets...>` combines building, packaging,
and upload when `GITHUB_TOKEN` is set. Without that
environment variable it still builds and packages, then skips upload; unlike
`release.sh`, the combined helper does not use an authenticated `gh` session.

## Other commands

```sh
./scripts/release.sh status      # Show draft or published release and assets
./scripts/release.sh checksums   # Write dist/SHA256SUMS.txt
./scripts/release.sh upload      # Refresh checksums and upload/replace assets
```

The helper stores a draft's numeric ID in `.release-id` so upload and publish
work before a git tag exists. It removes that file after publishing. The upload
step includes the generated checksum file and supported package formats.
