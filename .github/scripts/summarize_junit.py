"""Summarize CTest JUnit XML output for GitHub Actions job summaries and annotations."""

import argparse
import os
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class CaseResult:
    name: str
    time: float
    status: str
    failed: bool
    skipped: bool
    detail: str


@dataclass(frozen=True)
class SuiteSummary:
    tests: int
    passed: int
    failed: int
    skipped: int
    wall_time: float
    cases: tuple[CaseResult, ...]


def extract_detail(case):
    for tag in ("failure", "error"):
        node = case.find(tag)
        if node is not None:
            message = (node.attrib.get("message") or node.attrib.get("type") or "").strip()
            break
    else:
        message = case.attrib.get("status", "").strip()

    system_out = case.findtext("system-out") or ""
    raw_lines = [line for line in system_out.splitlines() if line.strip()]
    for index, line in enumerate(raw_lines):
        if line.strip().startswith("FAIL:"):
            for prev in reversed(raw_lines[:index]):
                stripped = prev.strip()
                if prev.startswith(("\t", "    ")) or stripped.startswith(("stack traceback:", "-- Test ")):
                    continue
                return stripped
            break
    return message or "Failed"


def parse_junit(path):
    root = ET.fromstring(Path(path).read_bytes())
    suites = root.findall("testsuite") if root.tag == "testsuites" else [root]
    cases = []
    wall_time = 0.0
    for suite in suites:
        try:
            wall_time += float(suite.attrib.get("time", "0") or 0)
        except ValueError:
            pass
        for case in suite.findall("testcase"):
            name = case.attrib.get("name", "<unnamed>")
            try:
                duration = float(case.attrib.get("time", "0") or 0)
            except ValueError:
                duration = 0.0
            status = case.attrib.get("status", "run")
            skipped = case.find("skipped") is not None or status in ("notrun", "disabled", "skipped")
            failed = (
                case.find("failure") is not None
                or case.find("error") is not None
                or status == "fail"
            )
            detail = extract_detail(case) if failed else ""
            cases.append(CaseResult(name, duration, status, failed, skipped, detail))

    failed_count = sum(1 for c in cases if c.failed)
    skipped_count = sum(1 for c in cases if c.skipped and not c.failed)
    passed_count = len(cases) - failed_count - skipped_count
    return SuiteSummary(len(cases), passed_count, failed_count, skipped_count, wall_time, tuple(cases))


def escape_cell(text, max_len=160):
    compact = " ".join(text.split())
    if len(compact) > max_len:
        compact = compact[: max_len - 1] + "…"
    return compact.replace("|", "\\|")


def escape_annotation(text, max_len=240):
    compact = " ".join(text.split())
    if len(compact) > max_len:
        compact = compact[: max_len - 1] + "…"
    return compact.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def format_summary(title, summary, top_slow=10):
    lines = [
        f"### {title}",
        "",
        (
            f"- Results — **{summary.passed}** passed, **{summary.failed}** failed, "
            f"**{summary.skipped}** skipped ({summary.tests} total, {summary.wall_time:.1f}s)"
        ),
    ]

    failures = [case for case in summary.cases if case.failed]
    if failures:
        lines.extend([
            "",
            "| Failed test | Time | Detail |",
            "| --- | ---: | --- |",
        ])
        for case in failures:
            lines.append(f"| `{escape_cell(case.name)}` | {case.time:.2f}s | {escape_cell(case.detail)} |")

    if top_slow > 0 and summary.cases:
        slowest = sorted(summary.cases, key=lambda c: (-c.time, c.name))[:top_slow]
        lines.extend([
            "",
            f"<details><summary>Slowest {len(slowest)} tests</summary>",
            "",
            "| Test | Time |",
            "| --- | ---: |",
        ])
        for case in slowest:
            lines.append(f"| `{escape_cell(case.name)}` | {case.time:.2f}s |")
        lines.extend(["", "</details>"])

    return "\n".join(lines) + "\n"


def format_annotations(title, summary, advisory=False):
    level = "warning" if advisory else "error"
    annotations = []
    for case in summary.cases:
        if case.failed:
            detail = escape_annotation(f"{case.name} ({case.time:.2f}s): {case.detail}")
            annotations.append(f"::{level} title={escape_annotation(title)}::{detail}")
    return annotations


def main(argv=None):
    parser = argparse.ArgumentParser(description="Summarize a CTest JUnit XML report.")
    parser.add_argument("title", help="Heading for the summary section.")
    parser.add_argument("junit_path", help="Path to the JUnit XML file.")
    parser.add_argument("--top", type=int, default=10, help="Number of slowest tests to list.")
    parser.add_argument("--advisory", action="store_true", help="Emit warning annotations instead of errors.")
    args = parser.parse_args(argv)

    path = Path(args.junit_path)
    if not path.is_file():
        return 0

    try:
        summary = parse_junit(path)
    except (OSError, ET.ParseError) as exc:
        print(f"Warning: could not parse JUnit report {path}: {exc}", file=sys.stderr)
        return 0

    report = format_summary(args.title, summary, top_slow=args.top)
    print(report, end="")
    for annotation in format_annotations(args.title, summary, advisory=args.advisory):
        print(annotation)
    if summary_path := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(summary_path, "a", encoding="utf-8") as file:
            file.write("\n" + report)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
