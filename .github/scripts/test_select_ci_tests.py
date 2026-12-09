import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import call, patch

from select_ci_tests import discover_count, prepare_run, select_event, select_paths, select_pull_request


class PathSelectionTests(unittest.TestCase):
    def test_mapped_paths(self):
        cases = (
            ([b"src/network/CMakeLists.txt", b"src/network/tests/fixture\xff"], ("suite_network",)),
            ([b"src/http/http.cpp", b"src/websocket/ws_frame.cpp"], ("suite_network",)),
            ([b"src/webrtc/ice/ice.cpp", b"src/backstage/backstage.cpp"], ("suite_network",)),
            ([b"src/display/display.tdl"], ("suite_graphics",)),
            ([b"src/vector/vector.cpp", b"src/svg/parser.cpp", b"src/filter/filter.cpp"], ("suite_graphics",)),
            ([b"src/font/font.cpp", b"src/image/image.cpp", b"src/document/document.cpp"], ("suite_graphics",)),
            ([b"src/scintilla/scintilla.cpp"], ("suite_graphics",)),
            ([b"src/xml/xml.cpp", b"src/xquery/xquery.cpp"], ("suite_xml",)),
            ([b"tools/tiri_lsp/server.tiri"], ("suite_tiri_lsp",)),
            ([b"src/network/test\nfile", b"src/display/driver.cpp"], ("suite_graphics", "suite_network")),
            ([b"src/xquery/eval.cpp", b"tools/tiri_lsp/tests/test_hover.tiri"], ("suite_tiri_lsp", "suite_xml")),
        )
        for paths, suites in cases:
            with self.subTest(paths=paths):
                result = select_paths(paths)
                self.assertEqual(result.mode, "targeted")
                self.assertEqual(result.suites, suites)

    def test_unmapped_paths_override_mapped_paths(self):
        paths = (
            b"src/core/lib_objects.cpp",
            b"src/tiri/CMakeLists.txt",
            b"include/kotuku/modules/network.h",
            b"CMakeLists.txt",
            b"CMakePresets.json",
            b".github/workflows/ci.yml",
            b".gitmodules",
            b"tools/flute.tiri",
            b"src/networking/foo.cpp",
            b"readme.md",
        )
        for path in paths:
            with self.subTest(path=path):
                result = select_paths([b"src/network/CMakeLists.txt", path])
                self.assertEqual(result.mode, "full")
                self.assertEqual(result.suites, ())

    def test_empty_diff(self):
        result = select_paths([])
        self.assertEqual(result.mode, "full")
        self.assertIn("empty", result.reason)

    def test_push_to_master_skips_git(self):
        with patch("select_ci_tests.git") as git:
            result = select_event("push", "refs/heads/master", None, None)
            self.assertEqual(result.mode, "full")
            self.assertIn("master", result.reason)
            git.assert_not_called()

    def test_unavailable_diff(self):
        results = [b"merge base head\n", subprocess.CalledProcessError(1, "git diff")]
        with patch("select_ci_tests.git", side_effect=results):
            result = select_pull_request("merge", "base", "head")
        self.assertEqual(result.mode, "full")
        self.assertIn("could not diff", result.reason)


