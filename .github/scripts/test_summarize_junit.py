import tempfile
import unittest
from pathlib import Path

from summarize_junit import format_annotations, format_summary, main, parse_junit


SAMPLE_JUNIT = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="Linux-c++" tests="3" failures="1" disabled="0" skipped="1" time="14.5">
    <testcase name="fast_pass" classname="fast_pass" time="0.25" status="run"/>
    <testcase name="slow_fail" classname="slow_fail" time="12.34" status="fail">
        <failure message="Failed"/>
        <system-out>-- Test 1: Alpha --
PASS: 0.01 sec
-- Test 2: Beta --
test_beta.tiri:42:5: expected 1 | got 2
stack traceback:
\ttest_beta.tiri:42: in function &lt;test_beta.tiri:30&gt;
FAIL: 0.02 sec
</system-out>
    </testcase>
    <testcase name="skipped_case" classname="skipped_case" time="0.0" status="notrun">
        <skipped/>
    </testcase>
</testsuite>
"""


class SummarizeJUnitTests(unittest.TestCase):
    def test_parse_and_format_summary(self):
        with tempfile.TemporaryDirectory() as directory:
            junit_file = Path(directory) / "junit.xml"
            junit_file.write_text(SAMPLE_JUNIT, encoding="utf-8")

            summary = parse_junit(junit_file)
            self.assertEqual((summary.tests, summary.passed, summary.failed, summary.skipped), (3, 1, 1, 1))
            self.assertAlmostEqual(summary.wall_time, 14.5)

            markdown = format_summary("Gating CTests", summary, top_slow=2)
            self.assertIn("**1** passed, **1** failed, **1** skipped (3 total, 14.5s)", markdown)
            self.assertIn("`slow_fail`", markdown)
            self.assertIn("expected 1 \\| got 2", markdown)
            self.assertIn("Slowest 2 tests", markdown)

            errors = format_annotations("Gating CTests", summary, advisory=False)
            self.assertEqual(len(errors), 1)
            self.assertTrue(errors[0].startswith("::error title=Gating CTests::slow_fail (12.34s):"))

            warnings = format_annotations("Advisory HTTP CTests", summary, advisory=True)
            self.assertEqual(len(warnings), 1)
            self.assertTrue(warnings[0].startswith("::warning title=Advisory HTTP CTests::slow_fail"))

    def test_missing_file_returns_zero(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertEqual(main(["Gating CTests", str(Path(directory) / "missing.xml")]), 0)

    def test_malformed_xml_returns_zero(self):
        with tempfile.TemporaryDirectory() as directory:
            bad_file = Path(directory) / "bad.xml"
            bad_file.write_text("<testsuite><broken>", encoding="utf-8")
            self.assertEqual(main(["Gating CTests", str(bad_file)]), 0)


if __name__ == "__main__":
    unittest.main()
