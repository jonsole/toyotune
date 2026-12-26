#!/usr/bin/env python3
"""
Log a bench test: spark angle, CAN telemetry and ECU memory, side by side.

    bench_log.py log --label "70 kPa" --seconds 10
    bench_log.py log --rpm 3000 --map 700 --label "70 kPa" --seconds 10
    bench_log.py fit reference.csv

Written for roms/3S-GTE/gen3/bench_test_plan.md, whose tests all come down to
comparing what the ECU says it is doing with what its IGT line really does.

Three sources, any of which can be left out:

  stimulator, over SWD   the time from the ECU's spark to the stimulator's
                         12.5 deg ATDC marker, and the crank speed really being
                         generated. Needs the PA20 to PB09 jumper.
  telemetry, over CAN    whatever toyotune.dbc describes
  ECU memory, over CAN   four variables CPU1 never sends, read through the
                         board's diagnostic frames (0x40A/0x40B)

A value that has stopped arriving is left BLANK rather than repeated. A frozen
number looks exactly like a steady one.

WHAT IT WRITES. "log" only listens, except that it asks the board for periodic
reads of ECU memory and cancels them again at the end. Nothing is ever written
to the ECU. The stimulator is written to only if --rpm, --map, --throttle or
--knock is given, and is left at those settings afterwards.

THE ELF MUST BE THE ONE THAT IS FLASHED. Variables move with every rebuild, so
an address from the wrong ELF reads, or overwrites, something else. The code in
flash is compared with the ELF first, and a mismatch stops the run.

MEASURED IS NOT COMMANDED. The bench adds a fixed offset plus a lead that grows
with speed (the ECU fires 212 us early on purpose). Log the fixed-timing test at
several speeds and run "fit" on it to get that line; compare differences until
then.

Needs this directory's .venv. Ctrl+C stops early and keeps what was logged.
"""

import argparse
import csv
import pathlib
import statistics
import sys
import threading
import time

from can_monitor import DBC_PATH, load_dbc
from set_rpm import DEFAULT_ELF, MAX_RPM, MIN_RPM, TARGET, find_symbol

STIMULATOR_PROBE = "ATML2419050200001722"   # the EDBG - never the Atmel-ICE
BITRATE = 500000

# --- the stimulator -------------------------------------------------------

TCC0_PER = 0x42002400 + 0x40    # crank slot period, us less one
SLOT_DEGREES = 7.5              # 96 slots to 720 degrees
MARKER_ATDC = 12.5              # where the PA20 marker falls

# --- the ECU --------------------------------------------------------------

COUNT_DEG = 30.0 / 256          # one count of the ECU's 16-bit ignition value
KNOCK_BAND_RPM = (2700, 4700)      # middle of each pair of band edges

DIAG_CMD, DIAG_RSP = 0x40A, 0x40B
OP_ADD, OP_CANCEL = 0x03, 0x04
DIAG_STATUS = {1: "bad opcode", 2: "no free slot", 3: "not found",
               4: "bad size", 5: "busy"}

# CPU1 RAM in D151803-9651, and at the same addresses in its DIAG16 image.
# Every diag read is 16 bits, so a byte arrives in the HIGH half.
EcuVars = {
    0x0175: ("EcuAdvanceRaw", 2),       # var_ign_advance_raw
    0x0173: ("EcuDwellRaw", 2),         # var_ign_dwell, 4 us
    0x01B3: ("EcuKnockRetard", 1),      # var_knock_retard
    0x0218: ("EcuIgnObd", 1),           # dmatx_ign_obd
}
DIAG_PERIOD_MS = 200

SIGNALS = ["Rpm", "Map", "Ect", "Battery", "InjPw", "KnockRetard", "IgnRetardSum",
           "MaxRetardRaw", "IgnTimingRaw", "LambdaTrimRaw", "IscvDutyRaw",
           "KnockRetardCyl1", "KnockRetardCyl2", "KnockRetardCyl3",
           "ErrorFlags1", "ErrorFlags2", "Flags46", "LimiterFlags"]

COLUMNS = (["Label", "Time", "StimRpm", "SparkUs", "SparkCount", "MeasuredDeg"]
           + SIGNALS + [name for name, _ in EcuVars.values()]
           + ["CommandedDeg", "ObdDeg", "DwellMs", "KnockFormulaDeg",
              "MeasuredLessCommanded"])


# ---------------------------------------------------------------------------
# Arithmetic, kept free of hardware so that it can be tested
# ---------------------------------------------------------------------------

