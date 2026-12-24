#!/usr/bin/env python3
"""Keep the build artifacts' storage small (build 114).

GitHub's free plan includes 500 MB of artifact storage for a private
repository's owner, and every APK is about 57 MB. This keeps:
  - the newest KEEP_NEWEST builds' APKs, and
  - every tenth build's (1, 11, 21, ...), as milestones (they are uploaded
    for longer, quest-build.yml),
and deletes the other APK artifacts (name "descent-quest"). Other artifacts
(the configure log on a failure) are left to expire by themselves.

Run by the workflow after the APK is uploaded (GH_TOKEN with actions: write),
or by hand: prune-artifacts.py [--dry-run] [owner/repo].
"""
import os
import subprocess
import sys

KEEP_NEWEST = 10
MILESTONE_EVERY = 10
APK_ARTIFACT = "descent-quest"


def gh_lines(path, jq):
    out = subprocess.run(["gh", "api", "--paginate", path, "--jq", jq],
                         capture_output=True, text=True, check=True).stdout
    return [line for line in out.splitlines() if line.strip()]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    dry_run = "--dry-run" in sys.argv
    repo = args[0] if args else os.environ["GITHUB_REPOSITORY"]

    # The workflow runs' numbers (the build numbers), by run id.
    numbers = {}
    for line in gh_lines(f"repos/{repo}/actions/runs?per_page=100", '.workflow_runs[] | "\\(.id)\\t\\(.run_number)"'):
        run_id, number = line.split("\t")
        numbers[run_id] = int(number)

    apks = []
    for line in gh_lines(f"repos/{repo}/actions/artifacts?per_page=100",
                         f'.artifacts[] | select(.name == "{APK_ARTIFACT}" and (.expired | not)) | "\\(.id)\\t\\(.workflow_run.id)\\t\\(.size_in_bytes)"'):
        artifact_id, run_id, size = line.split("\t")
        if run_id in numbers:	# an artifact whose run is unknown is left alone
            apks.append((numbers[run_id], artifact_id, int(size)))
    apks.sort(reverse=True)

    newest = {n for n, _, _ in apks[:KEEP_NEWEST]}
    kept = [a for a in apks if a[0] in newest or a[0] % MILESTONE_EVERY == 1]
    dropped = [a for a in apks if a not in kept]
    print(f"APKs: {len(apks)}; keeping {len(kept)} ({sum(s for _, _, s in kept) / 1e6:.0f} MB): "
          f"{', '.join(str(n) for n, _, _ in sorted(kept))}")
    print(f"deleting {len(dropped)} ({sum(s for _, _, s in dropped) / 1e6:.0f} MB): "
          f"{', '.join(str(n) for n, _, _ in sorted(dropped))}")
    if dry_run:
        print("(dry run: nothing deleted)")
        return
    failed = 0
    for number, artifact_id, _ in dropped:
        r = subprocess.run(["gh", "api", "-X", "DELETE", f"repos/{repo}/actions/artifacts/{artifact_id}"],
                           capture_output=True, text=True)
        if r.returncode != 0:
            failed += 1
            print(f"build {number}: not deleted: {r.stderr.strip()}")
    print(f"deleted {len(dropped) - failed} of {len(dropped)}")


if __name__ == "__main__":
    main()
