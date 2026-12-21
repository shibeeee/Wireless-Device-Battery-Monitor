# Device-request bot

The bot reads device requests on GitHub and says what each one needs. It only changes code when a
maintainer asks it to.

## What happens to a request

1. Someone clicks a device under **No battery info** in the tray menu. The app copies its details and
   opens the request form; they paste and submit. A `BatteryHub.exe --dump` pasted into an issue works too.
2. The bot (`.github/workflows/device-triage.yml`, job `triage`) decides one of:

   | Verdict | Meaning |
   |---|---|
   | `listed` | The VID:PID is already in a driver. |
   | `wildcard` | A driver reads every product of that vendor, so it should already work. |
   | `pid-add` | It fits a known driver's table. Confidence `high` or `medium`. |
   | `needs-review` | It fits more than one driver; a maintainer picks. |
   | `family` / `family-relaxed` | The opt-in auto-detect option should read it. |
   | `needs-capture` | Nothing fits; a USB capture of the vendor app is needed. |
   | `needs-info` | No VID:PID or no HID layout in the request. |

   It renames the issue only if it still has the form's default title, sets `status:` labels, groups
   requests for the same device with a `device:vid-pid` label, and keeps **one** comment up to date.
3. For a `pid-add`, a maintainer adds the **`auto-pr`** label. The `auto-pr` job checks that the person
   has write access, re-checks the request, adds the table entry (plus a test entry and a README entry
   when the driver has them), verifies the edit and opens a **draft** pull request. A later request
   for the same device is added to that pull request's `Fixes` lines.

The bot never merges anything. A draft becomes ready once someone reads a real battery level with it.

## When a request counts as `pid-add`

All of these must hold:

- one of the request's HID collections has the driver's exact layout (page, usage, report lengths);
- at least one piece of extra evidence from the driver's `require_any` list:
  - `vendor_in_table`: the vendor id already has an entry in that driver's table;
  - `product_hint`: the product name contains one of the driver's `product_hints`;
- the vendor is not owned by a whole-vendor driver (`wildcard_vendors`), unless the table already has it;
- no other driver fits as well.

Confidence is `high` when the vendor already has a hardware-tested entry (no "untested" comment) or
the product name matched, otherwise `medium`.

The SONiX target needs `vendor_in_table` because its layout, `FF60:0061` with 33-byte reports, is
also QMK's raw HID channel, which every QMK keyboard has (see the closed Keychron PRs #4137 to #4146).

## Adding a driver

Add an entry under `targets` in `scripts/pid_targets.json`:

```json
"mydriver": {
    "label": "Shown in comments and pull requests",
    "driver_file": "src/drivers/mydriver.cpp",
    "table": "kReceivers",
    "entry": "{{ 0x{vid}, 0x{pid} }},  // {name} (issue #{issue}, hardware untested)",
    "layout": [ { "page": ["FF02", "FF04"], "usage": "0002", "in": ">=20", "out": 20, "feat": 0 } ],
    "require_any": ["vendor_in_table", "product_hint"],
    "product_hints": ["2.4G Wireless Receiver"],
    "test":   { "file": "tests/x.cpp", "list_marker": "for (auto id : {", "entry": "{{0x{vid}, 0x{pid}}}" },
    "readme": { "row_prefix": "| **My vendor", "insert_before": " | Read-only", "entry": "; {name} (`{vid}:{pid}`)" }
}
```

- `entry` is a Python format string with `{vid}`, `{pid}`, `{name}` and `{issue}`; double the braces of
  the C++ code. One-line tables get the entry inline, without its comment.
- Lengths are a number (exact), `">=N"` or `"<=N"`; leave one out to accept any value. Add `"iface"` to
  require an interface.
- `test` and `readme` are optional. If their marker is missing, the pull request is still opened and
  says what was skipped.
- Add a case to `scripts/test_device_bot.py` and run it:
  `python3 -m unittest discover -s scripts -p test_device_bot.py`

## Running it by hand

The scripts need only Python 3 and work on any text the app produces, including requests sent from
the app's own request window:

```
python3 scripts/triage_device.py --body-file request.txt --text
python3 scripts/auto_pr.py --body-file request.txt --issue 123 --dry-run
```