def crank_rpm(per):
    """Crank speed from TCC0.PER. The timer counts 0..PER, hence the one."""
    return 60e6 / (48 * (per + 1))


def measured_deg(spark_us, per):
    """Degrees BTDC, from the time between the spark and the marker."""
    return spark_us * SLOT_DEGREES / (per + 1) - MARKER_ATDC


def commanded_deg(advance_raw):
    """Degrees BTDC the ECU meant. It stores the angle less 7 counts."""
    return COUNT_DEG * (advance_raw + 7) - 5.0


def obd_deg(ign_obd):
    return 4 * COUNT_DEG * (ign_obd - 0x35) - 5.0


def knock_formula_deg(max_retard_raw, knock_retard, learned_deg):
    """The retard the ECU should be applying, by the ROM's own arithmetic."""
    learned = round(learned_deg / COUNT_DEG)
    return max(0, max_retard_raw + knock_retard - learned) * COUNT_DEG


def knock_band_signal(rpm):
    """Which learned value applies. Ambiguous within 100 rpm of an edge."""
    low, high = KNOCK_BAND_RPM
    return "KnockRetardCyl%d" % (1 if rpm < low else 2 if rpm < high else 3)


def derive(row):
    """Add the calculated columns to a row, in place, where the inputs exist."""
    get = row.get
    if get("EcuAdvanceRaw") is not None:
        row["CommandedDeg"] = commanded_deg(row["EcuAdvanceRaw"])
    if get("EcuIgnObd") is not None:
        row["ObdDeg"] = obd_deg(row["EcuIgnObd"])
    if get("EcuDwellRaw") is not None:
        row["DwellMs"] = row["EcuDwellRaw"] * 0.004
    rpm = get("Rpm") if get("Rpm") is not None else get("StimRpm")
    if rpm is not None:
        learned = get(knock_band_signal(rpm))
        if None not in (learned, get("MaxRetardRaw"), get("EcuKnockRetard")):
            row["KnockFormulaDeg"] = knock_formula_deg(
                row["MaxRetardRaw"], row["EcuKnockRetard"], learned)
    if None not in (get("MeasuredDeg"), get("CommandedDeg")):
        row["MeasuredLessCommanded"] = row["MeasuredDeg"] - row["CommandedDeg"]
    return row


def fit_line(points):
    """Least squares through (rpm, degrees): intercept, slope per 1000, worst miss."""
    if len({x for x, _ in points}) < 2:
        raise ValueError("need at least two different speeds")
    slope, intercept = statistics.linear_regression(*zip(*points))
    worst = max(abs(y - (intercept + slope * x)) for x, y in points)
    return intercept, slope * 1000, worst


# ---------------------------------------------------------------------------
# The stimulator, over SWD
# ---------------------------------------------------------------------------

def flash_matches(target, elf_path):
    """Is the code in flash the code in this ELF?"""
    from elftools.elf.elffile import ELFFile
    with open(elf_path, "rb") as handle:
        segments = [(s["p_paddr"], s.data()) for s in ELFFile(handle).iter_segments()
                    if s["p_type"] == "PT_LOAD" and s["p_filesz"]]
    return bool(segments) and all(
        bytes(target.read_memory_block8(address, len(data))) == data
        for address, data in segments)


