import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import release_report as report


class ReleaseReport(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.output = self.root / "report"
        self.repo = "example/Lumina"
        self.sha = "abc123" * 6 + "4567"
        self.event = {"action": "published", "repository": {"full_name": self.repo},
                      "release": {"id": 23, "tag_name": "v1.0"}}
        self.release = {"body": "Changes\n\n- Initial notes", "assets": [],
                        "draft": False, "tag_name": "v1.0"}
        for _, folder, files in report.SUITES:
            path = self.root / folder
            path.mkdir()
            for name in files:
                (path / name).write_text('<testsuite tests="2" failures="0" skipped="1">'
                                         '<testcase status="run"/><testcase><skipped/></testcase>'
                                         '</testsuite>')
        coverage = self.root / "cpp-coverage"
        (coverage / "coverage.html").write_text("report")
        (coverage / "coverage.json").write_text(json.dumps({
            "line_total": 10, "line_covered": 8, "branch_total": 3,
            "branch_covered": 2, "function_total": 10, "function_covered": 10,
        }))
        (coverage / "coverage.no-throw.html").write_text("filtered")
        (coverage / "coverage.no-throw.json").write_text(json.dumps({
            "branch_total": 2, "branch_covered": 2,
        }))
        self.text = report.build(self.root, self.output, "Test run")

    def test_summary_and_public_files(self):
        self.assertIn("Branches | 2 / 3 | **66.7%**", self.text)
        self.assertIn("Branches excluding exception edges | 2 / 2 | **100.0%**", self.text)
        self.assertIn("Ubuntu · Clang | 2 | 2", self.text)
        self.assertIn("**Total** | **11** | **11**", self.text)
        with zipfile.ZipFile(self.output / "coverage.zip") as archive:
            self.assertEqual(set(archive.namelist()), {"coverage.html", "coverage.json",
                                                       "coverage.no-throw.html", "coverage.no-throw.json"})

    def test_invalid_filtered_coverage(self):
        path = self.root / "cpp-coverage/coverage.no-throw.json"
        for covered, total in ((0, 0), (3, 3), (2, 4), (0, 2)):
            with self.subTest(covered=covered, total=total):
                path.write_text(json.dumps({"branch_covered": covered, "branch_total": total}))
                with self.assertRaises(ValueError):
                    report.build(self.root, self.output, "test")
        path.unlink()
        with self.assertRaises(FileNotFoundError):
            report.build(self.root, self.output, "test")

    def test_ctest_disabled_and_runtime_skip(self):
        path = self.root / "skips.xml"
        path.write_text('<testsuite tests="3" disabled="1" skipped="1">'
                        '<testcase status="run"/><testcase status="disabled"/>'
                        '<testcase status="notrun"><skipped/></testcase></testsuite>')
        self.assertEqual(report.counts(path), (1, 2))

    def test_invalid_coverage(self):
        path = self.root / "cpp-coverage/coverage.json"
        data = json.loads(path.read_text())
        for total in (0, 1):
            data["branch_total"] = total
            path.write_text(json.dumps(data))
            with self.assertRaises(ValueError):
                report.build(self.root, self.output, "Test run")

    def test_missing_or_failed_suite(self):
        path = self.root / "release-tests-windows/windows.xml"
        for xml in ('<testsuite tests="0"/>', '<testsuite tests="1"><testcase><failure/></testcase></testsuite>',
                    '<testsuite tests="1"><testcase><skipped/></testcase></testsuite>'):
            path.write_text(xml)
            with self.assertRaises(ValueError):
                report.build(self.root, self.output, "Test run")
        path.unlink()
        with self.assertRaises(FileNotFoundError):
            report.build(self.root, self.output, "Test run")

    def test_notes_preserve_content_on_both_sides(self):
        old = report.update_notes("Intro", "Previous") + "\n\nChangelog"
        new = report.update_notes(old, "New summary")
        self.assertTrue(new.startswith("Intro\n\n") and new.endswith("\n\nChangelog"))
        self.assertNotIn("Previous", new)
        self.assertEqual(report.update_notes(new, "New summary"), new)
        for body in (report.START, report.END, new + new, report.END + report.START):
            with self.assertRaises(ValueError):
                report.update_notes(body, self.text)

    @patch("release_report.subprocess.run")
    @patch("release_report.api")
    def test_rerun_and_manual_edits(self, api, run):
        def upload(args, check):
            self.assertTrue(check)
            archive = Path(args[-1])
            self.assertEqual(archive.name, f"lumina-coverage-{self.sha[:12]}.zip")
            self.assertTrue(archive.is_file())
            self.release["assets"].append({"name": archive.name, "state": "uploaded",
                                           "size": 123, "browser_download_url": "https://example.org/report"})
            self.release["body"] += "\nManual edit"

        def respond(path, payload=None):
            if path.endswith("/commits/tags/v1.0"):
                return {"sha": self.sha}
            self.assertEqual(path, "repos/example/Lumina/releases/23")
            if payload is not None:
                self.assertEqual(set(payload), {"body"})
                self.release.update(payload)
            return self.release.copy()

        api.side_effect = respond
        run.side_effect = upload
        for _ in range(2):
            report.publish(self.event, self.repo, self.sha, self.output)
        run.assert_called_once()
        self.assertEqual(sum(len(c.args) == 2 for c in api.call_args_list), 1)
        self.assertIn("Manual edit", self.release["body"])
        self.assertIn("https://example.org/report", self.release["body"])

    @patch("release_report.subprocess.run")
    @patch("release_report.api")
    def test_immutable_release_and_moved_tag(self, api, run):
        api.side_effect = [{"sha": self.sha}, dict(self.release, immutable=True), {}]
        report.publish(self.event, self.repo, self.sha, self.output)
        self.assertIn("Actions run", api.call_args.args[1]["body"])
        api.reset_mock()
        api.side_effect = [{"sha": "other"}]
        with self.assertRaises(ValueError):
            report.publish(self.event, self.repo, self.sha, self.output)
        api.assert_called_once()
        run.assert_not_called()

    @patch("release_report.subprocess.run")
    @patch("release_report.api")
    def test_unpublished_or_renamed_release(self, api, run):
        for release in (dict(self.release, draft=True), dict(self.release, tag_name="v2.0")):
            api.side_effect = [{"sha": self.sha}, release]
            with self.assertRaises(ValueError):
                report.publish(self.event, self.repo, self.sha, self.output)
        run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
