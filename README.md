# MeshCore fork: `p1-power-policy`

This fork carries one patch branch on top of [meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore):
[`p1-power-policy`](../../tree/p1-power-policy), a runtime battery policy for the SenseCAP Solar P1 repeater
(documented in `docs/nrf52_power_management.md` on that branch). This default branch holds only the automation.

## What the workflow does

[`rebase-on-release.yml`](.github/workflows/rebase-on-release.yml) looks once a day for a new upstream
`repeater-vX.Y.Z` tag. When there is one it replays the branch's commits onto it, runs the branch's host test,
builds `SenseCap_Solar_repeater`, and only if all of that passes:

- force-pushes `p1-power-policy` (the old tip stays reachable through a tag),
- tags the result `p1-power-policy/repeater-vX.Y.Z`,
- opens a **draft** release on that tag with the `.zip` (DFU) and `.uf2`.

Nothing is flashed and nothing has run on hardware: the draft is a build to bench-test, not a verdict.
Commits whose exact patch upstream has merged are left out automatically.

A conflict, a failing test or a failing build fails the run (GitHub emails the failure) and pushes nothing.
A failed scheduled run is not retried until the branch changes or the workflow is run by hand.

```sh
gh workflow run rebase-on-release.yml                                # same as the daily run
gh workflow run rebase-on-release.yml -f onto=dev -f dry_run=true    # preview against upstream dev
```

## When it fails

```sh
git fetch upstream --tags
git rebase --onto repeater-vX.Y.Z "$(git describe --tags --abbrev=0 --match 'repeater-v[0-9]*' p1-power-policy)" p1-power-policy
# resolve, then: pio test -e native -f test_power_policy
git push --force-with-lease origin p1-power-policy
gh workflow run rebase-on-release.yml    # sees the branch is already on the release: builds, tags, drafts the release
```

If the push step is refused with a message about `workflows` permission, the release changed files under
`.github/workflows` and the built-in token may not push those. Add a write deploy key as the `PUSH_KEY` secret:

```sh
ssh-keygen -t ed25519 -N '' -C rebase-on-release -f key
gh repo deploy-key add key.pub --allow-write --title rebase-on-release
gh secret set PUSH_KEY < key && rm key key.pub
```

## Keeping the branch easy to carry

- Carry an upstream pull request as a verbatim `git cherry-pick -x` of its commits, not as a rewrite of the same
  idea. Verbatim picks disappear on their own once upstream merges them; a rewrite conflicts with the original.
- Keep new code in new files and hooks into upstream files to a line or two.

Open upstream pull requests that touch the same lines, as of December 2026:

| PR | If it merges |
|---|---|
| #4004, #4049 | Carried verbatim; they drop out. |
| #1962 | Conflict in `variants/sensecap_solar/target.cpp` (it gives the board its own retained clock). Decide which clock to keep. It also puts its variables in a section named `.noinit`, the name this branch's linker block collects. Its unset-clock default is 1 Mar 2026, which is above `PWRMGT_CLOCK_KNOWN_FLOOR`: an unset clock would then count as known and the night window would act on it. |
| #2704 | Replays cleanly, but it reserves its own retained region at the start of RAM in the same linker script and adds the same 1 Mar 2026 default to `VolatileRTCClock`. Check the `.noinit` layout. |
| #3453, #2088 | Stale; neither merges into upstream `dev` today. #3453 defines `SenseCapSolarBoard::shutdownPeripherals()`, #2088 renames `PWRMGT_VOLTAGE_BOOTLOCK`. |
