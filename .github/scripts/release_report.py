"""Build a per-commit quality report and update an existing GitHub release."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from urllib.parse import quote
import xml.etree.ElementTree as ET
import zipfile

START = "<!-- lumina-quality-start -->"
END = "<!-- lumina-quality-end -->"

# Each row groups the CTest suites from one job. Names match the uploaded artifacts.
SUITES = (
    ("Windows · MSVC", "release-tests-windows", ("windows.xml",)),
    ("Ubuntu · GCC", "release-tests-ubuntu-latest-g++", ("main.xml", "bounded.xml")),
    ("Ubuntu · Clang", "release-tests-ubuntu-latest-clang++", ("main.xml", "bounded.xml")),
    ("macOS · Apple Clang", "release-tests-macos-latest-clang++", ("main.xml", "bounded.xml")),
    ("macOS · ASan + UBSan", "release-tests-address,undefined", ("runtime.xml", "extra.xml")),
    ("macOS · TSan", "release-tests-thread", ("runtime.xml",)),
    ("Ubuntu · GCC coverage", "cpp-coverage", ("coverage.tests.xml",)),
)


def counts(path):
    suite = ET.parse(path).getroot()
    tests = suite.findall("testcase")
    if suite.tag != "testsuite" or not tests or len(tests) != int(suite.attrib["tests"]):
        raise ValueError(f"Empty or incomplete test results in {path}")
    if any(int(suite.get(k, 0)) for k in ("failures", "errors")) or any(
        t.find("failure") is not None or t.find("error") is not None for t in tests
    ):
        raise ValueError(f"Failed tests in {path}")
    skipped = sum(t.find("skipped") is not None or t.get("status") in ("notrun", "disabled")
                  for t in tests)
    if skipped != int(suite.get("skipped", 0)) + int(suite.get("disabled", 0)):
        raise ValueError(f"Inconsistent skip count in {path}")
    if skipped == len(tests):
        raise ValueError(f"No tests executed in {path}")
    return len(tests) - skipped, skipped


def coverage_table(directory):
    full = json.loads((directory / "coverage.json").read_text())
    filtered = json.loads((directory / "coverage.no-throw.json").read_text())
    lines = ["| Metric | Covered | Coverage |", "|---|---:|---:|"]
    for data, key, name in ((full, "line", "Lines"), (full, "function", "Functions"),
                            (full, "branch", "Branches"),
                            (filtered, "branch", "Branches excluding exception edges")):
        n, total = data[key + "_covered"], data[key + "_total"]
        if not (0 <= n <= total and total > 0):
            raise ValueError(f"Invalid {name} coverage")
        lines.append(f"| {name} | {n:,} / {total:,} | **{100*n/total:.1f}%** |")
    removed = full["branch_total"] - filtered["branch_total"]
    if not 0 <= full["branch_covered"] - filtered["branch_covered"] <= removed:
        raise ValueError("Filtered branch counts are inconsistent with the full report")
    lines += ["", "Both branch metrics use the same test run. Only the last row excludes "
              "edges marked as throws by GCC (`gcovr --exclude-throw-branches`)."]
    return "\n".join(lines)


def render(directory, rows, platform, links):
    lines = ["## Quality report", "", links, "", f"### Coverage · {platform}", "",
             coverage_table(directory)]
    lines += ["", "### CTest results", "", "| Configuration | Passed | Skipped |",
              "|---|---:|---:|"]
    for label, passed, skipped in rows:
        lines.append(f"| {label} | {passed} | {skipped} |")
    lines.append(f"| **Total** | **{sum(p for _, p, _ in rows)}** | **{sum(s for _, _, s in rows)}** |")
    lines += ["", "Counts include repeated tests across configurations and exclude retries."]
    return "\n".join(lines)


def build(results, output, links, *, suites=SUITES, platform="Ubuntu 24.04 · GCC · Debug"):
    rows = []
    for label, folder, files in suites:
        runs = [counts(results / folder / name) for name in files]
        rows.append((label, sum(p for p, _ in runs), sum(s for _, s in runs)))
    directory = results / "cpp-coverage"
    if not all((directory / name).is_file() for name in ("coverage.html", "coverage.no-throw.html")):
        raise ValueError("Missing HTML coverage report")
    text = render(directory, rows, platform, links)
    output.mkdir(exist_ok=True)
    (output / "quality.md").write_text(text + "\n")
    with zipfile.ZipFile(output / "coverage.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(directory.glob("coverage.*")):
            if path.suffix in (".json", ".css", ".html"):
                archive.write(path, path.name)
    return text


def update_notes(body, summary):
    block = f"{START}\n{summary.strip()}\n{END}"
    if START not in body and END not in body:
        return body + ("\n\n" if body else "") + block
    if body.count(START) != 1 or body.count(END) != 1 or body.index(START) > body.index(END):
        raise ValueError("Ambiguous quality report markers in release notes")
    return body[:body.index(START)] + block + body[body.index(END) + len(END):]


def api(path, payload=None):
    args = ["gh", "api", path]
    if payload is not None:
        args += ["--method", "PATCH", "--input", "-"]
    return json.loads(subprocess.check_output(
        args, input=json.dumps(payload).encode() if payload is not None else None))


def publish(event, repo, sha, output):
    if event.get("action") != "published" or event["repository"]["full_name"] != repo:
        raise ValueError("Expected a published release in the current repository")
    tag = event["release"]["tag_name"]
    endpoint = f"repos/{repo}/releases/{event['release']['id']}"
    commit = api(f"repos/{repo}/commits/tags/{quote(tag, safe='')}")
    if commit["sha"] != sha:
        raise ValueError("Release tag moved after testing")

    def current_release():
        release = api(endpoint)
        if release["draft"] or release["tag_name"] != tag:
            raise ValueError("Release is no longer published under the tested tag")
        return release

    release = current_release()
    summary = (output / "quality.md").read_text()
    update_notes(release.get("body") or "", summary)  # Validate before uploading.
    if not release.get("immutable"):
        name = f"lumina-coverage-{sha[:12]}.zip"

        def find_asset(data):
            return next((a for a in data["assets"] if a["name"] == name), None)

        asset = find_asset(release)
        if asset is None:
            archive = output / name
            shutil.copyfile(output / "coverage.zip", archive)
            subprocess.run(["gh", "release", "upload", "--repo", repo, "--",
                            tag, str(archive)], check=True)
            release = current_release()
            asset = find_asset(release)
        if not asset or asset["state"] != "uploaded" or not asset["size"]:
            raise ValueError("Coverage archive upload is incomplete")
        summary += f"\n\n[Download the coverage report]({asset['browser_download_url']})"
    else:
        summary += "\nThe detailed report is available in the Actions run while artifacts are retained."
    body = release.get("body") or ""
    new_body = update_notes(body, summary)
    if new_body != body:
        api(endpoint, {"body": new_body})


if __name__ == "__main__":
    repo, sha = os.environ["GITHUB_REPOSITORY"], os.environ["GITHUB_SHA"]
    output = Path("report")
    if sys.argv[1:] == ["coverage"]:
        print("## Coverage · Ubuntu 24.04 · GCC · Debug\n")
        print(coverage_table(Path("checks")))
    elif sys.argv[1:] == ["build"]:
        base = f"{os.environ['GITHUB_SERVER_URL']}/{repo}"
        links = (f"[Commit {sha[:12]}]({base}/commit/{sha}) · "
                 f"[Actions run]({base}/actions/runs/{os.environ['GITHUB_RUN_ID']})")
        report = build(Path("results"), output, links)
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as f:
            print(report, file=f)
    elif sys.argv[1:] == ["publish"] and os.environ["GITHUB_EVENT_NAME"] == "release":
        publish(json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text()), repo, sha, output)
    else:
        sys.exit("Expected coverage, build or a published release event")
