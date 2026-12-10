"""Select and verify CTest suites for the revision built by CI."""

import json
import os
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path


PATH_SUITES = {
    b"src/network/": "suite_network",
    b"src/http/": "suite_network",
    b"src/websocket/": "suite_network",
    b"src/webrtc/": "suite_network",
    b"src/backstage/": "suite_network",
    b"src/display/": "suite_graphics",
    b"src/font/": "suite_graphics",
    b"src/image/": "suite_graphics",
    b"src/vector/": "suite_graphics",
    b"src/svg/": "suite_graphics",
    b"src/filter/": "suite_graphics",
    b"src/document/": "suite_graphics",
    b"src/scintilla/": "suite_graphics",
    b"src/xml/": "suite_xml",
    b"src/xquery/": "suite_xml",
    b"tools/tiri_lsp/": "suite_tiri_lsp",
}


@dataclass(frozen=True)
class Selection:
    suites: tuple[str, ...]
    reason: str

    @property
    def mode(self):
        return "targeted" if self.suites else "full"

    @property
    def gating_label(self):
        if len(self.suites) == 1:
            return f"^{self.suites[0]}$"
        return "^(" + "|".join(self.suites) + ")$" if self.suites else ""

    @property
    def run_http(self):
        return not self.suites or "suite_network" in self.suites

    @property
    def http_label(self):
        return "^suite_network$" if self.suites and self.run_http else ""


def select_paths(paths):
    suites = set()
    for path in paths:
        for prefix, suite in PATH_SUITES.items():
            if path.startswith(prefix):
                suites.add(suite)
                break
        else:
            return Selection((), "At least one changed path is outside the suite map.")
    if not suites:
        return Selection((), "The pull request diff is empty.")
    return Selection(tuple(sorted(suites)), "All changed paths match the suite map.")


def git(repo, *args):
    return subprocess.check_output(["git", *args], cwd=repo, stderr=subprocess.PIPE, timeout=30)


def select_pull_request(workflow_sha, base_sha, head_sha, repo=Path(".")):
    try:
        revision = git(repo, "rev-list", "--parents", "-n", "1", "HEAD").decode("ascii").split()
    except (OSError, subprocess.SubprocessError, UnicodeError):
        return Selection((), "Git could not inspect the checked-out revision.")
    if len(revision) != 3 or revision[0] != workflow_sha or revision[2] != head_sha or revision[1] == head_sha:
        return Selection((), "The checkout does not match the expected pull request merge commit and parents.")

    try:
        diff = git(repo, "diff", "--name-only", "-z", "--no-renames", revision[1], "HEAD", "--")
    except (OSError, subprocess.SubprocessError):
        return Selection((), "Git could not diff the pull request against its first parent.")
    return select_paths(diff.split(b"\0")[:-1])


def select_event(event_name, ref, workflow_sha, event_path):
    if event_name == "push" and ref == "refs/heads/master":
        return Selection((), "Every push to master runs the full suite.")
    if event_name != "pull_request":
        return Selection((), "Suite selection applies to pull requests.")
    try:
        pull_request = json.loads(Path(event_path).read_bytes())["pull_request"]
        base_sha, head_sha = (pull_request[parent]["sha"] for parent in ("base", "head"))
    except (OSError, ValueError, KeyError, TypeError):
        return Selection((), "The pull request event could not supply the expected merge parents.")
    return select_pull_request(workflow_sha, base_sha, head_sha)


def discover_count(preset, label=""):
    command = ["ctest", "--preset", preset, "--show-only=json-v1"]
    if label:
        command.extend(["-L", label])
    try:
        result = subprocess.check_output(command, stderr=subprocess.PIPE, timeout=30)
        inventory = json.loads(result)
        if inventory.get("kind") == "ctestInfo" and isinstance(inventory.get("tests"), list):
            return len(inventory["tests"])
        print(f"Warning: unexpected CTest JSON response for {preset} ({label or 'all'}).", file=sys.stderr)
    except subprocess.CalledProcessError as exc:
        detail = exc.stderr.decode("utf-8", errors="replace").strip() if exc.stderr else str(exc)
        print(f"Warning: CTest discovery failed for {preset} ({label or 'all'}): {detail}", file=sys.stderr)
    except (OSError, subprocess.SubprocessError, ValueError, AttributeError) as exc:
        print(f"Warning: CTest discovery failed for {preset} ({label or 'all'}): {exc}", file=sys.stderr)
    return None


@dataclass(frozen=True)
class TestRun:
    selection: Selection
    gating_count: int | None
    http_count: int | None


def discover_targeted(selection):
    counts = []
    for suite in selection.suites:
        count = discover_count("ci", f"^{suite}$")
        if not count:
            return None, discovery_reason("ci", suite, count)
        counts.append(count)

    gating = counts[0] if len(counts) == 1 else discover_count("ci", selection.gating_label)
    if not gating:
        return None, discovery_reason("ci", "the suite union", gating)
    http = None
    if selection.run_http:
        http = discover_count("ci-http", selection.http_label)
        if not http:
            return None, discovery_reason("ci-http", "suite_network", http)
    return TestRun(selection, gating, http), ""


def discovery_reason(preset, label, count):
    if count is None:
        return f"CTest discovery failed for {label} in {preset}."
    return f"CTest discovery found no tests for {label} in {preset}."


def prepare_run(selection, enable_targeted):
    proposed = None
    if selection.suites:
        proposed, fallback = discover_targeted(selection)
        if proposed and enable_targeted:
            return proposed, None
        selection = Selection((), fallback or "Reporting mode runs the full suite.")
    return TestRun(selection, discover_count("ci"), discover_count("ci-http")), proposed


def count_text(count):
    return "unavailable" if count is None else str(count)


def main():
    selection = select_event(
        os.environ.get("GITHUB_EVENT_NAME"),
        os.environ.get("GITHUB_REF"),
        os.environ.get("GITHUB_SHA"),
        os.environ.get("GITHUB_EVENT_PATH"),
    )
    run, proposed = prepare_run(selection, os.environ.get("CI_TEST_SELECTION") == "targeted")
    summary = [
        "### CI test selection",
        "",
        f"- Execution mode — {run.selection.mode}. {run.selection.reason}",
    ]
    if selection.suites:
        summary.append(f"- Requested suites — {', '.join(selection.suites)}")
    summary.append(f"- Gating tests — {count_text(run.gating_count)}")
    http = count_text(run.http_count) if run.selection.run_http else "skipped"
    summary.append(f"- Advisory HTTP tests — {http}")
    if proposed:
        summary.append(
            f"- Proposed targeted counts — {proposed.gating_count} gating, {proposed.http_count or 0} advisory HTTP"
        )
    report = "\n".join(summary) + "\n"
    print(report, end="")
    if summary_path := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(summary_path, "a", encoding="utf-8") as file:
            file.write(report)
    if output_path := os.environ.get("GITHUB_OUTPUT"):
        outputs = {
            "mode": run.selection.mode,
            "suites": " ".join(run.selection.suites),
            "reason": run.selection.reason,
            "gating_label": run.selection.gating_label,
            "http_label": run.selection.http_label,
            "run_http": "true" if run.selection.run_http else "false",
        }
        with open(output_path, "a", encoding="utf-8") as file:
            for name, value in outputs.items():
                file.write(f"{name}={value}\n")


if __name__ == "__main__":
    main()
