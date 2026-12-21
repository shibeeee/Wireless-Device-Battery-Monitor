# Shared logic for the device-request bot: reading a request, matching it against the drivers and
# deciding what to do with it. Pure standard library and no network, so it runs the same in the
# GitHub workflow and on a maintainer's machine (for example on a request sent from the app).
#
# A request can be any of the formats the app produces:
#   - the "No battery info" copy:   Device: ... / Type: ... / IDs 3554:FA09 / HID: if1 FF02:0002 20/20/0, ...
#   - the in-app request summary:   the same "ifN PAGE:USAGE in/out/feat" entries
#   - a `BatteryHub.exe --dump`:     rows like "3554:FA09   1  FF02:0002     20  20   0   2.4G Wireless Receiver"
#
# The per-driver rules live in scripts/pid_targets.json, so a new driver table needs no code here.
import json
import pathlib
import re

IDS_LINE = re.compile(r"^\s*IDs?\s*:?\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})\b", re.M)
IF_ENTRY = re.compile(r"\bif(-?\d+)\s+([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})\s+(\d+)/(\d+)/(\d+)")
DUMP_ROW = re.compile(
    r"^\s*([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})\s+(-?\d+)\s+([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})"
    r"\s+(\d+)\s+(\d+)\s+(\d+)[ \t]*([^\r\n]*)$",
    re.M,
)
ANY_PAIR = re.compile(r"\b([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})\b")
NAME_LINE = re.compile(r"^\s*Device\s*:\s*(.+?)\s*$", re.M)
TYPE_LINE = re.compile(r"^\s*Type\s*:\s*(\w+)", re.M)
SAFE_NAME = re.compile(r"[^A-Za-z0-9 ._()+/&-]")


class Request:
    """What a request says about one device."""

    def __init__(self, vid=None, pid=None, collections=None, product="", name="", kind="", candidates=None):
        self.vid = vid
        self.pid = pid
        self.collections = collections or []
        self.product = product
        self.name = name
        self.kind = kind
        self.candidates = candidates or []  # other VID:PIDs when the request does not say which one

    @property
    def key(self):
        return f"{self.vid}:{self.pid}" if self.vid else ""


def _collection(iface, page, usage, inl, outl, feat):
    return {"iface": int(iface), "page": int(page, 16), "usage": int(usage, 16),
            "in": int(inl), "out": int(outl), "feat": int(feat)}


def parse(body):
    """Reads one request. The device is the `IDs` line when there is one; a dump without it must
    hold exactly one vendor-channel device, otherwise the candidates are returned for a human."""
    body = body.replace("\r\n", "\n")
    name_match = NAME_LINE.search(body)
    type_match = TYPE_LINE.search(body)
    request = Request(name=name_match.group(1) if name_match else "",
                      kind=type_match.group(1).lower() if type_match else "")

    rows = [(m.group(1).upper(), m.group(2).upper(), m) for m in DUMP_ROW.finditer(body)]
    ids = IDS_LINE.search(body)
    if ids:
        request.vid, request.pid = ids.group(1).upper(), ids.group(2).upper()
    elif rows:
        vendor = sorted({(v, p) for v, p, m in rows if int(m.group(4), 16) >= 0xFF00})
        if len(vendor) == 1:
            request.vid, request.pid = vendor[0]
        else:
            request.candidates = [f"{v}:{p}" for v, p in vendor] or sorted({f"{v}:{p}" for v, p, _ in rows})
            if len(request.candidates) == 1:
                request.vid, request.pid = request.candidates[0].split(":")
                request.candidates = []
    else:
        pair = ANY_PAIR.search(body)
        if pair:
            request.vid, request.pid = pair.group(1).upper(), pair.group(2).upper()
    if not request.vid:
        return request

    seen = set()
    if ids or not rows:  # "ifN" entries describe the device of the IDs line
        for m in IF_ENTRY.finditer(body):
            c = _collection(*m.groups())
            seen.add(tuple(c.values()))
            request.collections.append(c)
    for v, p, m in rows:
        if (v, p) != (request.vid, request.pid):
            continue
        c = _collection(*m.group(3, 4, 5, 6, 7, 8))
        if tuple(c.values()) not in seen:
            seen.add(tuple(c.values()))
            request.collections.append(c)
        if not request.product and m.group(9).strip():
            request.product = m.group(9).strip()
    return request


