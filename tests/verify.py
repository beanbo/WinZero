"""Fail on missing, duplicated, disabled, skipped or failed mandatory tests."""
import argparse
import json
import subprocess
import tempfile
from pathlib import Path
from xml.etree import ElementTree

parser = argparse.ArgumentParser()
parser.add_argument("build")
parser.add_argument("--config", default="Release")
parser.add_argument("--ctest", default="ctest")
args = parser.parse_args()
cmd = [args.ctest, "--test-dir", args.build, "-C", args.config]
required = json.loads(Path(__file__).with_name("required.json").read_text())
if args.config == "Release":
    required["package"].extend(["size.minimal","size.showcase"])
actual = json.loads(subprocess.check_output(cmd+["--show-only=json-v1"]))["tests"]
for group in ("unit", "integration", "gui", "stress", "package"):
    names = {t["name"] for t in actual if any(prop["name"] == "LABELS" and group in prop["value"]
                                             for prop in t["properties"])}
    if not required[group] or set(required[group]) - names:
        raise SystemExit(f"missing {group} tests: {set(required[group])-names}")
with tempfile.TemporaryDirectory() as td:
    report = Path(td)/"tests.xml"
    subprocess.run(cmd+["--output-on-failure", "--no-tests=error", "--output-junit", report], check=True)
    tests = ElementTree.parse(report).findall("testcase")
    if (sorted(t.attrib["name"] for t in tests) != sorted(t["name"] for t in actual)
            or any(t.attrib.get("status") != "run" or t.find("skipped") is not None
                   or t.find("failure") is not None for t in tests)):
        raise SystemExit("test count/status mismatch")
