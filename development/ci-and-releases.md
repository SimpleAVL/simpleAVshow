# CI and releases

All CI runs in [.github/workflows/build.yml](../.github/workflows/build.yml).

## What runs when

| Trigger | Jobs |
| --- | --- |
| Pull request to `main` with code/build changes | Transport tests on Windows and Linux; a ThreadSanitizer build of them on Linux; Linux and Windows app builds with the media/UI tests. No packaging. |
| Draft pull request | Nothing. Marking it ready for review starts the checks. |
| Push to `main` with code/build changes | Everything above plus the macOS app build and tests. No packaging. |
| Push to `main` with a new version, `v*` tag, or manual run | Full build/tests on all platforms, packaging, and a smoke test that launches each packaged app and renders a demo screenshot. New versions and tags also publish a GitHub release. |
| Documentation-only PR or push to `main` | Change classification and the required `CI` gate; native jobs are intentionally skipped. |
| Other branch pushes | Nothing. |

A newer push to a pull request cancels its superseded run. Runs on `main` finish, because they may be publishing a release; of the pushes waiting behind one, only the newest runs. Tags and manual runs use separate concurrency groups and are not cancelled by newer pushes.

The change classifier compares the PR head against its merge base, or a `main` push against the previous commit. It skips native jobs only when every changed path is `README.md`, `CONTRIBUTING.md`, Markdown under `development/`, or Markdown/images under `docs/`. Unknown paths, source/build/workflow changes, and unavailable comparisons run the native checks. Renames check both the old and new paths. Releases and manual runs always build, even for documentation-only changes. The workflow itself is never filtered out, so the required `CI` check still reports a result.

All app builds wait for the core tests on Windows and Linux. macOS runners are often scarce, so pull requests do not use them; the macOS app job on `main` runs the transport tests too. A core failure cancels the remaining core matrix jobs and skips the app builds. The final `CI` job fails if any required build/test job (including ThreadSanitizer) fails, is cancelled, or is unexpectedly skipped; the macOS app job is intentionally skipped on pull requests. For documentation-only changes, the gate requires successful classification and verifies that all native jobs were skipped. Classification failures or unexpected job results fail the gate.

Workflow actions are pinned to commit SHAs, runners to explicit images, RtAudio to its 6.0.1 commit, and the linuxdeploy tools to tagged releases verified by SHA-256.

Core and ThreadSanitizer jobs have 10-minute limits; Linux/macOS app jobs have 30-minute limits and Windows has 45 minutes to allow for cold dependency builds. Classification and the CI gate have 5-minute limits; publishing has 10 minutes. CTest limits each core test executable to 120 seconds and each app/MCP test executable to 300 seconds.

Packaging runs only for releases and manual runs. Actions packages and preview screenshots expire after **one day**; download manual build artifacts promptly. Published GitHub Release assets remain available independently of these temporary artifacts. If a release run fails before publishing, rerun it; after its artifacts expire, rerun the full workflow so the packages are rebuilt.

Packages contain the app, its runtime libraries, `packaging/README.txt`, the repository `README.md`, `LICENSE`, third-party notices collected by [packaging/collect_licenses.py](../packaging/collect_licenses.py), and the whole `docs/` folder (the user manual).

Windows has two packages built from the same staged folder:

- `SimpleAVShow-windows-x86_64-setup.exe` is an [Inno Setup](https://jrsoftware.org/isinfo.php) installer ([packaging/simpleavshow.iss](../packaging/simpleavshow.iss)), compiled with the version on the runner image. It installs per user, without administrator rights. CI installs, updates, and removes it with [packaging/test_installer.ps1](../packaging/test_installer.ps1). Never change its `AppId`: updates find the existing installation by it.
- `SimpleAVShow-windows-x86_64-portable.zip` adds `SimpleAVShow.exe` in the root, a small starter ([packaging/portable_launcher.cpp](../packaging/portable_launcher.cpp)) for `bin/simpleavshow.exe`.

## Releasing

1. Bump the version in `CMakeLists.txt`, `vcpkg.json`, and the first line of `packaging/README.txt`.
2. Replace `packaging/release-notes.md` with the notes for the new version. Link to files at the release tag (`.../blob/vX.Y.Z/...`) so the links stay stable.
3. Merge that to `main`. **This publishes the release**: when the project version has no `vX.Y.Z` tag yet, the run on `main` packages the app, creates the tag, and publishes. Do not push the tag yourself.

The pull request's CI checks that all these files name the new version. If the release run fails, nothing is published, and the next push to `main` tries again from its own commit. A pull request merged while a release run is waiting to start can become part of that release.

To publish a prerelease, tag the release branch **before** merging the version bump, for example `git tag v1.4.0-rc1 && git push origin v1.4.0-rc1`.

The app's `--version` output and macOS `CFBundleShortVersionString` / `CFBundleVersion` are generated from the CMake project version. CI verifies both fields in the packaged macOS app before archiving it.

A pushed tag must match the project version (`vX.Y.Z`, or `vX.Y.Z-suffix` for a prerelease of it). After every build and test passes, the `release` job:

- stops if the tag already exists on another commit
- publishes the macOS, Windows, and Linux packages with a source archive, `SHA256SUMS.txt`, and the release notes

The app offers a release as an update when it is GitHub's *latest* release, its tag is a plain `vX.Y.Z`, and the version is higher than the running one. It shows the release notes up to the `## Downloads` heading, so keep that heading. The setup program's name is part of the update protocol: installed copies look for `SimpleAVShow-windows-x86_64-setup.exe` and verify it against the SHA-256 digest GitHub lists for the asset. Without either, they link to the release page instead.

0.x versions and suffixed tags are marked as prereleases and are never offered as updates. Re-running the `release` job for an existing release of the same commit replaces its assets and notes.

Code signing and notarization are not configured; macOS packages are signed ad-hoc. Updates are protected by HTTPS to GitHub and the digest above, not by a publisher signature.

## Merge requirements

The repository ruleset in [.github/main-ruleset.json](../.github/main-ruleset.json) requires pull requests to `main` and a passing `CI` check from GitHub Actions, blocks force pushes and deletion, and has no bypass actors. Branches do not have to be up to date with `main`, so merging one pull request does not force every other one to run CI again; the run on `main` tests the combination. Committing the JSON alone does not enforce anything; a repository administrator applies it under **Settings → Rules → Rulesets → Import a ruleset**, or with:

```sh
gh api --method POST repos/SimpleAVL/simpleAVshow/rulesets --input .github/main-ruleset.json
```

The `CI` check must have reported at least once before it can be required. The ruleset is already active on GitHub. To change it, edit the JSON and update it with `gh api --method PUT repos/SimpleAVL/simpleAVshow/rulesets/28106212 --input .github/main-ruleset.json` rather than creating another copy.
