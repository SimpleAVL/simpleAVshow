# Notes for coding agents

Read [CONTRIBUTING.md](CONTRIBUTING.md) for building, testing and the design rules, and [CI and releases](development/ci-and-releases.md) before touching the version, tags or the workflow.

- **Merging a version bump to `main` publishes a release.** Change the version only when the user asks for a release. Update `CMakeLists.txt`, `vcpkg.json`, the first line of `packaging/README.txt` and `packaging/release-notes.md` together; CI checks that they agree.
- **Do not create or push a `vX.Y.Z` tag, or run `gh release create`.** The run on `main` does both. Only prereleases (`vX.Y.Z-rc1`) are tagged by hand, on the release branch before the bump is merged.
- **After merging a release, watch the run on `main`** and confirm the release appeared. If it failed, nothing was published: rerun it, or merge a fix without bumping the version again.
- **Draft pull requests do not run CI.** Use a draft for work in progress and mark it ready for review to start the checks. `main` only accepts pull requests with a passing `CI` check.
- **Pull requests do not build on macOS.** If you change macOS-specific or core code, build and test it on a Mac first where possible, and check the run on `main` after merging.