class MergeCommitTests(unittest.TestCase):
    def git(self, repo, *args):
        return subprocess.check_output(["git", "-C", str(repo), *args], stderr=subprocess.PIPE).decode().strip()

    def test_first_parent_and_cross_module_rename(self):
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory)
            self.git(repo, "init", "-q", "-b", "master")
            self.git(repo, "config", "user.name", "CTest selector test")
            self.git(repo, "config", "user.email", "ci@example.invalid")
            self.git(repo, "config", "commit.gpgsign", "false")

            old = repo / "src/network/socket.cpp"
            old.parent.mkdir(parents=True)
            old.write_text("test\n", encoding="utf-8")
            self.git(repo, "add", ".")
            self.git(repo, "commit", "-qm", "Initial file")
            self.git(repo, "branch", "feature")

            # This file is present on base only. Comparing to the second parent would select full mode.
            (repo / "CMakeLists.txt").touch()
            self.git(repo, "add", ".")
            self.git(repo, "commit", "-qm", "Change shared build files on base")
            base = self.git(repo, "rev-parse", "HEAD")

            self.git(repo, "switch", "-q", "feature")
            new = repo / "src/display/socket.cpp"
            new.parent.mkdir()
            self.git(repo, "mv", str(old.relative_to(repo)), str(new.relative_to(repo)))
            self.git(repo, "commit", "-qm", "Move file across suites")
            head = self.git(repo, "rev-parse", "HEAD")
            self.git(repo, "switch", "-q", "master")
            self.git(repo, "merge", "-q", "--no-ff", "-m", "Merge feature", "feature")
            merge = self.git(repo, "rev-parse", "HEAD")

            shallow = repo / "depth-two"
            self.git(repo, "clone", "-q", "--depth=2", repo.as_uri(), str(shallow))
            result = select_pull_request(merge, base, head, shallow)
            self.assertEqual(result.suites, ("suite_graphics", "suite_network"))
            # A re-run against a regenerated merge commit may carry a newer first parent than event.base.sha.
            stale_base_result = select_pull_request(merge, "0" * 40, head, shallow)
            self.assertEqual(stale_base_result.suites, ("suite_graphics", "suite_network"))
            self.assertEqual(select_pull_request(head, base, head, shallow).mode, "full")
            self.assertEqual(select_pull_request(merge, head, base, shallow).mode, "full")

            missing_parents = repo / "depth-one"
            self.git(repo, "clone", "-q", "--depth=1", repo.as_uri(), str(missing_parents))
            self.assertEqual(select_pull_request(merge, base, head, missing_parents).mode, "full")


class DiscoveryTests(unittest.TestCase):
    @patch("select_ci_tests.discover_count")
    def test_union_discovers_each_label_and_checks_http(self, discover):
        selection = select_paths([b"src/network/a", b"src/display/b"])
        discover.side_effect = [10, 5, 14, 2]
        run, proposed = prepare_run(selection, enable_targeted=True)
        self.assertEqual(run.selection, selection)
        self.assertEqual((run.gating_count, run.http_count), (14, 2))
        self.assertIsNone(proposed)
        self.assertEqual(discover.call_args_list, [
            call("ci", "^suite_graphics$"),
            call("ci", "^suite_network$"),
            call("ci", "^(suite_graphics|suite_network)$"),
            call("ci-http", "^suite_network$"),
        ])

    @patch("select_ci_tests.discover_count")
    def test_graphics_skips_http(self, discover):
        discover.return_value = 10
        run, _ = prepare_run(select_paths([b"src/display/a"]), enable_targeted=True)
        discover.assert_called_once_with("ci", "^suite_graphics$")
        self.assertFalse(run.selection.run_http)
        self.assertIsNone(run.http_count)

    @patch("select_ci_tests.discover_count")
    def test_empty_gating_label_falls_back(self, discover):
        selection = select_paths([b"src/network/a", b"src/display/b"])
        discover.side_effect = [10, 0, 40, 4]
        run, proposed = prepare_run(selection, enable_targeted=True)
        self.assertEqual(run.selection.mode, "full")
        self.assertIn("no tests for suite_network", run.selection.reason)
        self.assertEqual((run.gating_count, run.http_count), (40, 4))
        self.assertIsNone(proposed)

    @patch("select_ci_tests.discover_count")
    def test_http_discovery_failure_or_empty_label_falls_back(self, discover):
        for unavailable in (None, 0):
            with self.subTest(unavailable=unavailable):
                discover.side_effect = [5, unavailable, 40, 4]
                run, _ = prepare_run(select_paths([b"src/network/a"]), enable_targeted=True)
                self.assertEqual(run.selection.mode, "full")
                self.assertIn("ci-http", run.selection.reason)
                self.assertEqual((run.gating_count, run.http_count), (40, 4))

    @patch("select_ci_tests.discover_count")
    def test_reporting_keeps_full_execution(self, discover):
        discover.side_effect = [5, 2, 40, 4]
        run, proposed = prepare_run(select_paths([b"src/network/a"]), enable_targeted=False)
        self.assertEqual(run.selection.mode, "full")
        self.assertEqual((run.gating_count, run.http_count), (40, 4))
        self.assertEqual((proposed.gating_count, proposed.http_count), (5, 2))

    def test_discover_count_logs_stderr_on_failure(self):
        error = subprocess.CalledProcessError(1, ["ctest"], stderr=b"No such preset: ci\n")
        stderr = io.StringIO()
        with patch("select_ci_tests.subprocess.check_output", side_effect=error), patch("sys.stderr", stderr):
            self.assertIsNone(discover_count("ci", "^suite_network$"))
        self.assertIn("No such preset: ci", stderr.getvalue())


if __name__ == "__main__":
    unittest.main()