def sanitize_name(name, vid, pid):
    """A device name that is safe in a C++ comment, a Markdown table and a commit subject."""
    name = re.sub(r"\s+", " ", SAFE_NAME.sub("", re.sub(r"\s", " ", name or ""))).strip(" .-")
    return name[:50].strip() or f"Device {vid}:{pid}"


# ---- configuration ------------------------------------------------------------------------------

def load_config(root):
    path = pathlib.Path(root) / "scripts/pid_targets.json"
    if not path.exists():
        return {"wildcard_vendors": {}, "targets": {}}
    config = json.loads(path.read_text(encoding="utf-8"))
    config.setdefault("wildcard_vendors", {})
    config.setdefault("targets", {})
    return config


def _length_ok(rule, value):
    if rule is None:
        return True
    if isinstance(rule, int):
        return value == rule
    rule = str(rule).strip()
    if rule.startswith(">="):
        return value >= int(rule[2:])
    if rule.startswith("<="):
        return value <= int(rule[2:])
    return value == int(rule)


def layout_matches(layout, collection):
    pages = layout["page"] if isinstance(layout["page"], list) else [layout["page"]]
    if collection["page"] not in [int(p, 16) for p in pages]:
        return False
    if collection["usage"] != int(layout["usage"], 16):
        return False
    if "iface" in layout and collection["iface"] != layout["iface"]:
        return False
    return all(_length_ok(layout.get(k), collection[k]) for k in ("in", "out", "feat"))


def matching_collections(target, collections):
    return [c for c in collections if any(layout_matches(l, c) for l in target["layout"])]


# ---- driver source ------------------------------------------------------------------------------

def strip_comments(source):
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    return re.sub(r"//[^\n]*", "", source)


def find_pair(vid, pid, text):
    """True when the VID and PID sit together: "3554:F5F7", 0x3554F5F7, `0x3554, 0xF5F7` or
    `0x3554, { 0xF5F7 ...`. `text` must be upper case."""
    patterns = (f"{vid}:{pid}", f"0X{vid}{pid}", rf"0X{vid}\s*,\s*0X{pid}", rf"0X{vid}\s*,\s*\{{\s*0X{pid}")
    return any(re.search(p, text) for p in patterns)


def driver_index(root):
    """Driver sources without comments, upper case, for an exact VID:PID lookup."""
    return {
        path.name: strip_comments(path.read_text(encoding="utf-8", errors="replace")).upper()
        for path in sorted((pathlib.Path(root) / "src/drivers").glob("*.cpp"))
        if path.name != "autodetect.cpp"  # the family engine lists no devices
    }


def find_block_close(source, opening):
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return index
    raise ValueError("unclosed block")


def table_span(source, table):
    match = re.search(r"\b" + re.escape(table) + r"\s*\[\s*\]\s*=\s*\{", source)
    if not match:
        raise ValueError(f"table {table} not found")
    opening = source.index("{", match.start())
    return opening, find_block_close(source, opening)


def table_vendors(root, target):
    """Vendor ids already in the target's table: every entry, and the ones not marked untested."""
    source = (pathlib.Path(root) / target["driver_file"]).read_text(encoding="utf-8", errors="replace")
    opening, closing = table_span(source, target["table"])
    every, tested = set(), set()
    for line in source[opening:closing + 1].splitlines():
        for vid in re.findall(r"\{\s*0x([0-9A-Fa-f]{4})\s*,\s*0x[0-9A-Fa-f]{4}", line):
            every.add(vid.upper())
            if "untested" not in line.lower():
                tested.add(vid.upper())
    return every, tested


# ---- families (opt-in auto-detect) --------------------------------------------------------------

FAMILY_SPEC = re.compile(
    r'\{\s*L"([^"]+)",\s*"([^"]+)",\s*DeviceKind::\w+,\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+),\s*(true|false),\s*(\w+)'
)
PREDICATE = re.compile(r"bool\s+(\w+)\(const HidColl& c\)\s*\{(.*?)\n\}", re.S)
LENGTH = re.compile(r"c\.(inLen|outLen|featLen)\(\)\s*==\s*(\d+)")
PAGE_USAGE = re.compile(r"c\.page\(\)\s*==\s*(0x[0-9A-Fa-f]+)\s*&&\s*c\.usage\(\)\s*==\s*(0x[0-9A-Fa-f]+)")
LENGTH_KEYS = {"inLen": "in", "outLen": "out", "featLen": "feat"}


