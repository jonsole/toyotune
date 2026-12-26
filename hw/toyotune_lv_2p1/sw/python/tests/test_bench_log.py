"""Tests for bench_log.py. No hardware: a fake stimulator target, and a fake
Toyotune board on python-can's virtual bus, sending frames laid out by the real
toyotune.dbc.

    .venv/Scripts/python.exe -m unittest discover -s tests -v
"""

import contextlib
import csv
import io
import pathlib
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))

import can  # noqa: E402
import bench_log as bl  # noqa: E402

ADDRESS = {"IGT_TimingPeriod": (0x20000100, 4), "IGT_TimingCount": (0x20000104, 4),
           "VRG_Rpm": (0x20000108, 2), "MAP_Millibar": (0x2000010A, 2),
           "Throttle_Percent": (0x2000010C, 1), "Knock_Count": (0x2000010D, 1)}


def fake_symbol(_elf, name):
    return ADDRESS[name]


class FakeTarget:
    """RAM as a dictionary, with a spark measured at every other look."""

    def __init__(self, rpm=3000, degrees=17.9, sparking=True):
        self.ram = {ADDRESS["VRG_Rpm"][0]: rpm, ADDRESS["IGT_TimingCount"][0]: 5}
        self.degrees, self.sparking, self.reads = degrees, sparking, 0
        self.written = []
        self._follow()

    def _follow(self):
        per = 1000000 // (self.ram[ADDRESS["VRG_Rpm"][0]] * 48 // 60)
        self.ram[bl.TCC0_PER] = per
        self.ram[ADDRESS["IGT_TimingPeriod"][0]] = round(
            (self.degrees + 12.5) * (per + 1) / 7.5)

    def read32(self, address):
        self.reads += 1
        if self.sparking and self.reads % 8 == 0:   # always between two polls
            self.ram[ADDRESS["IGT_TimingCount"][0]] += 1
        return self.ram.get(address, 0)

    read16 = read8 = lambda self, address: self.ram.get(address, 0)

    def write16(self, address, value):
        self.written.append((address, value))
        self.ram[address] = value
        self._follow()

    write8 = write16

    def flush(self):
        pass


