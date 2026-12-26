# Bench test plan

**`D151803-9651` / `-9661`, on the bench rig with the Toyotune board and the engine stimulator**

Written December 2026, while the rig was not set up. **Nothing here has been run yet.**

[how_the_ecu_works.md](how_the_ecu_works.md) and the December 2026 CAN fixes all come from
reading the ROM. These tests check them against the real ECU. Every prediction below was worked
out from the ROM's own tables before measuring, so a mismatch means something.

| # | Test | What it settles | Extra wiring |
|---|---|---|---|
| 1 | [Health check](#1-health-check) | The board, bus and sensors work | none |
| 2 | [CAN values](#2-can-values) | The five corrected signals | none |
| 3 | [Fixed timing](#3-fixed-timing-the-reference) | Where the crank reference is, and the 212 µs lead | IDL, TE1, marker jumper |
| 4 | [Timing scale](#4-timing-scale) | 0.117° per count | MAP pot |
| 5 | [Dwell](#5-dwell) | Coil signal polarity and charge time | scope on IGT |
| 6 | [Knock](#6-knock) | The gauge shows retard the spark really gets | MAP pot, knock |
| 7 | [If there is time](#7-if-there-is-time) | Smaller claims | varies |

**If time is short, do 1, 2, 3 and 4.** Test 4 is the one that matters most: every angle in the
documents and on the dash depends on that scale.

---

## Before you start

### Wiring to check

The stimulator drives NE, G1, G2 and the knock input, and receives IGT on PB08. The rest is not
recorded anywhere, so check these first:

| Signal | Needed for | How |
|---|---|---|
| **MAP (PIM)** | 4, 6 | A pot giving 1.3–3.7 V, or the output of the stimulator's MAP DAC. Below 0.51 V or above 4.51 V is a sensor fault. |
| **IDL** (idle switch) | 3 | Grounded = throttle closed. Open = throttle open. Ground it by hand: the stimulator does not drive it. |
| **TE1** | 3 | Grounded = diagnostic mode. |
| **TE2** | 2 | Grounded = OBD output on. |
| **Marker jumper** | 3, 4, 6 | Stimulator PA20 to PB09 (EXT1 pin 5 to pin 3). |
| **IGF** | 7 only | Spark confirmation back to the ECU. Without it the ECU cuts fuel, but timing still works. |
| **THW** | 6 | Already fixed at 390 Ω, about 73 °C. Knock control needs at least 62 °C. |

**If you use the stimulator's DAC for MAP**, take the voltage from the DAC chip's own output. PA27
and PB05 are only the chip-select lines for the MAP and throttle DACs, not the sensor voltages.
`--map 1000` means atmospheric, and the ECU should then read about 101 kPa.

> **MAP comes first.** If the ECU thinks the pressure sensor has failed, it uses about 103 kPa
> **and locks the timing at 5° BTDC**. Tests 4 and 6 would then show nothing moving. The signs are
> `Map` stuck near 103 kPa and `ErrorFlags1` bit 5 set.

| Pressure | 35 | 60 | 70 | 80 | 100 | 130 | 160 | kPa abs |
|---|---|---|---|---|---|---|---|---|
| Pot voltage | 1.34 | 1.72 | 1.86 | 2.01 | 2.31 | 2.76 | 3.20 | V |

Keep below 4.1 V, where the boost cut starts.

### Flashing

1. Read the board's present flash out to a file first, so there is a way back.
2. Flash the `mr2-cpu1-debug` build of `0fac785` or later, then reset the board so that it runs.
3. Flash the stimulator with its new release build. It makes MAP and throttle adjustable while
   running, and the logging script needs it. The build it replaces is kept in
   `build/before_20261226/`. Until this is done, `set_rpm.py` and `sweep_rpm.py` need
   `--elf` pointing at that older copy, because the variables have moved.
4. The two boards use the same chip. The Toyotune board is probe `J41800034284`; the stimulator is
   `ATML2419050200001722`. Always name the probe.

### Logging

`bench_log.py`, in `hw/toyotune_lv_2p1/sw/python`, records the spark angle, the CAN values and the
ECU's own memory together, and prints the median of each. It never writes to the ECU.

```
.venv/Scripts/python.exe bench_log.py log --rpm 3000 --map 700 --knock 0 --label "70 kPa" --out scale.csv
```

Leave out `--map` if MAP comes from a pot. Leave out `--rpm`, `--map`, `--throttle` and `--knock` to
change nothing. Repeated runs with the same `--out` add to one file. These columns are worked out
for you:

| Column | Meaning |
|---|---|
| `MeasuredDeg` | the real spark, against the stimulator's marker |
| `CommandedDeg` | what the ECU meant, from `0x0175` |
| `MeasuredLessCommanded` | the bench offset plus the lead; test 3 explains both |
| `KnockFormulaDeg` | the test 6 formula, to compare with `KnockRetard` |
| `DwellMs` | the dwell the ECU is asking for, from `0x0173` |

A blank means that value stopped arriving.

### Limits to stay inside

- **Keep below 7200 rpm.** With road speed at zero, going over the 7400 rpm limit can bring in a
  much lower limit, down to 3000 rpm, that affects later readings.
- **Look at `LimiterFlags` before trusting any timing reading.** It should be 0, or 16 (bit 4)
  if IGF is not wired.

---

## 1. Health check

Stimulator at 3000 rpm, `Knock_Count` = 0.

| Look at | Expect |
|---|---|
| Frames `0x400`–`0x407` | All eight present. `0x407` should arrive every 50 ms |
| `ProtocolVersion` | 1 |
| `TxDropped`, read twice | Not rising |
| `Rpm` | Within 1 % of the stimulator |
| `Ect` | About 73 °C |
| `Battery` | Matches a meter within about 0.1 V |
| `Map` | Follows the pot |

`Rpm` is a real test. The ECU's formula only gives the right answer if there are 24 crank pulses per
**two** turns. The comments in the stimulator's `vrg.c` say 24 per turn, because they count both
edges of each pulse.

Then change the supply by a volt if you can. `Battery` should go **up** with it.

---

## 2. CAN values

3000 rpm, no knock, throttle open (IDL not grounded), `Map` at 60–80 kPa.

| Signal | Expect | The old firmware showed |
|---|---|---|
| `KnockRetard` | **0.00°** | 13° |
| `KnockRetardCyl1`–`3` | 3–20°; 18.05° if the ECU has lost its memory power | up to 85° |
| `LambdaTrimRaw` | about 128 | ignition timing |
| `MaxRetardRaw` | 4 at 60 kPa, about 33 at 80 kPa | the fuel trim, about 128 |
| `IgnTimingRaw` | the table in test 4 | a fuel value |

For an independent check, read the ECU's memory directly over CAN: `0x023A`, `0x023B` and `0x023C`
should match `MaxRetardRaw`, `LambdaTrimRaw` and `IgnTimingRaw`. The byte you asked for is the
**high** half of the reply.

**Idle valve duty.** Watch `IscvDutyRaw` with TE2 open: it should stay frozen. Ground TE2 and it
should start to update.

---

## 3. Fixed timing: the reference

With the throttle closed and TE1 grounded, the ECU ignores its maps and commands exactly 10° BTDC at
every speed. That gives a known angle to measure from.

**Set up:** IDL and TE1 both grounded, marker jumper fitted. Confirm that memory `0x0218` reads 85,
which is 10° in the ECU's own diagnostic scale.

**Measure** at 1000, 2000, 3000, 4000 and 6000 rpm. Read `IGT_TimingPeriod` from the stimulator over
SWD. It is the time in µs from the spark to the stimulator's 12.5° ATDC marker:

```
measured °BTDC = IGT_TimingPeriod × rpm × 0.000006 − 12.5
```

The script does this. Run it once per speed into one file, then let it draw the line:

```
.venv/Scripts/python.exe bench_log.py log --rpm 1000 --out reference.csv
.venv/Scripts/python.exe bench_log.py fit reference.csv
```

The marker comes once per two turns, so this measures one cylinder's spark.

### It should not read a steady 10°

Two things shift it, and both are expected:

- **A fixed offset.** On a car the distributor is turned until the timing light reads 10°. Nothing
  has done that on the bench. The offset depends on which edge of the crank pulse the ECU uses,
  which gives two possible answers.
- **A lead that grows with speed.** The ECU fires 212 µs early to allow for hardware delay. That is
  1.27° for every 1000 rpm.

| rpm | If the ECU uses the falling edge | If it uses the rising edge |
|---|---|---|
| 1000 | 15.4° (4645 µs) | 0.4° (2145 µs) |
| 2000 | 16.6° (2429 µs) | 1.6° (1179 µs) |
| 3000 | 17.9° (1690 µs) | 2.9° (856 µs) |
| 4000 | 19.2° (1320 µs) | 4.2° (695 µs) |
| 6000 | 21.7° (951 µs) | 6.7° (534 µs) |

**Pass:** the points lie on a straight line, starting near 14.1° or −0.9° at zero rpm. The slope
should be 1.27° per 1000 rpm **or less**. If it is less, the difference is the delay in the ECU's
own crank input:

```
input delay in µs = 212 − 167 × (slope in degrees per 1000 rpm)
```

**Keep this line.** Later tests subtract it.

**Fail:** a curve, or a slope above 1.27, means the 212 µs or the geometry has been misread.

**Then lift IDL off ground**, leaving TE1 grounded. Timing should jump to the map value. That shows
the fixed 10° needs both.

---

## 4. Timing scale

This decides between 0.117° per count and the old 0.5°.

**Set up:** 3000 rpm, IDL and TE1 both open, no knock. Change only the MAP pot. `KnockRetard` must
read 0.00 throughout.

| `Map` | `IgnTimingRaw` | Commanded angle |
|---|---|---|
| 70 kPa | 166 | 32.7° |
| 80 kPa | 154 | 29.9° |
| 100 kPa | 147 | 28.3° |

All three raw values may be lower by the same **9, 17 or 26**. The ECU takes that off above about
58 kPa, depending on two inputs whose purpose is not confirmed. The *differences* do not change.

**Pass:** from 70 to 100 kPa the measured spark moves by **4.5°** (about 250 µs). At the old scale it
would move by about 19°, so the two cannot be confused.

**Second check, without the map:** read memory `0x0175` (16 bits) at each point:

```
commanded °BTDC = 0.1172 × (value + 7) − 5
```

A change in this should equal the change in the measured spark, within about 0.3°.

**If the raw value moves but the spark does not**, the pressure sensor is in fault, or a limiter is
active.

---

## 5. Dwell

Scope on IGT, triggered on the **falling** edge. IDL and TE1 as in test 4.

**Polarity:** the line should sit low, go high for a few milliseconds, then fall. The falling edge is
the spark.

High time to expect:

| Battery | 1000 rpm | 1500 | 2000 | 3000 | 4000 | 6000 |
|---|---|---|---|---|---|---|
| 12 V | 6.2 ms | 5.6 ms | 5.1 ms | 4.3 ms | 4.3 ms | 3.9 ms |
| 14 V | 5.4 ms | 4.8 ms | 4.4 ms | 3.7 ms | 3.7 ms | 3.4 ms |

Memory `0x0173` (16 bits, 4 µs per count) is the dwell the ECU is asking for, so compare against that
as well as the table.

**Pass:** within about 0.2 ms at steady speed. 3000 and 4000 rpm should be the same: the ROM table is
flat there.

---

## 6. Knock

**Set up:** 3000 rpm, IDL and TE1 **open**. Knock control is off with the throttle closed. Stimulator
settings that worked in September: `Knock_Severity` 255, `Knock_Count` 4, `Knock_Every` 20,
`Knock_DelayDeg` 25. All but the first are the power-up defaults, and `--knock` sets `Knock_Count`.
Severity starts at 64, so set it to 255 over SWD.

The applied retard should obey one formula at all times:

```
applied = MaxRetardRaw + var_knock_retard − learned        (counts; zero if negative)
```

`var_knock_retard` is memory `0x01B3`. `learned` is the `KnockRetardCyl` value for the speed band in
counts, which is degrees ÷ 0.1172. At 3000 rpm that is `KnockRetardCyl2`.

### 6a. Atmospheric pressure: expect nothing

At about 100 kPa, turn knock on. `0x01B3` should climb from 26 to 40 or more, as it did in September,
but **`KnockRetard` should stay at 0.00**. The ECU's learned allowance absorbs it. At this pressure
no timing comes off until `0x01B3` passes about 86 counts, with the learned value at its default.

This is correct behaviour, and the test most likely to look like a broken gauge.

### 6b. Boost, no knock: expect a slow sawtooth

Set `Map` to 130 kPa with `Knock_Count` = 0. With the learned value at its default, `KnockRetard`
should repeat roughly this, for ever:

> 0.7° → 0.5° → 0.2° → 0 → back to 0.7°, one step about every half second

The ECU pulls a little timing here as a precaution, lets it decay, then starts again. The exact peak
is sensitive to pressure, so go by the shape. A higher learned value removes it completely.

### 6c. Boost with knock: the real test

Stay at 130 kPa and turn knock on.

| Check | Expect |
|---|---|
| `KnockRetard` | Rises. About 2.8° when `0x01B3` reaches 44 |
| Formula above | Holds within a count or two |
| Measured spark | Later than without knock, by the same number of degrees |
| `KnockRetardCyl2` | Slowly falls, as the ECU learns to be cautious |

Now set `Knock_Count` = 0. `KnockRetard` should fall by **0.23° about every half second**, taking
several seconds to clear. The stimulator notes say 2 counts per 4 ms, which would clear it almost
instantly.

### 6d. Does knock retard reach the spark in test mode?

Ground TE1 with IDL still open, and repeat 6c. **Prediction: yes**, the spark still moves, because
TE1 alone does not fix the timing. Ground IDL as well: `KnockRetard` should go to zero and the
timing to the fixed 10° line from test 3.

**If code 52 appears**, check on the scope that the burst comes after the spark, then see the notes in
`knock.c`. Clearing it needs all power removed, including BATT, which also resets the learned values.

---

## 7. If there is time

| Claim | Test | Expect |
|---|---|---|
| One cylinder gets 3° less advance | 4500 rpm, `Map` above 60 kPa, throttle open. Scope the gaps between IGT falling edges | One spark in four is late by 3.05°, or 113 µs. All even at 3500 rpm |
| Missing IGF cuts the fuel | Disconnect IGF | `LimiterFlags` bit 4 sets at the 4th missed confirmation in a row |
| Injector dead time is added when firing | Scope an injector output. Needs IGF | Width is `InjPw` + 0.63 ms at 12 V, or + 0.47 ms at 14 V |
| Positive `var_adc_lambda` means lean | OX below 0.45 V, read memory `0x005F` | Counts up. Above 0.45 V it counts down |

---

## Results

Copy this for each session.

| Test | Date | Firmware | Result | Pass? |
|---|---|---|---|---|
| 1 Health check | | | | |
| 2 CAN values | | | | |
| 3 Reference | | | offset: &nbsp;&nbsp; slope: | |
| 4 Scale | | | 70→100 kPa moved: | |
| 5 Dwell | | | | |
| 6a Atmospheric | | | | |
| 6b Sawtooth | | | | |
| 6c Knock and spark | | | | |
| 6d Test mode | | | | |

Once a test passes, remove the matching "not checked" note from
[how_the_ecu_works.md](how_the_ecu_works.md). If one fails, record the numbers here before changing
any document.