def read_families(root):
    path = pathlib.Path(root) / "src/drivers/autodetect.cpp"
    if not path.exists():
        return []
    source = path.read_text(encoding="utf-8", errors="replace")
    predicates = {}
    for name, body in PREDICATE.findall(source):
        pages = PAGE_USAGE.findall(body)
        predicates[name] = {
            "lengths": {LENGTH_KEYS[f]: int(v) for f, v in LENGTH.findall(body)},
            "page": int(pages[0][0], 16) if pages else None,
            "usage": int(pages[0][1], 16) if pages else None,
        }
    families = []
    for label, _, page, usage, strong, predicate in FAMILY_SPEC.findall(source):
        spec = predicates.get(predicate, {"lengths": {}, "page": None, "usage": None})
        families.append({
            "label": label,
            "page": spec["page"] if spec["page"] is not None else int(page, 16),
            "usage": spec["usage"] if spec["usage"] is not None else int(usage, 16),
            "strong": strong == "true",
            "lengths": spec["lengths"],
        })
    return families


def match_family(families, collections):
    for family in families:
        for c in collections:
            if c["page"] != family["page"] or c["usage"] != family["usage"]:
                continue
            if all(family["lengths"].get(k, c[k]) == c[k] for k in ("in", "out", "feat")):
                return family, "exact"
            if family["strong"] and family["page"] >= 0xFF00:
                return family, "relaxed"
    return None, None


# ---- classification -----------------------------------------------------------------------------

def evaluate_target(root, name, target, request, wildcard_vendors):
    """Returns a candidate dict when the request fits this driver well enough, else a reason string."""
    hits = matching_collections(target, request.collections)
    if not hits:
        return None, "no collection with the driver's layout"
    every, tested = table_vendors(root, target)
    text = f"{request.product} {request.name}".lower()
    hints = [h for h in target.get("product_hints", []) if h.lower() in text]
    evidence = []
    if request.vid in tested:
        evidence.append("vendor_tested")
    if request.vid in every:
        evidence.append("vendor_in_table")
    if hints:
        evidence.append("product_hint")
    if request.vid in target.get("exclude_vendors", []):
        return None, f"vendor {request.vid} is excluded for this driver"
    # A vendor that another driver scans as a whole only goes to this table when the table already
    # holds that vendor (e.g. a 3434 Keychron keyboard is never sent to the SONiX dongle table).
    if request.vid in wildcard_vendors and request.vid not in every:
        return None, f"vendor {request.vid} belongs to the {wildcard_vendors[request.vid]} driver"
    needed = target.get("require_any", ["vendor_in_table", "product_hint"])
    if not any(e in evidence for e in needed):
        return None, "the layout matches, but nothing else points at this driver (" + " or ".join(needed) + " needed)"
    confidence = "high" if ("vendor_tested" in evidence or "product_hint" in evidence) else "medium"
    return {"target": name, "label": target.get("label", name), "collections": hits, "evidence": evidence,
            "hints": hints, "confidence": confidence}, None


def fmt_collection(c):
    return f"if{c['iface']} {c['page']:04X}:{c['usage']:04X} {c['in']}/{c['out']}/{c['feat']}"


