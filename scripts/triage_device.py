# Classifies a device request: already supported, a table entry in a known driver (pid-add), an
# auto-detect family, or a capture still needed. The rules are in device_request.py and
# pid_targets.json; the workflow does the GitHub calls. Works on any text the app produces
# (the "No battery info" copy, the in-app request summary or a --dump). Usage:
#   python3 scripts/triage_device.py --body-file request.txt [--repo-root .] [--text]
import argparse
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from device_request import classify  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--body-file", required=True, help="the request text, or - for stdin")
parser.add_argument("--repo-root", default=".")
parser.add_argument("--text", action="store_true", help="print the comment instead of JSON")
arguments = parser.parse_args()

if arguments.body_file == "-":
    body = sys.stdin.read()
else:
    body = pathlib.Path(arguments.body_file).read_text(encoding="utf-8", errors="replace")
result = classify(pathlib.Path(arguments.repo_root), body)
if arguments.text:
    print(f"[{result['classification']}] {result.get('title', '')}\n\n{result['comment']}")
else:
    print(json.dumps(result, indent=1))