class Stimulator:
    """Polls spark timing in the background. target is a pyOCD target, or a
    stand-in with the same read and write calls."""

    SETTINGS = {"rpm": ("VRG_Rpm", 2), "map": ("MAP_Millibar", 2),
                "throttle": ("Throttle_Percent", 1), "knock": ("Knock_Count", 1)}

    def __init__(self, target, elf_path):
        self.target = target
        self.elf = elf_path
        if not flash_matches(target, elf_path):
            raise SystemExit(
                "the stimulator is not running %s, so its addresses would be "
                "wrong.\nFlash that build, or give the ELF that is flashed with "
                "--elf." % elf_path)
        self.period_at = find_symbol(elf_path, "IGT_TimingPeriod")[0]
        self.count_at = find_symbol(elf_path, "IGT_TimingCount")[0]
        self.lock = threading.Lock()
        self.samples = []
        self.last_count = None
        self.per = None
        self.error = None

    def set(self, **settings):
        for name, value in settings.items():
            if value is None:
                continue
            symbol, size = self.SETTINGS[name]
            address, actual = find_symbol(self.elf, symbol)
            if actual != size:
                raise SystemExit("%s is %d bytes, expected %d" % (symbol, actual, size))
            write = self.target.write16 if size == 2 else self.target.write8
            read = self.target.read16 if size == 2 else self.target.read8
            write(address, value)
            self.target.flush()
            if read(address) != value:
                raise SystemExit("%s did not take the value %d" % (symbol, value))

    def poll(self):
        """One look. Count, period, count again: if the count moved between, the
        period might belong to either, so leave it for the next look."""
        count = self.target.read32(self.count_at)
        period = self.target.read32(self.period_at)
        per = self.target.read32(TCC0_PER)
        torn = self.target.read32(self.count_at) != count
        with self.lock:
            self.per = per
            if torn or count == self.last_count:
                return
            # The first look only learns the count: that reading may be old.
            if self.last_count is not None:
                self.samples.append((period, per))
            self.last_count = count

    def run(self, stop):
        try:
            while not stop.is_set():
                self.poll()
                stop.wait(0.01)
        except Exception as error:      # pyOCD raises many kinds
            self.error = error
            stop.set()

    def take(self):
        """The readings since last time, reduced to one: medians, because an
        edge now and then is a glitch."""
        with self.lock:
            samples, self.samples, per = self.samples, [], self.per
        row = {"SparkCount": len(samples)}
        if per is not None:
            row["StimRpm"] = crank_rpm(per)
        if samples:
            row["SparkUs"] = statistics.median(p for p, _ in samples)
            row["MeasuredDeg"] = statistics.median(measured_deg(*s) for s in samples)
        return row


# ---------------------------------------------------------------------------
# The Toyotune board, over CAN
# ---------------------------------------------------------------------------

class Board:
    """Telemetry and ECU memory. bus is any python-can bus."""

    def __init__(self, bus, dbc=DBC_PATH, clock=time.monotonic):
        self.bus = bus
        self.clock = clock
        self.frames = {i: f for i, f in load_dbc(dbc).items()
                       if f.name.startswith("TT_Cpu1_")}
        self.lock = threading.Lock()
        self.values = {}                # name -> (value, good until)
        self.refused = {}
        self.error = None

    def _command(self, opcode, address, period=0):
        import can
        self.bus.send(can.Message(
            arbitration_id=DIAG_CMD, is_extended_id=False,
            data=[opcode, address >> 8, address & 0xFF, 0, 0,
                  period >> 8, period & 0xFF, 2]), timeout=1.0)

    def start_reads(self):
        # Cancel first: a run that was killed leaves its reads going, and asking
        # again would use up a second slot of the board's eight.
        for address in EcuVars:
            self._command(OP_CANCEL, address)
        for address in EcuVars:
            self._command(OP_ADD, address, DIAG_PERIOD_MS)

    def stop_reads(self):
        for address in EcuVars:
            self._command(OP_CANCEL, address)

    def handle(self, message):
        if message.is_error_frame or message.is_extended_id:
            return
        now, data = self.clock(), bytes(message.data)
        found, life = {}, 1.0
        if message.arbitration_id == DIAG_RSP and len(data) >= 6:
            address = data[2] << 8 | data[3]
            if data[0] == OP_ADD and address in EcuVars:
                name, size = EcuVars[address]
                if data[1]:
                    self.refused[name] = DIAG_STATUS.get(data[1], data[1])
                else:
                    value = data[4] << 8 | data[5]
                    found[name] = value if size == 2 else value >> 8
        elif message.arbitration_id in self.frames:
            frame = self.frames[message.arbitration_id]
            life = max(1.0, 3 * (frame.period_ms or 1000) / 1000)
            for s in frame.signals:
                end = s.byte + s.length // 8
                if s.name in SIGNALS and end <= len(data):
                    raw = int.from_bytes(data[s.byte:end], "big", signed=s.signed)
                    found[s.name] = raw * s.factor + s.offset
        with self.lock:
            for name, value in found.items():
                self.values[name] = (value, now + life)

    def run(self, stop):
        try:
            while not stop.is_set():
                message = self.bus.recv(timeout=0.1)
                if message is not None:
                    self.handle(message)
        except Exception as error:      # an adapter pulled out, say
            self.error = error
            stop.set()

    def take(self):
        now = self.clock()
        with self.lock:
            return {n: v for n, (v, until) in self.values.items() if now <= until}