def classify(root, body):
    """Decides what a request needs. Returns a dict the workflow and auto_pr.py use."""
    root = pathlib.Path(root)
    request = parse(body)
    if not request.vid:
        if request.candidates:
            listed = ", ".join(f"`{c}`" for c in request.candidates[:8])
            comment = (f"This dump has several devices ({listed}). Add a line `IDs VID:PID` with the one you mean, "
                       "or use the app's tray menu -> \"No battery info\" -> your device.")
        else:
            comment = "No `VID:PID` found. Use the app's tray menu -> \"No battery info\" -> your device, and paste the copied text."
        return {"classification": "needs-info", "labels": ["device-request", "status:needs-info"], "comment": comment}

    config = load_config(root)
    wildcard = {k.upper(): v for k, v in config["wildcard_vendors"].items()}
    key = request.key
    name = sanitize_name(request.name or request.product, request.vid, request.pid)
    result = {
        "device_key": key, "vid": request.vid, "pid": request.pid, "device_name": name,
        "product": request.product, "title": f"{name} ({key})",
        "collections": [fmt_collection(c) for c in request.collections],
    }
    labels = ["device-request", f"device:{request.vid}-{request.pid}".lower()]

    listed_in = sorted(n for n, text in driver_index(root).items() if find_pair(request.vid, request.pid, text))
    if listed_in:
        return {**result, "classification": "listed", "labels": labels + ["status:supported"], "comment": (
            f"`{key}` is already in the driver source ({', '.join(listed_in[:3])}). If the app still shows no battery, "
            "update to the latest release; if it is the latest, attach a `BatteryHub.exe --dump`.")}

    if not request.collections:
        return {**result, "classification": "needs-info", "labels": labels + ["status:needs-info"], "comment": (
            f"`{key}` came without its HID layout. Paste the text the app copies (tray menu -> \"No battery info\" -> "
            "your device) or a `BatteryHub.exe --dump`.")}

    candidates, reasons = [], {}
    for target_name, target in config["targets"].items():
        candidate, reason = evaluate_target(root, target_name, target, request, wildcard)
        if candidate:
            candidates.append(candidate)
        else:
            reasons[target_name] = reason

    if len(candidates) > 1:
        names = ", ".join(f"**{c['label']}**" for c in candidates)
        return {**result, "classification": "needs-review", "labels": labels + ["status:needs-review"],
                "candidates": [c["target"] for c in candidates], "comment": (
                    f"`{key}` fits more than one driver ({names}). A maintainer has to pick one.")}

    if candidates:
        c = candidates[0]
        why = {"vendor_tested": f"vendor `{request.vid}` already has a hardware-tested entry in this driver",
               "vendor_in_table": f"vendor `{request.vid}` is already in this driver's table",
               "product_hint": "the product name matches (" + ", ".join(f"\"{h}\"" for h in c["hints"]) + ")"}
        reasons_text = "; ".join(why[e] for e in c["evidence"] if not (e == "vendor_in_table" and "vendor_tested" in c["evidence"]))
        family_note = f" The {wildcard[request.vid]} driver also scans this vendor id." if request.vid in wildcard else ""
        return {**result, "classification": "pid-add", "labels": labels + ["status:pid-add", f"confidence:{c['confidence']}"],
                "target": c["target"], "confidence": c["confidence"], "evidence": c["evidence"],
                "matched": [fmt_collection(m) for m in c["collections"]], "comment": (
                    f"`{key}` looks like a device for the **{c['label']}** driver: it has the driver's HID layout "
                    f"({', '.join(fmt_collection(m) for m in c['collections'])}) and {reasons_text}.{family_note}\n\n"
                    f"Confidence: **{c['confidence']}**. A maintainer can add the `auto-pr` label to open a draft pull "
                    "request with the table entry; it then needs one battery reading on real hardware before merging.")}

    if request.vid in wildcard:
        return {**result, "classification": "wildcard", "labels": labels + ["status:supported"], "comment": (
            f"The {wildcard[request.vid]} driver scans every product of vendor id `{request.vid}`, so `{key}` should "
            "already be read. If it is not, attach a `BatteryHub.exe --dump`.")}

    family, how = match_family(read_families(root), request.collections)
    if family:
        detail = "same page, usage and report lengths" if how == "exact" else "same vendor channel, other report lengths"
        return {**result, "classification": "family" if how == "exact" else "family-relaxed",
                "labels": labels + ["status:auto-detect"], "comment": (
                    f"`{key}` matches the **{family['label']}** auto-detect family ({detail}). Turn on the app's "
                    "auto-detect option and check whether the level shows; reply here with the result.")}

    near = [f"{n}: {r}" for n, r in reasons.items() if r and not r.startswith("no collection")]
    near_text = ("\n\nClose matches that were rejected:\n" + "\n".join(f"- {n}" for n in near)) if near else ""
    return {**result, "classification": "needs-capture", "labels": labels + ["status:needs-capture"], "comment": (
        f"No driver or family fits `{key}` yet. This needs one capture of the vendor's own app reading the battery "
        "(Wireshark with USBPcap while the app shows the level). Once the query and reply are known, it can be added."
        + near_text)}
