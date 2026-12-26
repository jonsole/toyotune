# How the ECU works

**3S-GTE Gen 3, SW20 MR2 — `D151803-9651` (CPU1) and `D151803-9661` (CPU2)**

This follows one engine cycle through the ECU: read the sensors, work out the
fuel and spark, then fire the injectors and coil at the right moment. It is
written to be read from start to finish without the disassembly open. Symbol
names are given so you can look anything up.

Statements here come from reading the code, and numbers come from the ROM's own
tables. Where something is a deduction about *purpose* rather than a fact about
what the code does, it is marked **(inferred)**.

1. [The whole thing on one page](#1-the-whole-thing-on-one-page)
2. [Knowing where the crank is](#2-knowing-where-the-crank-is)
3. [Measuring the sensors](#3-measuring-the-sensors)
4. [Calculating the fuel](#4-calculating-the-fuel)
5. [Firing the injectors](#5-firing-the-injectors)
6. [Calculating the ignition angle](#6-calculating-the-ignition-angle)
7. [Firing the coil](#7-firing-the-coil)
8. [Knock control](#8-knock-control)
9. [Idle, boost and limiters](#9-idle-boost-and-limiters)
10. [When something fails](#10-when-something-fails)
11. [Units cheat sheet](#11-units-cheat-sheet)
12. [Symbol names that mislead](#12-symbol-names-that-mislead)
13. [What is still not known](#13-what-is-still-not-known)

---

## 1. The whole thing on one page

The ECU has no air flow meter. It is a **speed-density** system: it measures
manifold pressure and engine speed, looks up how well the engine breathes at
that point, and from those works out how much air each cylinder is getting.

Two CPUs share the work:

- **CPU1** does everything with a deadline: sensors, crank position, injectors,
  coil, idle valve, lambda feedback and knock response.
- **CPU2** does the big map lookups, boost control and the diagnostic output.

Every 4 ms they swap a block of data: 38 bytes from CPU1 to CPU2, and 34 bytes
back.

```
 sensors ──► CPU1 ── pressure, temperatures, throttle ──► CPU2
             │                                             │ looks up:
             │                                             │  • breathing (VE) map
             │                                             │  • ignition map
             │                                             │  • enrichments
             │                                             │  • knock retard limit
             │ ◄──────────── results, every 4 ms ──────────┘
             │
             ├─ applies lambda trims, transients ──► injector pulse width
             ├─ applies knock, idle, limiters ─────► ignition angle
             │
 crank ─────►└─ turns both into exact times ───────► injectors, coil
```

There are three separate rhythms, and most of the design makes sense once you
see which one a piece of code belongs to:

| Rhythm | What runs |
|---|---|
| Every crank pulse (30°) | speed measurement, ignition scheduling, injector firing, knock reading |
| Every 4 ms | pressure reading, CPU-to-CPU swap, idle valve and housekeeping |
| Main loop, as fast as it can | fuel calculation, trims, map lookups, diagnostics |

---

## 2. Knowing where the crank is

There are three pickup signals. **NE** gives 24 pulses per *engine cycle* (two
crank turns, 720°), so one pulse every **30° of crank**. **G1** and **G2** each
mark one point in the cycle, so the ECU knows which cylinder is next.

The position is kept in one byte, `var_ne_count`:

- the high digit is the cylinder, 0–3, in firing order
- the low digit is the position within that cylinder's 180°, 0–5

G2 resets the count to `00`, and G1 to `20`. A miscount is therefore corrected
within half a cycle.

**Engine speed** comes from `var_ne_sum3`, the time taken by the last 180° of
crank. The timer ticks every 4 µs, so:

```
RPM = 7,500,000 / var_ne_sum3
```

At 3000 rpm, 180° takes 10 ms, or 2500 ticks. Because 180° is one full firing
interval, the speed-up and slow-down within each combustion event averages out.

The result is stored in two forms: `var_rpm_x_5p12` (RPM × 5.12, 16 bits) and
`var_rpm_div_25` (RPM ÷ 25, one byte).

---

## 3. Measuring the sensors

### How a reading happens

The analogue-to-digital converter is a separate chip on a serial line. CPU1
sends a channel number and gets back the answer to the *previous* request. Each
reply interrupts CPU1, which stores the value and asks for the next channel.

A 4 ms tick starts each round, always with manifold pressure. The other sensors
take turns according to how quickly they can change:

| Signal | New reading every |
|---|---|
| Manifold pressure (PIM) | 4 ms |
| Throttle (TPS), second throttle, O2 sensor | 8 ms |
| Coolant temperature, battery voltage | 32 ms |
| Manifold air temperature (THAM) | 64 ms |
| Intake air temperature (THA) and the remaining channels | 128 ms |

A second schedule reads battery voltage every 8 ms in place of the O2 sensor.

### What is done with each one

**Manifold pressure.** The sensor's zero-pressure output (0.806 V) is
subtracted, and the rest is scaled into `var_pim2`. Each new value is averaged
with the previous one. It is an **absolute** scale:

```
kPa absolute ≈ 1.022 × (high byte of var_pim2) − 1.2
```

So 97 is about 98 kPa (atmospheric), and 218 is about 222 kPa (17.5 psi boost).

**Barometric pressure.** There is no separate sensor. If the crank has been
still for about two seconds, or since key-on, the manifold is at atmospheric pressure. When the
starter is then engaged, the ECU stores that reading as today's barometric
pressure, in memory that survives switch-off (`var_nv_baro`). It rejects
the reading if the pressure was not steady.

**Throttle.** The closed position is learned (`var_nv_tps`) and subtracted, so
wear and adjustment do not matter. A separate idle switch says "closed".

**Coolant and air temperatures.** These are thermistors, whose voltage *falls*
as they warm. The ECU inverts the reading, so a **bigger byte means hotter**.
The scale is very non-linear:

| Byte | 134 | 179 | 196 | 210 | 220 | 228 | 239 |
|---|---|---|---|---|---|---|---|
| °C | 21 | 41 | 51 | 61 | 71 | 82 | 103 |

**Battery voltage.** About 0.0774 V per count, and it rises with voltage. It is
used to correct injector opening time, coil charge time and the idle valve.

**O2 sensor.** This is a narrow-band sensor: it only says "rich" or "lean". The
ECU compares it with 0.45 V. Below that (lean), a counter called
`var_adc_lambda` steps up; above it (rich), the counter steps down. The sign of
the counter is what the fuel trims act on, so one noisy sample cannot flip it.

**Bad readings.** Pressure, temperature and throttle readings each have a
permitted range. A reading outside it is replaced at once with a safe default,
and a fault is logged if it persists for about half a second. Defaults are
roughly atmospheric pressure, 82 °C coolant, 20 °C air and closed throttle.

---

## 4. Calculating the fuel

The answer wanted is an **injector pulse width**: how long to hold each injector
open.

```
 CPU2  VE map (rpm, pressure)
                 │
 CPU1            × warm-up and after-start enrichment
                 × air temperature correction
                 × high-load enrichment
                 × lambda trims (short-term + long-term)
                 │
                 × predicted manifold pressure      ◄── this is what makes it
                 │                                       proportional to air
                 + transient (wall-wetting) correction
                 × small per-cylinder adjustment
                 │
                 = pulse width, 0.7 to 120 ms
                 + injector dead time (added at the moment of firing)
```

### Step 1: how well is the engine breathing?

CPU2 looks up `map_c006_ve`, the volumetric efficiency map. It covers 400–7200
rpm and about 16–196 kPa, and it interpolates between cells. This is the main
fuel map.

### Step 2: corrections for temperature

Several enrichments are added together and applied as one multiplier. The largest
is for a cold engine: the warm-up term is +80 % at −24 °C, +31 % at 3 °C, +11 %
at 28 °C, and zero by about 67 °C. Others cover the period just after starting
and fade out with time.

Cold intake air is denser, so there is an air temperature correction from +14 %
at −8 °C to −13 % at 73 °C.

### Step 3: enrichment under load

`map_fuel_enrichment_C252` adds fuel at high load, to control combustion
temperature. It adds nothing in normal driving and up to **57 %** at high boost
and speed.

### Step 4: correction from the O2 sensor

At moderate load on a warm engine the ECU closes the loop on the O2 sensor.
There are two trims, added together:

- **Short-term** (`var_lambda_integrator`). It jumps each time the mixture
  crosses between rich and lean, then ramps slowly until it crosses back. It can
  move ±20 %.
- **Long-term** (`nv_afr_trim_base`). When the short-term trim sits off-centre
  for a while, the difference is moved into a stored value, one step of 0.2 % at
  a time. There are **seven** stored values: one for idle and six for load bands.
  They survive switch-off.

The loop opens, so the trims stop adjusting, when any of these is true:

- coolant is below about 51 °C
- CPU2 is asking for load enrichment
- a limiter or fuel cut is active
- the link to CPU2 has failed
- the O2 sensor is not switching

### Step 5: multiply by pressure, but the *future* pressure

Fuel is injected before the air goes in, so when the throttle moves the pressure
measured now is already out of date. `calc_dmatx_pim` builds a model of manifold
pressure from throttle position and speed, runs it forward to the time of
injection, and adds the predicted *change* to the measured value. The steady
reading still comes from the real sensor, so errors in the model do not matter
when nothing is changing.

This is also where barometric pressure comes in: at altitude there is less
exhaust back-pressure, so the same manifold pressure moves slightly more air.

### Step 6: the fuel film

Some fuel lands on the port wall and evaporates later. Opening the throttle
therefore needs extra fuel, and closing it needs less. `update_fuel_transient`
works out this correction once per crank turn and it is added to the pulse width.
**(Inferred from its behaviour. The code calls it an ignition term, but it is
only ever added to fuel.)**

### Worked examples

Calculated from the ROM tables, for a warm engine with the trims at neutral:

| | Idle | Cruise | Full throttle, no boost | Full boost |
|---|---|---|---|---|
| RPM | 800 | 2400 | 3200 | 5200 |
| Manifold pressure | 35 kPa | 61 kPa | 99 kPa | 194 kPa |
| VE map value | 116 | 154 | 169 | 207 |
| Load enrichment | 0 | 0 | 0 | +42 % |
| **Pulse width** | **1.4 ms** | **3.1 ms** | **5.3 ms** | **17.4 ms** |
| Dead time at 14 V | 0.47 ms | 0.47 ms | 0.47 ms | 0.47 ms |
| Injector duty | 1 % | 7 % | 15 % | 78 % |

As a check, the third column can be turned round. For 14.7:1 with air at 50 °C,
those numbers imply injectors of about 550 cc/min, which is close to the
540 cc/min usually quoted for this engine.

### While cranking

None of the above is used. Pulse width comes straight from a coolant temperature
table (about 14 ms at 30 °C, 54 ms at 0 °C and over 90 ms at −20 °C), adjusted
for speed, battery voltage and altitude.

---

## 5. Firing the injectors

**Normal running is sequential.** Each injector fires once per cycle, in firing
order. The crank position at which it opens is chosen from load and temperature.

**During starting they fire in pairs.** Each pair gets half the fuel, twice per
cycle, until the engine passes 600 rpm or a short start-up count runs out.

To fire one injector, `injector_drive`:

1. rejects anything below 52 µs as too short to be useful
2. adds the **dead time**, the time the injector takes to open
3. switches the injector on immediately
4. loads the closing time into a hardware compare register

The hardware closes the injector when the timer reaches that value, so the pulse
length does not depend on what the CPU is busy with. If the injector is already
open, the pulse is extended rather than restarted.

Dead time depends strongly on battery voltage:

| Battery | 8 V | 10 V | 12 V | 13 V | 14 V | 15 V |
|---|---|---|---|---|---|---|
| Dead time | 1.81 ms | 1.01 ms | 0.63 ms | 0.55 ms | 0.47 ms | 0.39 ms |

Extra shots on all four injectors are added in a few cases:

- **As cranking begins**, once, to prime the engine. Below about 51 °C it is half
  the cranking pulse. On a warmer engine it is a fixed 10 ms, or 5 ms above 71 °C.
- **When the throttle is opened sharply** below 4000 rpm: a fixed 1.2 ms.
- **When fuel returns** after an overrun cut.

---

## 6. Calculating the ignition angle

```
 CPU2  ignition map (rpm, pressure)
          │
 CPU1     + coolant temperature correction
          │
          − (knock retard + overrun retard + limiter retard)
          │
          take the LOWEST of:  that result
                               the anti-jerk limit
                               the maximum allowed advance
          │
          + small per-cylinder idle smoothing
          + high-load cylinder adjustment
          │
          = angle, limited to 49° BTDC
```

**The base map.** CPU2 looks up `map_ignition_C12C` on the same speed and
pressure axes as the fuel map. With no corrections:

```
°BTDC ≈ 0.234 × map value − 6.2
```

| Condition | Map value | Advance |
|---|---|---|
| 800 rpm, 35 kPa | 120 | 22° |
| 2400 rpm, 61 kPa | 160 | 31° |
| 3200 rpm, 99 kPa | 152 | 29° |
| 5200 rpm, 194 kPa | 96 | 16° |

At idle the idle-speed controls hold the angle below the map value.

**Coolant correction.** Extra advance is added below about 17 °C, because a cold
mixture burns more slowly.

**Retards.** Knock retard is described in section 8. The others soften the return
of power after an overrun fuel cut, and reduce torque as a limiter is approached.

**Limits.** When the throttle is opened suddenly, the anti-jerk limit holds the
advance down briefly so that torque builds smoothly. Every limit works the same
way: the lowest advance wins.

**The odd cylinder.** On a warm engine above 4000 rpm and about 57 kPa, three
cylinders get 3° more advance and the last one in the ECU's count does not. The
ROM shows the effect but not the reason. A cylinder more prone to knock would
explain it **(inferred)**.

**Fixed timing.** Three situations override everything:

| Situation | Timing |
|---|---|
| Cranking | about 5° BTDC, fired directly from a crank pulse |
| Pressure sensor failed, or CPU link lost | 5° BTDC |
| Diagnostic terminal TE1 grounded, at idle | 10° BTDC (used to set base timing) |

---

## 7. Firing the coil

There is one coil and a distributor, so the coil fires every 180° of crank. The
signal to the igniter is `DOUT.0`:

- **high** = coil charging
- **high to low** = spark

```
            ┌───────── dwell ─────────┐
 DOUT.0 ────┘   current builds up     └──── off, spark burning ────
            ▲                         ▲
       charge starts                SPARK
```

### Turning an angle into a time

The angle has to become a moment on the 4 µs timer. The ECU:

1. picks the last crank pulse that leaves enough time to act (at least 0.71 ms)
2. converts the remaining angle to time, using the duration of the last 180°
3. subtracts 212 µs to allow for hardware delay
4. loads the result into the compare register `CPR0`

The hardware then switches the coil at that instant. Internally one count is
30° ÷ 256 = **0.117°**, so timing is far finer than the 30° between pulses.

### How long to charge the coil

Dwell comes from two tables multiplied together, for battery voltage and speed. A
weak battery charges the coil more slowly, so it needs longer.

| Dwell | 600 rpm | 1500 rpm | 3000 rpm | 6000 rpm |
|---|---|---|---|---|
| 10 V | 8.0 ms | 6.6 ms | 5.1 ms | 4.6 ms |
| 12 V | 6.7 ms | 5.6 ms | 4.3 ms | 3.9 ms |
| 14 V | 5.8 ms | 4.8 ms | 3.7 ms | 3.4 ms |

At 6000 rpm there are only 5 ms between sparks. The ECU therefore also enforces a
minimum *off* time (2 ms at 2000 rpm, falling to 0.75 ms at 8000), so the spark
has time to burn before charging begins again.

If the coil has been charging for 65 ms with no spark scheduled, as when the
engine stalls, the ECU fires it anyway. That stops the coil overheating.

### Checking that it worked

The igniter sends back a pulse (**IGF**) after each spark. If **four** in a row
are missing, the fuel is cut, so unburnt fuel does not reach the catalyst.

---

## 8. Knock control

A separate small processor listens to the knock sensor and gives CPU1 a level
from 0 to 3 for each combustion.

**Fast response.** Each knock adds retard: 0.23°, 0.47° or 0.70° depending on the
level. The step is doubled if the engine also knocked within the last few
combustions, and can be doubled again if no retard was in force. The retard then
decays by 0.23° about every half second.

**Slow learning.** Each of **three engine speed bands** has a stored value
(`nv_table_knock_info`) that rises when there is no knock and falls when there
is. It survives switch-off. This is how the ECU adapts to better or worse fuel.
The values belong to speed bands, not to cylinders.

**Combining them.** CPU2 supplies the most retard the engine might need at this
speed and load, from `map_max_knock_retard_C546` (up to 17°, and almost nothing
at light load). The retard actually applied is:

```
retard = maximum retard − (learned value − current knock retard)
```

and never less than zero. On good fuel the learned value is high and cancels the
map's allowance. On poor fuel it falls, and more of the allowance is used.

Knock control only works between 800 and 7200 rpm, off idle, with the coolant
above about 62 °C, and where the map allows at least 0.5° of retard.

> With no retard in force, `var_knock_retard` rests at 26 counts, not zero. That
> is an offset built into the arithmetic, not 3° of real retard.

---

## 9. Idle, boost and limiters

**Idle speed.** `calc_iscv` sets a target speed from temperature, time since
starting and electrical or air-conditioning load, then adjusts the idle air valve
to reach it. A learned value is stored for next time. Ignition timing makes the
fast corrections. Details are in
[idle_control_system.md](idle_control_system.md).

**Boost.** CPU2 drives the turbo pressure solenoid (TVSV) with a variable duty
cycle. The duty is set from throttle and speed, scaled down for gear, knock, hot
intake air or an active limiter, and then adjusted against measured pressure.

**Limiters:**

| Limiter | Acts at |
|---|---|
| Engine speed | 7400 rpm (lower when stationary) |
| Road speed | 180 km/h, above 4000 rpm |
| Boost | about 17.6 psi for 0.4 s |
| Overrun | throttle closed for 0.1 s above about 1350 rpm (higher when cold) |
| Missing spark confirmation | 4 in a row |

---

## 10. When something fails

| Failure | What the ECU does |
|---|---|
| Pressure sensor | Fixed pulse width (2.6 ms idle, 11 ms otherwise) and 5° BTDC |
| Temperature sensor | Default value, and carries on |
| Throttle sensor | Treats the throttle as closed |
| CPU2 stops responding | CPU1 notices within 88 ms that its heartbeat has stopped and pulses `DOUT.3` low for one tick, which looks like CPU2's reset line **(inferred)**. After three failures it uses the fixed fuel and timing above |
| Knock processor | Reset by CPU1; learned values return to default |
| Stored memory corrupt | Each value is stored with its complement; a mismatch clears them all to defaults |

---

## 11. Units cheat sheet

| Quantity | Conversion |
|---|---|
| Timer, pulse width | 1 count = 4 µs |
| Engine speed | `var_rpm_x_5p12` ÷ 5.12, or `var_rpm_div_25` × 25 |
| Pressure | kPa abs ≈ 1.022 × high byte − 1.2 |
| Battery | V ≈ 0.0774 × byte + 0.06 |
| Ignition, internal 16-bit | °BTDC = 0.1172 × count − 5.0 |
| Ignition, base byte | °BTDC = 0.234 × byte − 5.0 |
| Ignition, `dmatx_ign_obd` | °BTDC = 0.469 × byte − 29.8 |
| Knock retard | 0.1172° per count |
| Long-term fuel trim | 0.2 % per count from 128 |
| Temperature | see the table in section 3; formula in `roms/3S-GTE/convert.xlsx` |

`convert.xlsx` holds two pairs of ignition points that look contradictory: 75 and
85, and 86 and 128. They are the same two angles (5° and 10° BTDC) in two
encodings. The first pair is the OBD byte and the second is the internal value.

---

## 12. Symbols that were renamed

Several names in the disassembly were guesses that the code does not support. In
December 2026 75 of them were renamed in the two `Claude/` copies, with the comments
that repeated the same mistakes. The assembled bytes did not change. The main ones:

| Old name | New name | What it really is |
|---|---|---|
| `ignition_schedule_off` | `ignition_schedule_charge` | schedules the start of coil **charging** |
| `ignition_schedule_on` | `ignition_schedule_spark` | schedules the **spark** |
| `ignition_update_off_time` | `ignition_calc_charge_start` | spark time minus dwell, with a minimum off time |
| `var_ign_coil_on_time` | `var_ign_spark_time` | time of the last spark |
| `var_ign_dwell_min` | `var_ign_off_time_min` | minimum coil **off** time |
| `var_ign_dwell_offset` | `var_ign_dwell` | coil charge time |
| `var_ign_timing_min` | `var_ign_transient_limit` | an **upper** limit on advance |
| `var_overrun_advance` | `var_overrun_retard` | a retard |
| `var_open_loop_ign_corr` | `var_ign_ect_corr` | coolant temperature correction to timing |
| `var_ign_knock_retard_base` | `var_ign_base_advance` | base advance, before the retards |
| `var_ign_cold_advance` | `var_ign_base_advance_ramped` | the same, rate-limited |
| `dmatx_knock_retard` | `dmatx_total_retard` | the sum of all the retards, not only knock |
| `dmatx_ign_corr_cpu2` | `dmatx_knock_retard_applied` | the knock retard now in force |
| `dmatx_ign_retard_pair` | `dmatx_ign_cyl_advance_pair` | extra **advance**, one value for the last cylinder, one for the rest |
| `update_ign_timing_blend` | `update_fuel_transient` | transient fuel, not ignition |
| `var_ign_blend_out` | `var_fuel_transient_out` | its result (likewise the other `var_ign_blend_*`) |
| `dmatx_ign_timing_fallback1` | `dmatx_fuel_transient_rpm1` | coefficient for that transient fuel (likewise `2`) |
| `var_accel_enrich` | `var_overrun_fuel_reduction` | a fuel *reduction* on overrun |
| `var_inj_pw_base` | `var_inj_pw_learned_corr` | a slow learned correction, not the base pulse width |
| `update_lambda_stft` | `update_fuel_trim_slow` | the slow trim, not the short-term one |
| `injector_cold_start` | `injector_prime_warm` | the priming shot for an engine **above** 41 °C |
| `var_adc_o2_heater` | `var_adc_o2_signal` | the O2 sensor **signal** |
| `var_adc_o2_sensor` | `var_adc_unk_0C` | converter channel 12, not identified |
| `var_knock_cyl_idx` | `var_knock_rpm_band` | engine speed band, not cylinder |
| `var_iscv_relay_cnt` | `var_cpu2_link_health` | CPU2 heartbeat monitoring |
| `var_iscv_error_cnt` | `var_cpu2_link_missed` | time since the last heartbeat |
| `var_nv_trim_unk_98` | `var_nv_baro` | learned barometric pressure |

The **old names are still used** in the parent `.ASM` files, the DIAG16 builds and the
ST205 disassemblies, so use this table when comparing them.

---

## 13. What is still not known

- What `var_inj_pw_learned_corr` corrects. It is learned slowly, only in closed loop, and
  its effect shrinks as airflow rises. That fits charcoal canister purge, and
  CPU2's `DOUT.0`, which is high only in that mode, would then be the purge valve
  **(inferred)**.
- What `var_nv_trim_unk_96` represents. It is learned from the O2 sensor during
  throttle transients and scales the fuel-film correction, so it may track
  deposits in the ports **(inferred)**.
- The real signals on converter channels 6, 7, 9, 12 and 13.
- The reason one cylinder is given 3° less advance.
- The knock processor's own program. Only its connection to CPU1 is visible.

None of this has been checked on a running engine. The timing and dwell figures
could be confirmed on the bench by measuring the coil signal against the crank.

---

**More detail:** [ecu_overview.md](ecu_overview.md) ·
[adc_system.md](adc_system.md) ·
[fuel_calculation_system.md](fuel_calculation_system.md) ·
[ignition_system.md](ignition_system.md) ·
[knock_sensor_system.md](knock_sensor_system.md) ·
[idle_control_system.md](idle_control_system.md) ·
[dma_link_system.md](dma_link_system.md)
