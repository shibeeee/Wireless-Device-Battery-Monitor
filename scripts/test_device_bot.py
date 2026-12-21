# Tests for the device-request bot. Runs against the real driver sources, on a copy for the edits.
#   python3 -m unittest discover -s scripts -p "test_device_bot.py"
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))
import device_request as dr  # noqa: E402

COPY = """Device: {name}
Type: keyboard
IDs {ids}
HID: {hid}"""


def copy_text(ids, hid, name="Test Keyboard"):
    return COPY.format(ids=ids, hid=hid, name=name)


class ParseTests(unittest.TestCase):
    def test_app_copy(self):
        r = dr.parse(copy_text("342d:e999", "if1 FF60:0061 33/33/0, if0 0001:0006 8/0/0"))
        self.assertEqual(r.key, "342D:E999")
        self.assertEqual(r.name, "Test Keyboard")
        self.assertEqual(r.kind, "keyboard")
        self.assertEqual([(c["page"], c["in"]) for c in r.collections], [(0xFF60, 33), (0x0001, 8)])

    def test_dump_with_one_vendor_device(self):
        dump = ("VID:PID    IF  UsagePg:Usage  In  Out Feat  Product\n"
                "046D:C548   0  0001:0002       8   0   0   USB Receiver\n"
                "3554:FA99   1  FF02:0002      20  20   0   2.4G Wireless Receiver\n"
                "3554:FA99   0  0001:0006       8   0   0   2.4G Wireless Receiver\n")
        r = dr.parse(dump)
        self.assertEqual(r.key, "3554:FA99")
        self.assertEqual(r.product, "2.4G Wireless Receiver")
        self.assertEqual(len(r.collections), 2)

    def test_dump_with_several_devices_asks(self):
        dump = ("3554:FA99   1  FF02:0002      20  20   0   A\n"
                "342D:E999   1  FF60:0061      33  33   0   B\n")
        r = dr.parse(dump)
        self.assertIsNone(r.vid)
        self.assertEqual(r.candidates, ["342D:E999", "3554:FA99"])
        self.assertEqual(dr.classify(ROOT, dump)["classification"], "needs-info")

    def test_ids_line_picks_the_device_in_a_dump(self):
        dump = ("IDs 342D:E999\n"
                "3554:FA99   1  FF02:0002      20  20   0   A\n"
                "342D:E999   2  FF60:0061      33  33   0   B\n")
        r = dr.parse(dump)
        self.assertEqual(r.key, "342D:E999")
        self.assertEqual([c["iface"] for c in r.collections], [2])
        self.assertEqual(r.product, "B")

    def test_name_is_made_safe(self):
        self.assertEqual(dr.sanitize_name("Evil */ `x` | name‮", "1234", "5678"), "Evil / x name")
        self.assertEqual(dr.sanitize_name("", "1234", "5678"), "Device 1234:5678")
        self.assertLessEqual(len(dr.sanitize_name("x" * 200, "1234", "5678")), 50)


class ClassifyTests(unittest.TestCase):
    def classify(self, ids, hid, name="Test Keyboard"):
        return dr.classify(ROOT, copy_text(ids, hid, name))

    def test_qmk_keyboard_is_not_sent_to_sonix(self):
        # The closed Keychron PRs #4137-#4146: QMK raw HID looks exactly like a SONiX dongle.
        r = self.classify("3434:0850", "if1 FF60:0061 33/33/0", "Keychron Q5 Max")
        self.assertNotEqual(r["classification"], "pid-add")
        self.assertEqual(r["classification"], "wildcard")

    def test_unknown_vendor_with_qmk_layout_needs_capture(self):
        r = self.classify("ABCD:1234", "if1 FF60:0061 33/33/0", "Some QMK Board")
        self.assertEqual(r["classification"], "needs-capture")
        self.assertIn("sonix", r["comment"])  # tells the maintainer why SONiX was rejected

    def test_sonix_vendor_new_pid(self):
        r = self.classify("342D:E999", "if1 FF60:0061 33/33/0, if0 0001:0006 8/0/0")
        self.assertEqual(r["classification"], "pid-add")
        self.assertEqual(r["target"], "sonix")
        self.assertEqual(r["confidence"], "medium")  # 342D entries are all hardware untested
        self.assertIn("status:pid-add", r["labels"])

    def test_tested_vendor_is_high_confidence(self):
        r = self.classify("0C45:ABCD", "if3 FF60:0061 33/33/0")
        self.assertEqual((r["classification"], r["confidence"]), ("pid-add", "high"))

    def test_aula_by_product_name(self):
        r = self.classify("4321:0001", "if1 FF02:0002 20/20/0", "2.4G Wireless Receiver")
        self.assertEqual((r["classification"], r["target"], r["confidence"]), ("pid-add", "aula", "high"))

    def test_aula_vendor_inside_a_wildcard_vendor(self):
        # 3554 is scanned by the Kysona driver, but AULA's table already has 3554 receivers.
        r = self.classify("3554:FA99", "if1 FF02:0002 20/20/0", "Keyboard")
        self.assertEqual((r["classification"], r["target"]), ("pid-add", "aula"))

    def test_layout_alone_is_not_enough(self):
        r = self.classify("4321:0002", "if1 FF02:0002 20/20/0", "Mystery")
        self.assertNotEqual(r["classification"], "pid-add")

    def test_listed(self):
        r = self.classify("05AC:024F", "if3 FF60:0061 33/33/0")
        self.assertEqual(r["classification"], "listed")

    def test_missing_layout(self):
        r = dr.classify(ROOT, "Device: X\nIDs 4321:0003\nHID: (no HID collections found)")
        self.assertEqual(r["classification"], "needs-info")


class ApplyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = pathlib.Path(tempfile.mkdtemp())
        for rel in ("scripts", "src/drivers", "tests"):
            (self.tmp / rel).mkdir(parents=True, exist_ok=True)
        for rel in ("scripts/pid_targets.json", "src/drivers/sonix.cpp", "src/drivers/aula.cpp",
                    "tests/sonix_driver_test.cpp", "README.md"):
            shutil.copy(ROOT / rel, self.tmp / rel)

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def run_auto_pr(self, body, issue=42, fixes=""):
        (self.tmp / "body.txt").write_text(body, encoding="utf-8")
        out = subprocess.run([sys.executable, str(HERE / "auto_pr.py"), "--body-file", str(self.tmp / "body.txt"),
                              "--issue", str(issue), "--fixes", fixes, "--repo-root", str(self.tmp)],
                             capture_output=True, text=True)
        return out

    def test_sonix_edit(self):
        out = self.run_auto_pr(copy_text("342D:E999", "if1 FF60:0061 33/33/0", "Nice Board 75"), fixes="7,42")
        self.assertEqual(out.returncode, 0, out.stderr)
        pr = json.loads(out.stdout)
        self.assertEqual(pr["branch"], "device/342d-e999")
        self.assertEqual(set(pr["files"]), {"src/drivers/sonix.cpp", "tests/sonix_driver_test.cpp", "README.md"})
        self.assertEqual(pr["skipped"], {})
        self.assertTrue(pr["body"].startswith("Fixes #42\nFixes #7\n"))
        driver = (self.tmp / "src/drivers/sonix.cpp").read_text(encoding="utf-8")
        self.assertEqual(driver.count("0x342D, 0xE999"), 1)
        self.assertIn("{ 0x342D, 0xE999, -1 },  // Nice Board 75 (issue #42, hardware untested)", driver)
        test = (self.tmp / "tests/sonix_driver_test.cpp").read_text(encoding="utf-8")
        self.assertIn("{0x342D, 0xE49F},", test)  # the old last entry is kept
        self.assertIn("{0x342D, 0xE999}})", test)  # the new entry is appended
        readme = (self.tmp / "README.md").read_text(encoding="utf-8")
        self.assertIn("; Nice Board 75 (`342D:E999`) | Same battery-only", readme)
        # Running it again must refuse instead of adding a second entry.
        again = self.run_auto_pr(copy_text("342D:E999", "if1 FF60:0061 33/33/0", "Nice Board 75"))
        self.assertNotEqual(again.returncode, 0)

    def test_aula_one_line_table(self):
        out = self.run_auto_pr(copy_text("4321:0001", "if1 FF02:0002 20/20/0", "2.4G Wireless Receiver"))
        self.assertEqual(out.returncode, 0, out.stderr)
        driver = (self.tmp / "src/drivers/aula.cpp").read_text(encoding="utf-8")
        self.assertIn("{ 0x05AC, 0x024F }", driver)  # the old last entry is kept
        self.assertIn("{ 0x4321, 0x0001 } };", driver)  # the new entry is appended

    def test_not_pid_add_is_refused(self):
        out = self.run_auto_pr(copy_text("3434:0850", "if1 FF60:0061 33/33/0"))
        self.assertNotEqual(out.returncode, 0)
        self.assertIn("not a pid-add request", out.stderr)


if __name__ == "__main__":
    unittest.main()
