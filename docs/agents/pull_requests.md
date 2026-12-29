# Pull requests to MeshCore

Adds to `CONTRIBUTING.md`, which wins where the two differ.

## Before you write the change
- Search open and closed PRs and issues; read why earlier attempts stalled.
- Fix the cause, not the symptom: no delay, retry, timeout or re-init that only hides it.
- No refactors, speculative guards or options riding along. Check every caller and fix the
  shared function. Moved code keeps its bounds checks. Remove what your change orphans.
- Never write to a peripheral that was not identified first.
- Board PR: only `variants/<board>/`, plus a `boards/` file if none fits. Shared code goes in
  its own PR first. Check pins against two sources, such as schematic and vendor code.
- Protocol or CLI change: update the matching `docs/` file in the same PR.

## Testing
- Test on hardware where you can. For a bug, reproduce it on current `dev` without your
  change and show it gone with it.
- If you found it by reading code and did not reproduce it, say so and name the sequence
  that triggers it. If the cause is unknown, say that too.
- CI builds only a subset of envs: build every env you add or touch.

## The PR
- Description: a few sentences and no headings. What changed, why, which boards it ran on,
  what only compiled. Never claim a test that was not done.
- Logs, long test steps and flash/RAM numbers go in a comment, not in the description.
- State which agent was used. Ask the human what they read, built and flashed; do not guess.
- Do not open the PR until the human confirms they have read it. Do not reply to review
  comments; better to draft an answer for the human if asked.
- No stray files: editor settings, `.DS_Store`, build output.