def open_bus(index):
    import os
    import libusb_package
    # gs_usb finds libusb only on PATH, and only if it is there before the import
    os.environ["PATH"] = (str(pathlib.Path(libusb_package.__file__).parent)
                          + os.pathsep + os.environ["PATH"])
    import can
    # Not listen-only: the adapter has to acknowledge the board's frames.
    return can.Bus(interface="gs_usb", channel=index, index=index, bitrate=BITRATE)


# ---------------------------------------------------------------------------
# Logging and reporting
# ---------------------------------------------------------------------------

def show(value, form="%.2f"):
    return "--" if value is None else form % value


def record(sources, writer, label, seconds, interval, stop, out=print):
    """Write one row per interval, and return them all."""
    rows, started = [], time.monotonic()
    for source in sources:
        source.take()                   # drop whatever built up while starting
    try:
        while not stop.wait(interval):
            row = {"Label": label, "Time": time.monotonic() - started}
            for source in sources:
                row.update(source.take())
            derive(row)
            rows.append(row)
            writer.writerow({k: ("%.4f" % v if isinstance(v, float) else v)
                             for k, v in row.items() if k in COLUMNS})
            out("%6.1f s  rpm %s  spark %s deg  commanded %s  map %s kPa  knock %s deg"
                % (row["Time"], show(row.get("Rpm", row.get("StimRpm")), "%5.0f"),
                   show(row.get("MeasuredDeg")), show(row.get("CommandedDeg")),
                   show(row.get("Map"), "%.1f"), show(row.get("KnockRetard"))))
            if row["Time"] >= seconds:
                break
    except KeyboardInterrupt:
        out("stopped early")
    return rows


def summary(rows):
    """The median and spread of every column that has numbers in it."""
    lines = []
    for name in COLUMNS[2:]:
        values = [r[name] for r in rows if r.get(name) is not None]
        if values:
            lines.append("  %-22s %10.2f   (%.2f to %.2f)"
                         % (name, statistics.median(values), min(values), max(values)))
    return lines


def warnings(rows):
    """Things that make the timing readings mean something else."""
    def latest(name):
        return next((int(r[name]) for r in reversed(rows)
                     if r.get(name) is not None), 0)
    found = []
    if latest("ErrorFlags1") & 0x20:
        found.append("the ECU says the MAP sensor has failed: timing is locked at 5 deg")
    if latest("Flags46") & 0x80:
        found.append("the ECU has lost its second CPU: timing is locked at 5 deg")
    if latest("LimiterFlags") & ~0x10:
        found.append("a limiter is active (LimiterFlags %d): timing may be held back"
                     % latest("LimiterFlags"))
    return found


def cmd_log(args):
    if args.no_can and args.no_swd:
        raise SystemExit("--no-can and --no-swd together leave nothing to log")
    settings = {k: getattr(args, k) for k in Stimulator.SETTINGS}
    if args.no_swd and any(v is not None for v in settings.values()):
        raise SystemExit("--rpm, --map, --throttle and --knock need SWD")
    # Zero rpm would have the stimulator divide by it
    for name, low, high in (("rpm", MIN_RPM, MAX_RPM), ("map", 0, 3000),
                            ("throttle", 0, 100), ("knock", 0, 20)):
        if settings[name] is not None and not low <= settings[name] <= high:
            raise SystemExit("--%s must be %d to %d" % (name, low, high))

    out = args.out or pathlib.Path(time.strftime("bench_%Y%m%d_%H%M%S.csv"))
    session = bus = board = stimulator = None
    stop, threads, sources = threading.Event(), [], []
    try:
        if not args.no_swd:
            from pyocd.core.helpers import ConnectHelper
            session = ConnectHelper.session_with_chosen_probe(
                unique_id=STIMULATOR_PROBE, target_override=TARGET, blocking=False,
                options={"connect_mode": "attach",      # never halt the crank
                         "resume_on_disconnect": False,
                         "warning.cortex_m_default": False})
            if session is None:
                raise SystemExit("stimulator probe %s not found. Is its DEBUG USB "
                                 "port connected? --no-swd logs without it."
                                 % STIMULATOR_PROBE)
            session.open()
            stimulator = Stimulator(session.target, args.elf)
            stimulator.set(**settings)
            sources.append(stimulator)
        if not args.no_can:
            bus = open_bus(args.index)
            board = Board(bus)
            board.start_reads()
            sources.append(board)

        for source in sources:
            threads.append(threading.Thread(target=source.run, args=(stop,), daemon=True))
            threads[-1].start()
        time.sleep(args.settle)

        new = not out.exists() or out.stat().st_size == 0
        with open(out, "a", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, COLUMNS)
            if new:
                writer.writeheader()
            rows = record(sources, writer, args.label, args.seconds,
                          args.interval, stop)
        if rows:
            print("\n%s: median (lowest to highest) of %d rows"
                  % (args.label or "all", len(rows)))
            print("\n".join(summary(rows)))
            for line in warnings(rows):
                print("WARNING: " + line)
            if stimulator and not any(r.get("SparkCount") for r in rows):
                print("WARNING: no spark timing. Check the crank is turning, IGT "
                      "reaches PB08 and PA20 is jumpered to PB09.")
        if board:
            for name, why in board.refused.items():
                print("WARNING: the board refused to read %s: %s" % (name, why))
        for source in sources:
            if source.error:
                print("ERROR: %s stopped: %s" % (type(source).__name__, source.error))
        print("written to %s" % out)
        return 1 if any(s.error for s in sources) else 0
    finally:
        stop.set()
        for thread in threads:
            thread.join(timeout=2)
        try:
            if board:
                board.stop_reads()
        finally:
            # Always: the adapter goes on acknowledging by itself otherwise
            if bus:
                bus.shutdown()
            if session:
                session.close()


