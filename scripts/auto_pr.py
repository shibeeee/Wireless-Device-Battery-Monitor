# Applies the change for a pid-add request: the driver table entry, plus a test vector and a README
# entry when the target defines them. It re-checks the request itself, so it never trusts an earlier
# step, and it verifies every edit before reporting success. Pure standard library; the workflow
# does the git and GitHub calls. Usage:
#   python3 scripts/auto_pr.py --body-file request.txt --issue 123 [--fixes 123,456] [--repo-root .] [--dry-run]
# Prints JSON: branch, title, body, commit_message, files, target, confidence.
import argparse
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from device_request import (  # noqa: E402
    classify, find_block_close, find_pair, load_config, strip_comments, table_span,
)


NEWLINES = {}  # path -> the file's own line ending, restored on write


def read(path):
    text = path.read_bytes().decode("utf-8")
    crlf = text.count("\r\n")
    if crlf and crlf != text.count("\n"):
        NEWLINES[str(path)] = None  # mixed endings: leave the bytes alone
        return text
    NEWLINES[str(path)] = "\r\n" if crlf else "\n"
    return text.replace("\r\n", "\n")


def write(path, text):
    newline = NEWLINES.get(str(path), "\n")
    path.write_bytes((text if newline is None else text.replace("\n", newline)).encode("utf-8"))


def fill(template, values):
    return template.format(**values)


def insert_table_entry(source, target, values):
    """Adds one entry to the driver table: on its own line in a multi-line table, inline in a
    one-line table. Keeps the table's indentation and trailing comma style."""
    opening, closing = table_span(source, target["table"])
    entry = fill(target["entry"], values)
    if "\n" not in source[opening:closing]:  # one-line table: "{ { a }, { b } };"
        inline = re.sub(r"\s*//.*$", "", entry).rstrip(",")
        head = source[:closing].rstrip()
        sep = "" if head.endswith(",") else ","
        return f"{head}{sep} {inline} " + source[closing:]
    line_start = source.rfind("\n", 0, closing) + 1
    body_lines = [l for l in source[opening + 1:line_start].splitlines() if l.strip()]
    indent = re.match(r"[ \t]*", body_lines[-1]).group(0) if body_lines else "    "
    # The last entry needs a comma before ours.
    before = source[:line_start].rstrip("\n")
    code = re.sub(r"\s*//[^\n]*$", "", before.splitlines()[-1]).rstrip()
    if code.endswith("}") and not code.endswith("},"):
        last = before.rfind(code)
        before = before[:last] + code + "," + before[last + len(code):]
    return before + "\n" + indent + entry + "\n" + source[line_start:]


def insert_test_entry(source, test, values):
    marker = source.find(test["list_marker"])
    if marker < 0:
        raise ValueError(f"test marker {test['list_marker']!r} not found")
    opening = source.index("{", marker)
    closing = find_block_close(source, opening)
    before = source[:closing].rstrip()
    if not before.endswith("}"):
        raise ValueError("the test list does not end with an entry")
    line_start = before.rfind("\n") + 1
    indent = re.match(r"[ \t]*", before[line_start:]).group(0)
    updated = f"{before},\n{indent}" + fill(test["entry"], values) + source[closing:]
    if test.get("count_regex"):
        updated = re.sub(test["count_regex"], lambda m: f"{int(m.group(1)) + 1}{m.group(2)}", updated, count=1)
    return updated


def insert_readme_entry(source, readme, values):
    lines = source.splitlines(keepends=True)
    for index, line in enumerate(lines):
        if not line.startswith(readme["row_prefix"]):
            continue
        position = line.find(readme["insert_before"])
        if position < 0:
            raise ValueError(f"README marker {readme['insert_before']!r} not found")
        lines[index] = line[:position] + fill(readme["entry"], values) + line[position:]
        return "".join(lines)
    raise ValueError(f"README row {readme['row_prefix']!r} not found")


def verify_driver(source, target, vid, pid):
    """The new entry must be inside the table exactly once, and the table must still be balanced."""
    opening, closing = table_span(source, target["table"])
    table = strip_comments(source[opening:closing + 1]).upper()
    if len(re.findall(rf"0X{vid}\s*,\s*0X{pid}", table)) != 1:
        raise ValueError("the entry is not in the table exactly once")
    if source.count("{") != source.count("}"):
        raise ValueError("unbalanced braces after the edit")