class FakeBoard(threading.Thread):
    """Telemetry at the DBC's own periods, and the diagnostic reads."""

    def __init__(self, bus, values, memory, slots=8):
        super().__init__(daemon=True)
        self.bus, self.values, self.memory, self.slots = bus, values, memory, slots
        self.frames = [f for f in bl.load_dbc(bl.DBC_PATH).values()
                       if f.name.startswith("TT_Cpu1_") and not f.name.endswith("Raw")]
        self.reading, self.commands = {}, []
        self.telemetry = True
        self.quit = threading.Event()

    def send(self, identifier, data):
        self.bus.send(can.Message(arbitration_id=identifier, data=data,
                                  is_extended_id=False))

    def run(self):
        due = {f.id: 0.0 for f in self.frames}
        while not self.quit.is_set():
            message = self.bus.recv(timeout=0.002)
            if message is not None and message.arbitration_id == bl.DIAG_CMD:
                d = message.data
                address = d[1] << 8 | d[2]
                self.commands.append((d[0], address))
                if d[0] == bl.OP_ADD:
                    if len(self.reading) >= self.slots:
                        self.send(bl.DIAG_RSP, [d[0], 2, d[1], d[2], 0, 0, 0, 0])
                    else:
                        self.reading[address] = [(d[5] << 8 | d[6]) / 1000, 0.0]
                elif d[0] == bl.OP_CANCEL:
                    known = self.reading.pop(address, None)
                    self.send(bl.DIAG_RSP, [d[0], 0 if known else 3, d[1], d[2], 0, 0, 0, 0])
            now = time.monotonic()
            for f in self.frames if self.telemetry else []:
                if now >= due[f.id]:
                    due[f.id] = now + f.period_ms / 1000
                    data = bytearray(8)
                    for s in f.signals:
                        raw = round((self.values.get(s.name, 0) - s.offset) / s.factor)
                        data[s.byte:s.byte + s.length // 8] = raw.to_bytes(
                            s.length // 8, "big", signed=s.signed)
                    self.send(f.id, data)
            for address, timing in list(self.reading.items()):
                if now >= timing[1]:
                    timing[1] = now + timing[0]
                    value = self.memory[address]
                    self.send(bl.DIAG_RSP, [bl.OP_ADD, 0, address >> 8, address & 0xFF,
                                            value >> 8, value & 0xFF, 0, 0])


# 3000 rpm at 130 kPa, knocking: the numbers in test 6c of the plan. The low
# byte of each 8-bit variable is its neighbour, and must be thrown away.
TELEMETRY = {"Rpm": 2998, "Map": 130.0, "Ect": 73.0, "Battery": 12.06,
             "MaxRetardRaw": 134, "KnockRetard": 2.81, "IgnTimingRaw": 129,
             "KnockRetardCyl1": 18.05, "KnockRetardCyl2": 18.05,
             "KnockRetardCyl3": 18.05, "LambdaTrimRaw": 128, "LimiterFlags": 16}
MEMORY = {0x0175: 121, 0x0173: 1080, 0x01B3: 44 << 8 | 0x9A, 0x0218: 85 << 8 | 0x55}


class Arithmetic(unittest.TestCase):
    def test_reference_points_from_the_rom(self):
        self.assertAlmostEqual(bl.commanded_deg(121), 10.0, places=6)   # TE1
        self.assertAlmostEqual(bl.commanded_deg(0x1CD - 7), 49.02, places=2)
        self.assertAlmostEqual(bl.obd_deg(85), 10.0, places=6)
        self.assertAlmostEqual(bl.obd_deg(75), 5.3, places=1)

    def test_measured_angle(self):
        # The plan's 3000 rpm row, less the timer's whole-microsecond steps
        self.assertAlmostEqual(bl.crank_rpm(416), 2997.6, places=1)
        self.assertAlmostEqual(bl.measured_deg(1690, 416), 17.9, places=1)
        self.assertAlmostEqual(bl.measured_deg(856, 416), 2.9, places=1)

    def test_knock_formula(self):
        self.assertAlmostEqual(bl.knock_formula_deg(134, 44, 18.05), 2.81, places=2)
        self.assertEqual(bl.knock_formula_deg(68, 44, 18.05), 0)    # 100 kPa: hidden
        self.assertEqual(bl.knock_band_signal(1500), "KnockRetardCyl1")
        self.assertEqual(bl.knock_band_signal(3000), "KnockRetardCyl2")
        self.assertEqual(bl.knock_band_signal(6000), "KnockRetardCyl3")

    def test_missing_inputs_leave_blanks(self):
        self.assertEqual(bl.derive({"Rpm": 3000, "MeasuredDeg": 5.0}),
                         {"Rpm": 3000, "MeasuredDeg": 5.0})

    def test_warnings(self):
        self.assertEqual(bl.warnings([{"LimiterFlags": 16, "ErrorFlags1": 0}]), [])
        text = " ".join(bl.warnings([{"LimiterFlags": 4, "ErrorFlags1": 0x20,
                                      "Flags46": 0x80}]))
        for word in ("MAP sensor", "second CPU", "limiter"):
            self.assertIn(word, text)


@mock.patch.object(bl, "find_symbol", fake_symbol)
@mock.patch.object(bl, "flash_matches", lambda *_: True)
class StimulatorTest(unittest.TestCase):
    def test_first_look_is_not_a_measurement(self):
        s = bl.Stimulator(FakeTarget(sparking=False), "elf")
        for _ in range(5):
            s.poll()
        self.assertEqual(s.take()["SparkCount"], 0)
        self.assertNotIn("MeasuredDeg", s.take())

    def test_no_repeat_when_the_spark_stops(self):
        target = FakeTarget()
        s = bl.Stimulator(target, "elf")
        for _ in range(20):
            s.poll()
        self.assertAlmostEqual(s.take()["MeasuredDeg"], 17.9, delta=0.05)
        target.sparking = False
        for _ in range(5):
            s.poll()
        s.take()
        self.assertEqual(s.take()["SparkCount"], 0)

    def test_torn_read_is_dropped(self):
        target = FakeTarget(sparking=False)
        s = bl.Stimulator(target, "elf")
        s.poll()
        count, looks = ADDRESS["IGT_TimingCount"][0], iter([6, 7])
        plain = target.read32
        target.read32 = lambda a: next(looks) if a == count else plain(a)
        s.poll()
        self.assertEqual(s.take()["SparkCount"], 0)

    def test_settings_reach_the_right_variables(self):
        target = FakeTarget()
        bl.Stimulator(target, "elf").set(rpm=2000, map=700, throttle=None, knock=0)
        self.assertEqual(target.written, [(ADDRESS["VRG_Rpm"][0], 2000),
                                          (ADDRESS["MAP_Millibar"][0], 700),
                                          (ADDRESS["Knock_Count"][0], 0)])


class ElfTest(unittest.TestCase):
    def setUp(self):
        if not bl.DEFAULT_ELF.is_file():
            self.skipTest("stimulator not built")
        from elftools.elf.elffile import ELFFile
        with open(bl.DEFAULT_ELF, "rb") as handle:
            self.flash = {}
            for s in ELFFile(handle).iter_segments():
                if s["p_type"] == "PT_LOAD" and s["p_filesz"]:
                    self.assertLess(s["p_paddr"], 0x40000, "not in flash")
                    self.flash.update(enumerate(s.data(), s["p_paddr"]))

    def target(self):
        flash = self.flash
        return mock.Mock(read_memory_block8=lambda a, n: [flash.get(a + i, 0xFF)
                                                          for i in range(n)])

    def test_right_build_is_accepted(self):
        bl.Stimulator(self.target(), bl.DEFAULT_ELF)

    def test_one_changed_byte_is_refused(self):
        self.flash[0x500] ^= 1
        with self.assertRaisesRegex(SystemExit, "not running"):
            bl.Stimulator(self.target(), bl.DEFAULT_ELF)

    def test_every_setting_exists_at_the_expected_size(self):
        for symbol, size in bl.Stimulator.SETTINGS.values():
            self.assertEqual(bl.find_symbol(bl.DEFAULT_ELF, symbol)[1], size, symbol)


class BoardTest(unittest.TestCase):
    def setUp(self):
        self.now = 0.0
        self.board = bl.Board(mock.Mock(), clock=lambda: self.now)

    def reply(self, *data):
        self.board.handle(can.Message(arbitration_id=bl.DIAG_RSP, data=data,
                                      is_extended_id=False))

    def test_every_signal_wanted_is_in_the_dbc(self):
        names = {s.name for f in self.board.frames.values() for s in f.signals}
        self.assertEqual(set(bl.SIGNALS) - names, set())

    def test_bytes_and_words(self):
        self.reply(3, 0, 0x01, 0xB3, 44, 0x9A, 0, 0)
        self.reply(3, 0, 0x01, 0x75, 0x01, 0xC6, 0, 0)
        self.assertEqual(self.board.take(), {"EcuKnockRetard": 44, "EcuAdvanceRaw": 0x1C6})

    def test_negative_values(self):
        self.board.handle(can.Message(          # Medium1: Ect first, 0.01 degC
            arbitration_id=0x401, is_extended_id=False,
            data=(-1050).to_bytes(2, "big", signed=True) + bytes(6)))
        self.assertAlmostEqual(self.board.take()["Ect"], -10.5)

    def test_stale_values_disappear(self):
        self.reply(3, 0, 0x01, 0xB3, 44, 0, 0, 0)
        self.now = 1.5
        self.assertEqual(self.board.take(), {})

    def test_refusal_and_strangers(self):
        self.reply(3, 2, 0x01, 0xB3, 0, 0, 0, 0)
        self.reply(3, 0, 0x12, 0x34, 1, 2, 0, 0)        # somebody else's read
        self.reply(1, 0, 0x01, 0x75, 1, 2, 0, 0)        # and a one-shot
        self.assertEqual(self.board.refused, {"EcuKnockRetard": "no free slot"})
        self.assertEqual(self.board.take(), {})


@mock.patch.object(bl, "find_symbol", fake_symbol)
@mock.patch.object(bl, "flash_matches", lambda *_: True)
class WholeRun(unittest.TestCase):
    """The real command, with only the two pieces of hardware replaced."""

    def run_log(self, *arguments, target=None, slots=8, silent=False):
        channel = "t%d" % id(self)
        far = can.Bus(interface="virtual", channel=channel)
        self.fake = FakeBoard(far, TELEMETRY, MEMORY, slots)
        self.fake.telemetry = not silent
        self.fake.start()
        self.session = mock.Mock(target=target or FakeTarget())
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = pathlib.Path(folder.name) / "out.csv"
        text = io.StringIO()
        helper = "pyocd.core.helpers.ConnectHelper.session_with_chosen_probe"
        try:
            with mock.patch(helper, return_value=self.session) as self.connect, \
                    mock.patch.object(bl, "open_bus", side_effect=lambda _: can.Bus(
                        interface="virtual", channel=channel)), \
                    contextlib.redirect_stdout(text):
                for extra in arguments:
                    self.code = bl.main(["log", "--seconds", "1", "--interval", "0.25",
                                         "--settle", "0.6", "--out", str(path), *extra])
                    time.sleep(0.1)
        finally:
            self.fake.quit.set()
            self.fake.join()
            far.shutdown()
        with open(path, newline="", encoding="utf-8") as handle:
            return list(csv.DictReader(handle)), text.getvalue()

    def test_everything_lands_in_the_csv(self):
        rows, text = self.run_log(["--label", "130 kPa", "--rpm", "3000", "--map", "1290"])
        self.assertEqual(self.code, 0)
        self.assertGreaterEqual(len(rows), 3)
        row = rows[-1]
        for name, want, within in (
                ("StimRpm", 2997.6, 0.1), ("MeasuredDeg", 17.9, 0.05), ("Rpm", 2998, 0),
                ("Map", 130, 0.06), ("Battery", 12.06, 0.01), ("CommandedDeg", 10, 0.001),
                ("ObdDeg", 10, 0.001), ("DwellMs", 4.32, 0.001), ("EcuKnockRetard", 44, 0),
                ("KnockRetard", 2.81, 0.01), ("KnockFormulaDeg", 2.81, 0.01),
                ("MeasuredLessCommanded", 7.9, 0.06)):
            self.assertAlmostEqual(float(row[name]), want, delta=within + 1e-9, msg=name)
        self.assertEqual(row["Label"], "130 kPa")
        self.assertGreater(int(row["SparkCount"]), 0)
        self.assertNotIn("WARNING", text)

    def test_attaches_without_halting_and_to_the_right_board(self):
        self.run_log([])
        options = self.connect.call_args.kwargs
        self.assertEqual(options["unique_id"], "ATML2419050200001722")
        self.assertEqual(options["options"]["connect_mode"], "attach")
        self.assertEqual(self.session.target.written, [], "wrote without being asked")

    def test_reads_are_cancelled_and_nothing_is_written_to_the_ecu(self):
        self.run_log([])
        self.assertEqual(self.fake.reading, {})
        self.assertEqual({op for op, _ in self.fake.commands}, {bl.OP_ADD, bl.OP_CANCEL})
        self.session.close.assert_called_once()

    def test_runs_add_to_one_file(self):
        rows, _ = self.run_log(["--label", "a"], ["--label", "b"])
        self.assertEqual({r["Label"] for r in rows}, {"a", "b"})

    def test_silence_leaves_blanks_and_says_so(self):
        rows, text = self.run_log([], target=FakeTarget(sparking=False), silent=True, slots=1)
        self.assertEqual((rows[-1]["Rpm"], rows[-1]["MeasuredDeg"]), ("", ""))
        self.assertIn("no spark timing", text)
        self.assertIn("refused to read", text)

    def test_a_lost_probe_is_an_error(self):
        target = FakeTarget()
        target.read32 = mock.Mock(side_effect=RuntimeError("probe gone"))
        _, text = self.run_log([], target=target)
        self.assertEqual(self.code, 1)
        self.assertIn("probe gone", text)

    def test_ctrl_c_keeps_the_rows(self):
        stop = mock.Mock(wait=mock.Mock(side_effect=[False, False, KeyboardInterrupt]))
        rows = bl.record([], mock.Mock(), "", 99, 0, stop, out=lambda _: None)
        self.assertEqual(len(rows), 2)


class Limits(unittest.TestCase):
    def test_bad_settings_are_refused_before_connecting(self):
        for bad in (["--rpm", "0"], ["--rpm", "20000"], ["--map", "9000"],
                    ["--throttle", "101"], ["--no-swd", "--map", "700"],
                    ["--no-swd", "--no-can"]):
            with self.subTest(bad), self.assertRaises(SystemExit):
                bl.main(["log", *bad])


class Fit(unittest.TestCase):
    def fit(self, offset, slope, speeds=(1000, 2000, 3000, 4000, 6000)):
        with tempfile.TemporaryDirectory() as folder:
            path = pathlib.Path(folder) / "f.csv"
            with open(path, "w", newline="", encoding="utf-8") as handle:
                w = csv.DictWriter(handle, bl.COLUMNS)
                w.writeheader()
                for rpm in speeds:
                    for wobble in (-0.05, 0, 0.05):
                        w.writerow({"StimRpm": rpm + wobble * 20,
                                    "MeasuredDeg": offset + slope * rpm / 1000 + wobble})
                w.writerow({"StimRpm": 3000})       # a row with no spark
            text = io.StringIO()
            with contextlib.redirect_stdout(text):
                bl.main(["fit", str(path)])
            return text.getvalue()

    def test_no_input_delay(self):
        text = self.fit(14.1, 1.272)
        self.assertIn("measured = 14.10 + 1.272", text)
        self.assertIn("about 0 us", text)
        self.assertIn("falling", text)

    def test_input_delay_and_other_edge(self):
        text = self.fit(-0.9, 1.272 - 0.3)      # 50 us at 0.006 deg per us per 1000
        self.assertIn("about 50 us", text)
        self.assertIn("rising", text)

    def test_neither_edge(self):
        self.assertIn("NEITHER", self.fit(6, 1.2))

    def test_one_speed_is_not_enough(self):
        with self.assertRaises(SystemExit):
            self.fit(14.1, 1.272, speeds=(3000,))


if __name__ == "__main__":
    unittest.main()