def cmd_fit(args):
    points = []
    for path in args.files:
        with open(path, newline="", encoding="utf-8") as handle:
            for row in csv.DictReader(handle):
                if row["MeasuredDeg"] and (args.label is None or row["Label"] == args.label):
                    points.append((float(row["StimRpm"]), float(row["MeasuredDeg"])))
    # One point per speed, so that a longer run does not count for more
    speeds = {}
    for rpm, degrees in points:
        speeds.setdefault(round(rpm / 50) * 50, []).append((rpm, degrees))
    medians = [tuple(statistics.median(v) for v in zip(*group))
               for _, group in sorted(speeds.items())]
    try:
        intercept, slope, worst = fit_line(medians)
    except ValueError as error:
        raise SystemExit("cannot fit a line: %s" % error)
    for rpm, degrees in medians:
        print("  %5.0f rpm  %6.2f deg   line %6.2f"
              % (rpm, degrees, intercept + slope * rpm / 1000))
    print("measured = %.2f + %.3f per 1000 rpm, worst miss %.2f deg"
          % (intercept, slope, worst))
    print("crank input delay about %.0f us (212 us less what the slope shows)"
          % (212 - slope / 0.006))
    edge = min(((14.1, "falling"), (-0.9, "rising")), key=lambda e: abs(e[0] - intercept))
    if abs(edge[0] - intercept) <= 1.5:
        print("offset fits the %s edge of the crank pulse (%.1f)" % (edge[1], edge[0]))
    else:
        print("offset fits NEITHER prediction (14.1 falling, -0.9 rising)")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)

    log = commands.add_parser("log", help="record a test")
    log.add_argument("--label", default="", help="name for this test point")
    log.add_argument("--seconds", type=float, default=10)
    log.add_argument("--interval", type=float, default=0.5, help="seconds per row")
    log.add_argument("--settle", type=float, default=2.0,
                     help="seconds to wait before the first row")
    log.add_argument("--out", type=pathlib.Path,
                     help="CSV to add to; a new dated one if not given")
    log.add_argument("--rpm", type=int, help="set the crank speed first")
    log.add_argument("--map", type=int, metavar="MILLIBAR",
                     help="set manifold pressure first, absolute: 1000 is atmospheric")
    log.add_argument("--throttle", type=int, metavar="PERCENT", help="set throttle first")
    log.add_argument("--knock", type=int, metavar="COUNT",
                     help="knocks in every 20 ignitions; 0 is none")
    log.add_argument("--elf", type=pathlib.Path, default=DEFAULT_ELF,
                     help="the stimulator ELF that is flashed")
    log.add_argument("--index", type=int, default=0, help="gs_usb adapter number")
    log.add_argument("--no-can", action="store_true")
    log.add_argument("--no-swd", action="store_true")
    log.set_defaults(run=cmd_log)

    fit = commands.add_parser("fit", help="find the bench's offset and lead")
    fit.add_argument("files", nargs="+", type=pathlib.Path)
    fit.add_argument("--label", help="use only rows with this label")
    fit.set_defaults(run=cmd_fit)

    args = parser.parse_args(argv)
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