def build_body(result, target, values, fix_lines, skipped):
    evidence = {"vendor_tested": f"vendor `{values['vid']}` already has a hardware-tested entry in this driver",
                "vendor_in_table": f"vendor `{values['vid']}` is already in `{target['table']}`",
                "product_hint": f"the product name (\"{result.get('product') or result['device_name']}\") matches the driver's receivers"}
    lines = [
        *fix_lines, "",
        f"Adds **{values['name']}** (`{values['vid']}:{values['pid']}`) to the {target.get('label', values['target'])} driver.",
        "",
        "Opened by the device-request bot after a maintainer approved it. **Draft until someone reads a real battery level with it.**",
        "",
        "### Why this driver",
        "",
        f"- HID layout from the request: {', '.join(f'`{m}`' for m in result['matched'])}",
        *[f"- {evidence[e]}" for e in result["evidence"] if not (e == "vendor_in_table" and "vendor_tested" in result["evidence"])],
        f"- Confidence: **{result['confidence']}**",
        "",
        "### What changed",
        "",
        f"- `{target['driver_file']}`: one `{target['table']}` entry. The driver's read-only query, matching and timeouts are unchanged.",
    ]
    if "test" in target and "test" not in skipped:
        lines.append(f"- `{target['test']['file']}`: the new id in the receiver test list.")
    if "readme" in target and "readme" not in skipped:
        lines.append("- `README.md`: the device in the supported list, marked untested.")
    for part, why in skipped.items():
        lines.append(f"- Skipped the {part} edit: {why}. Add it by hand if needed.")
    lines += [
        "",
        "### To test",
        "",
        "1. Download the build from this pull request's checks (Artifacts).",
        "2. Run it with the device connected and awake. The level should match the vendor's app.",
        "3. Reply on the linked issue with the level you saw, or that nothing showed.",
    ]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--body-file", required=True)
    parser.add_argument("--issue", type=int, required=True)
    parser.add_argument("--fixes", default="", help="other open issues for the same device, comma separated")
    parser.add_argument("--repo-root", default=".")
    parser.add_argument("--dry-run", action="store_true", help="report the change without writing files")
    arguments = parser.parse_args()

    root = pathlib.Path(arguments.repo_root)
    body = pathlib.Path(arguments.body_file).read_text(encoding="utf-8", errors="replace")
    result = classify(root, body)
    if result["classification"] != "pid-add":
        raise SystemExit(f"not a pid-add request ({result['classification']}): {result.get('comment', '')}")
    target = load_config(root)["targets"][result["target"]]
    vid, pid = result["vid"], result["pid"]
    values = {"vid": vid, "pid": pid, "name": result["device_name"], "issue": arguments.issue, "target": result["target"]}

    driver_path = root / target["driver_file"]
    driver = read(driver_path)
    if find_pair(vid, pid, strip_comments(driver).upper()):
        raise SystemExit(f"{vid}:{pid} is already in {target['driver_file']}")
    driver = insert_table_entry(driver, target, values)
    verify_driver(driver, target, vid, pid)
    changes = {target["driver_file"]: driver}

    skipped = {}
    if "test" in target:
        try:
            path = root / target["test"]["file"]
            changes[target["test"]["file"]] = insert_test_entry(read(path), target["test"], values)
        except (OSError, ValueError) as error:
            skipped["test"] = str(error)
    if "readme" in target:
        try:
            changes["README.md"] = insert_readme_entry(read(root / "README.md"), target["readme"], values)
        except (OSError, ValueError) as error:
            skipped["readme"] = str(error)

    if not arguments.dry_run:
        for name, text in changes.items():
            write(root / name, text)

    issues = [n.strip() for n in arguments.fixes.split(",") if n.strip().isdigit()]
    issues = [str(arguments.issue)] + [n for n in issues if n != str(arguments.issue)]
    subject = f"Add {values['name']} ({vid}:{pid}) to the {result['target']} driver"
    print(json.dumps({
        "branch": f"device/{vid.lower()}-{pid.lower()}",
        "title": subject,
        "commit_message": subject,
        "body": build_body(result, target, values, [f"Fixes #{n}" for n in issues], skipped),
        "files": list(changes),
        "target": result["target"],
        "confidence": result["confidence"],
        "skipped": skipped,
    }, indent=1))


if __name__ == "__main__":
    main()
