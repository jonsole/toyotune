# D151803-9651 Reverse Engineering Session Journal

> **On annotations.** This file is a chronological log and entries are left
> as written, including the ones that turned out to be wrong — the mistakes
> and how they were caught are part of what it records. Where a later session
> contradicted an earlier claim, the original text stands and a **⚠** note is
> added beneath it pointing to the entry that corrects it. So: a **⚠** block
> is always a later addition, and an entry without one has not been
> revisited — which is not the same as having been confirmed.

## Session overview
Reverse engineering of Toyota 3S-GTE ECU CPU1 ROM (Toshiba D8X / Denso 8X MCU).
Working file: D151803-9651.ASM (IDA Pro disassembly, CP437 encoding - see
"Claude/ working copies converted to UTF-8" below -, \r\n line endings)

---

### Renaming the symbols that review showed to be wrong (2026-12-26)
75 symbols renamed across both `Claude/` copies, and the comments that repeated the same
mistakes corrected. Old -> new for the main ones is `how_the_ecu_works.md` § 12. Both copies
still assemble to the same bytes as their parents.

**Not renamed anywhere else.** The parent `.ASM`s, the DIAG16 source, `D151804-0461`/`0471`/
`0481` and the board firmware's comments keep the old names. `rom_port` leaves names the target
already has alone unless told otherwise, so a future port will list these as differences: take
the new name.

**Two more findings while doing it:**
- **`var_cnt_EA`-`EE` count seconds, not 32 ms ticks.** They advance at `loc_D1FD`, only
  when `var_cnt_C8` reaches 0x7A (122 x 8 ms). So lambda-stuck is 90 s, not 2.9 s; the O2
  mid-band fault is 60 s; the O2 swing window is 10 s; the `EA` warm-up steps are 30/60 s.
- **`var_adc_lambda` positive means LEAN.** `4C.6` is therefore a persistently *lean*
  fault, and `var_fuel_trim_slow` rises when the mixture reads lean.

**Left alone because the meaning is not known:** `var_nv_trim_unk_96`, `dmarx_unk_240`/`241`,
and ADC channel 0x0C (now `var_adc_unk_0C`).

---

### Review of 9651/9661 against the docs, and what it overturned (2026-12-26)
Both ROMs read end to end and compared with each other and with every document here.
New reader-facing write-up: `how_the_ecu_works.md`. The names below are the old ones; see
the rename entry above.

**Clean:** both `Claude/` copies assemble to the same bytes as their parents and the
stock images, and all inter-CPU slots line up in both directions.

**Overturned, with the evidence:**
- **NE is 24 pulses per 720°, 30° each**, not 24 per revolution. `ne_sum3` is 180°;
  `RPM = 7.5e6 / ne_sum3` only works that way.
- **Timing is 0.1172° per count** (30°/256), `°BTDC = 0.1172 D − 5`. The maximum is 49°
  BTDC, not 90. This reconciles the two `convert.xlsx` pairs: 75/85 are OBD bytes, 86/128
  are 16-bit values. Knock retard uses the same 0.1172°, not 0.5°.
  The board firmware (`ecu_scale.c`) was corrected to match on 2026-12-26.
- **`DOUT.0` = 1 is charging; the falling edge is the spark.** `ignition_schedule_off`
  schedules charging and `_on` schedules the spark.
- **`update_ign_timing_blend` is fuel**, not ignition: its output only reaches the
  injector pulse width.
- **`var_inj_pw_base` is not the base pulse width.** That is `dmarx_scaled_ve` ×
  enrichments × trims × `dmatx_pim`.
- **ADC channel 2 is the O2 signal**, not heater current (threshold = 0.450 V).
- **Knock learning is per RPM band**, not per cylinder. `var_diag_errors_5.7` means
  knock control active.
- **`46.7` is CPU2 heartbeat/link failure.** "ISC relay monitoring" in
  `iv6_4ms_process` is that heartbeat check.
- **`var_cnt_C7`–`CC` tick every 8 ms**, not 4, and `copy_dma_tx` runs in the same slot.
  CPU2's identical `process_8ms` is labelled correctly. So knock retard decays 2 counts
  per 0.5 s, not 256 ms.
- Battery ADC **rises** with voltage. Three documents had it inverted.

**The `.asm` names and comments that said the above** were corrected afterwards - see the
entry above.

---

### Renaming the abs() helpers, and correcting what the header said about them
Starting on 9651 itself, and the first thing worth knowing is that the "39%
named" figure badly understates where it is. **All 158 functions are named**,
and **409 of 425 RAM variables**. Of the 1178 symbols still carrying an IDA
name, 1146 are `loc_`/`locret_` branch labels — internal jump targets, not
things that want names. What actually remains is 16 unnamed RAM variables and
about 30 ROM-side data tables. That is a finishable list, not a wall.

**`set_knock_sensor_err_flag` and `check_knock_sensor_err_flag` have nothing to
do with knock.** A previous session had already worked this out and written it
up properly on `var_diag_errors_5`'s declaration and on the functions' own
header: bit 0 is a generic "did I negate D for an abs()" remember-bit, and the
pair is a disguised abs()/restore-sign idiom sharing a `negate_rD` tail. What
never happened is the rename, so the misleading names stayed and kept doing
their damage — they are what made me look twice at a knock reference in
pulse-width code.

Renamed to match the entry point they share:

    set_knock_sensor_err_flag   -> negate_rD_mark
    check_knock_sensor_err_flag -> negate_rD_if_marked

Applied across 9651, 0461 and 0481 (9661 and 0471 have neither). All assemble
byte-identical.

**And a factual correction to that header.** It hedged that the flag is "only
genuinely about the knock sensor at knock-subsystem call sites (e.g.
`knock_mcu_update`)". There are no such call sites. All **17** calls come from
`calc_dmatx_pim`, `no_enrichment`, `ramp_limit_inj_pw`,
`ramp_limit_inj_pw_simple`, `update_ign_timing_blend` and `calc_iscv` —
manifold pressure, fuel, ignition and idle. `knock_mcu_update` calls neither.
The knock association existed only in the names.

**Noted for whoever picks up the PW ramp limiter next:** `0CCCDh` is the zero
point of a biased signed representation used throughout it —
`reset_pw_ramp_limiter` initialises both `unk_1C2` and `unk_1C4` to exactly
that, and every site does `sub d, #0CCCDh` to unbias, works on the magnitude,
then `add d, #0CCCDh` to re-bias, with saturation to `0FFFFh` on overflow.
`0CCCDh` is 0.8 x 65536, which is presumably where the choice comes from. The
five variables in that cluster (`unk_1C0`-`unk_1C8`) are the most tractable of
the 16 remaining, being one coherent subsystem, but they are not named here —
I could describe the arithmetic without being able to say what each term *is*,
and a guessed name is worse than none.

*Update:* one of the five has since been named. `unk_1C4` is
`var_fuel_trim_slow`, the long-term fuel trim — it turned out to carry a
complete control law, which is what a guessed name would never have
captured and what made it nameable on evidence (see the revision note
further down, and `fuel_calculation_system.md`). The other four keep their
`unk_` names on exactly the reasoning above: `unk_1C0`/`unk_1C6` are
genuinely multi-role scratch, `unk_1C2` has a stable role but no name
shorter than its description, and `unk_1C8` is a partially-traced
pressure-linked bound.

---

### The three unreachable blocks: as far as static analysis goes
Exhausted the comparative angles on 0471's PORTB.4 / PORTB.1 / DOUT.3 blocks.
They remain unexplained, but the characterisation is now complete enough that
the next step is a bench test rather than more reading.

- **PORTB.1 and PORTB.4 are touched nowhere else** — not in 0471, not in 9661.
  They exist solely for these blocks. PORTB.2, .3 and .5 all have other roles,
  and PORTB.3 is the thermostatic output with hysteresis found earlier.
- **The three pins move as a group, with PORTB.1 inverted** relative to the
  other two. Condition met: PORTB.4 high, PORTB.1 low, DOUT.3 high for up to
  ~1.95 s (`unk_B9`, `3Dh` ticks at ~32 ms) then low. Condition not met:
  PORTB.4 low, PORTB.1 high, DOUT.3 low — exactly the state 9661 writes
  unconditionally.
- **`Jon_ST205_ECU`'s own 0471 build has identical thresholds**, so nobody has
  ever tuned them. Stock and unreachable in every ST205 CPU2 image here.
- No UK CPU2 image exists (`D151804-0491`), so there is no fourth variant to
  compare against.

**The experiment.** Force RPM to 8000 with the stimulator and fake an
over-temperature coolant reading, then watch the three pins. Worth noting the
stimulator's DAC drives MAP and throttle only — `spi_dac.h` says so — so ECT
has to be faked with a resistor in place of the sensor rather than in
firmware. Everything else needed is already on the bench.

That is where I would leave it: the static evidence is exhausted, and one
bench run would answer it outright.

---

### Two DMA loose ends closed, and a paragraph I silently deleted
**`word_16D` had a writer all along.** Recorded as "no writer found on CPU2",
which was not a finding: my writer scan matched only stores to names beginning
`dmatx_`, and this field is called `word_16D`. Exactly the shape of the
`table_odb` miss, and the third time this session a "nothing references it"
claim turned out to be the search rather than the ROM. Every such claim should
be treated as provisional until the search itself has been checked.

What it is: `calc_ignition_timing` picks a two-byte entry from
`table_rpm_ignition_retard` (selected by `var_flags_45` bit 1, zeroed when the
gating flags are clear) and stores both bytes with one `st d`. **It is not a
16-bit number.** CPU1 uses *one* of the two, chosen by crank position —
`bg_ne_process` loads the high byte, substitutes the low byte when
`va_ne_count_2 < 30h`, then adds it to the ignition timing. Two alternative
retard amounts for different parts of the crank cycle, which explains why CPU2
writes them together and CPU1 never reads them together.

Renamed `dmatx_ign_retard_pair` and `dmarx_ign_retard_hi`/`_lo` in both ECU
pairs plus 0481, the ST205 code checked instruction by instruction rather than
assumed parallel: same `st d` from a table entry, same `va_ne_count_2 >= 30h`
selection.

**The `0x238` hole was an unnamed `.block 1`** between
`dmarx_fuel_enrichment` and `dmarx_knock_unk_239`, which is why the received
block appeared to have a gap. Now `dmarx_unk_238`; nothing reads it, so it
stays `unk_`.

**A tooling lesson that cost real content.** Commit `ef9cfe4` silently deleted
three paragraphs of `dma_link_system.md`. The edit replaced everything between
two headings — `s[:i] + new + s[j:]` — and the three reverse-direction
anomalies happened to sit between them. Nothing failed, the file assembled
fine, and the loss went unnoticed until I went looking for one of those
paragraphs to update it and could not find it. Recovered from `git show
b62b538` and restored, two of the three now marked resolved.

A slice replacement between two anchors deletes whatever is in the middle, and
does it silently. Replace a *known* string, or assert on what is about to be
discarded — do not span from one landmark to another and assume you know what
lies between.

All five working copies assemble byte-identical.

---

### The ECT threshold ladder, and a trap in the calibration spreadsheet
Following up the three unreachable blocks. They are still unexplained, but two
useful things came out of looking properly.

**There is a ladder of ECT thresholds in `D151804-0471`**, five of them, and
`0F7C0h` — the one in those blocks — is the highest:

| threshold | what it gates |
|---|---|
| `0ED40h` / `0EF80h` | **PORTB.3**, a hysteresis pair: set above, clear below |
| `0F140h` | a block also testing `unk_E4` and RPM |
| `0F240h` / `0F3C0h` | `var_flags_44` bit 1, another hysteresis pair |
| `0F300h` | a block also testing `dmarx_tha` |
| `0F7C0h` | the three unexplained blocks |

The hysteresis pairs are worth noting in their own right — **PORTB.3 is driven
thermostatically off coolant temperature**, on at `0EF80h` and off at `0ED40h`.
That is a genuine temperature-controlled output, unlike the `0F7C0h` blocks.

So `0F7C0h` is not an impossible value, just the hottest thing this ROM tests
for. **It is the RPM half that makes the pair unreachable** — `0A0h` is 8000
rpm, above this same ROM's fuel-cut thresholds of 7200/7400. A severe-overheat
response with a second condition that can never be met reads like a feature
disabled by calibration rather than by deleting the code, which is an ordinary
thing to find. That is inference, not evidence, and is labelled as such.

**The trap: do not extrapolate from `temp_sensor_calibration.xlsx`'s tail.**
Its last points are 236 -> 95.0, 236 -> 96.4, 237 -> 98.6, 238 -> 100.6,
239 -> 100.0 degC. Noisy and non-monotonic, because that is measurement scatter
at boiling — the data simply stops where the kettle did. I tried to convert
`0F7h` = 247 to a temperature by extending the last two points and got 95 degC,
i.e. *cooler* than the 239 point, because those two have a negative slope. The
only defensible statement about anything above 239 is "well above 100 degC".
The earlier entries that quote "~110 degC" and "over 100 degC" for this
threshold should be read with that in mind: the direction is right, the number
is not supportable.

---

### The chargecooler pump drive: found, PORTA.3 on CPU2
Jon described the behaviour precisely — the pump runs about 30 seconds after
the throttle is moved, stops if the car is left at idle, and does not run at
all when a water-level fault is present. That is enough of a fingerprint to
search for, and it is all there in `D151804-0471`.

**PORTA.3, active low.** Two ~1 second counters, each reset by a condition,
each compared against a threshold. The pin is driven LOW only while both are
under their limit; if either runs past, PORTA.3 goes high and both counters
are slammed to `0FFh` so the pump stays off until something resets them.

    var_cnt1s_throttle_C4   reset while dmarx_var_flags_46 bit 2 is CLEAR,
                            which is CPU1's var_flags_46.2 - "cleared when
                            throttle open, set when closed for a certain
                            period". Threshold 1Eh = 30 -> ~30 s of running
                            after throttle movement, then off.

    var_cnt1s_level_C3      reset while var_input_bits bit 3 is SET, i.e.
                            while PORTC.6 reads LOW - the healthy state of the
                            level input. Threshold 19h = 25 -> a sustained
                            level fault stops the pump.

The ~1 s tick is a two-stage prescale: `increment_counters` bumps `0C3h`-`0C4h`
only when `var_cnt8ms_1s_prescale_B0` reaches `7Ah`, and that prescaler is
incremented in `process_8ms`. 122 x 8 ms = 976 ms.

So the same PORTC.6 input does both jobs: at ~2.9 s it raises diagnostic 54,
and at ~25 s it inhibits the pump. That is why the monitor was findable and
the drive was not — they share an input but nothing else.

**Why the previous entry got this wrong, which is the part worth keeping.**
It compared the MR2 pair against the ST205 pair asking *which output bits does
each ROM touch*, found the sets identical on CPU1 and only the unreachable
blocks differing on CPU2, and concluded the ECU does not drive the pump. But
**PORTA.3 is driven in both ROMs** — in `D151803-9661` by an overheat/high-load
warning gated on ECT/speed/RPM/PIM/THAM with a 32 ms counter, and in
`D151804-0471` by this. Same pin, different function per car. A bit-set
comparison cannot see that, and no amount of rerunning it would have.

The lesson is narrower than "I was wrong": a comparison is only as good as the
thing it compares, and "which pins are touched" is a much weaker question than
"what decides each pin". The negative result was stated far more confidently
than a method that coarse could support.

Also of note: the three conditional blocks earlier in the same file — the ones
with the unreachable ECT-and-RPM thresholds — are still unexplained. They are
not the pump. Their annotation now says so and points here.

---

### The chargecooler pump drive: search closed, it is not in these ROMs

> **⚠** Wrong — see "The chargecooler pump drive: found, PORTA.3 on CPU2"
> above. The drive is PORTA.3, a pin *both* ROMs touch, so the bit-set
> comparison this entry rests on could never have found it. The ECU does
> control the pump.
A negative result, but a well-bounded one. The question that started this
whole thread was where the ST205's ECU-controlled chargecooler pump is driven.
It is not driven by either CPU of the ECU pair we have.

The method was to compare the MR2 pair (no chargecooler) against the ST205
pair (has one) for any output the ST205 drives and the MR2 does not:

- **CPU2, 9661 vs 0471:** the only difference is the three conditional blocks
  on PORTB.4 / PORTB.1 / DOUT.3, and their two conditions cannot both be met —
  over ~110 degC coolant *and* over 8000 rpm, when every other RPM threshold in
  that same ROM converts to a sensible engine speed (3200, 3800, 4000, 5200,
  and 7200/7400 as an obvious fuel-cut pair). `0A0h` alone sits above all of
  them, which reads like a feature deliberately calibrated off rather than an
  accident.
- **CPU1, 9651 vs 0461:** identical sets of output bits touched, register for
  register and bit for bit. The single count difference is `PORTB.1`, which the
  ST205 writes *fewer* times, not more. Nothing ST205-specific is driven there.

Both variables the 0471 blocks test were re-verified rather than assumed:
`dmarx_ect`, `dmarx_tps`, `dmarx_pim2` and `dmarx_battery` all sit at exactly
`+0x133` from their CPU1 counterparts, so the ECT reading is the right
variable, and the branch senses were re-read after the `cmp`/`bcs` semantics
were established.

**So the ECU monitors the chargecooler and does not drive it.** The monitor is
solid and traced end to end: PORTC.6 on CPU2, ~2.9 s debounce, through
`var_flags_47.2` and `dmatx_status1` to CPU1's `update_diag_obd` and out as
diagnostic code 54. Both ST205 CPU1s carry it — 0461 and 0481 share the `97h`
commit mask where the MR2's 9651 uses `1Fh`.

One gap remains, and it is the only place left to look: **`D151804-0491`, the
UK ST205 CPU2, has no ROM image in the repo.** If the drive is enabled on any
variant, that is the one variant not checked. Otherwise the pump is switched
by something other than the ECU on this car, with the ECU only watching a
level or feedback line.

### A repo-wide build check: roms/verify_all_roms.py
Renames are supposed to be inert and this asserts it across every source at
once, rather than relying on remembering which files a session touched.

    python roms/verify_all_roms.py                  # every source
    python roms/verify_all_roms.py --vs-ref master  # also diff against a ref

Two things it gets right that a naive version does not. It finds the shipped
image for a `Claude/` working copy in the *parent* ECU directory, which is
where images live — those copies are the files most worth checking and a
same-directory lookup silently skips every one of them. And it distinguishes
"a ROM that stopped building" from "an .asm that was never a ROM": the repo
holds extracted routines kept as annotation examples and standalone bring-up
programs, and reporting those as failures buries a real regression. Only a
source with an image beside it counts as a failure when it will not assemble.

On the 3S-GTE family: 24 sources, 8 image comparisons, 0 failures.

Two pre-existing issues it surfaced, neither caused here:
`D151804-0471/toyotune/D151804-0471_DIAG16_32K_JS.ASM` does not assemble, and
`D151804-0481`'s image is named `D151804-0481_ORIGNAL.bin` — the typo is in
the filename, and the matcher now tolerates a suffix like that when it is
unambiguous.

---

### D151804-0481 (UK ST205 CPU1) ported from 0461
The cheapest port yet, because the two ROMs are the same car for different
markets: **their RAM layouts are identical.** 209 hand-named symbols are
shared and every one sits at the same address, none shifted — where
9651 -> 0461 had piecewise shifts of 0, -4, -6 and -8 across the map. Only
the ROM addresses moved, so RAM variable names port verbatim and only table
and label names needed their embedded address adapted.

New `Claude/D151804-0481.asm` (CP437 -> UTF-8, no replacement characters).
Two passes: 87 exact function-signature matches gave 287 new names and 4
updates (IDA's bare `IV4`/`IV6`/`IV9`/`IVc` vectors gaining descriptive
names), then a windowed pass over 18018 uniquely-matching instruction
windows gave 313 more with **zero** conflicts against what the first pass had
just set. Nothing was rejected in the first pass at all.

**0481 goes from 6 to 662 hand-named symbols**, and assembles byte-identical
to `D151804-0481_ORIGNAL.bin` (its shipped image — the filename's typo is
pre-existing).

Worth noting what made this one clean where the first port was not: 0461 had
already been corrected, so the DMA names it carries are the shifted-correct
ones, and none of the off-by-one propagated onward. Porting from a corrected
source is the whole difference.

---

### The dmarx_* shift applied
Renamed every `dmarx_*` in both CPU1 ROMs to the identity of the CPU2 variable
it actually receives: **28 in 9651, 27 in 0461**, plus `scale_by_dmarx_167` ->
`scale_by_dmarx_241` and its 0461 counterpart, whose names embedded the CPU2
address of the variable they read. Both still assemble byte-identical.

**A third confirmation of the offset turned up while checking the plan**, and
it is the cleanest of the lot. The received block is 34 bytes. At `+0xD9` the
CPU2 window is `0x14D`–`0x16E`: it starts exactly on `dmatx_ve_corr_map`, the
first `dmatx_*` variable, and ends exactly on the last byte of `word_16D`, the
last one. At the old `+0xDA` it would run `0x14C`–`0x16D`, beginning
mid-variable and truncating a 16-bit word — the low byte would never be
transmitted. A DMA window that starts and ends on variable boundaries at both
ends is not a coincidence.

**Naming rule.** Each CPU1 slot takes its CPU2 peer's stem, with any embedded
address rewritten to the CPU1 address. Where 0471 had only an `unk_` at the
peer address, 0461 falls back to 9651's corrected stem at the same block
index, the two pairs' blocks being structurally parallel — that is what keeps
`scaled_ve`, `lambda_trim` and `status1` alive on the ST205 side. Those are
marked as parallel-derived rather than peer-derived.

The warning blocks in both ROMs have been rewritten: they now record that the
shift *has* been applied, the derivation, all three checks, and the current
correspondence table.

**Two things this changes about earlier conclusions.** `dmarx_lambda_trim` on
9651 is now `dmarx_ign_timing` — so the byte `update_diag_obd` bit-tests was
never a lambda trim. And the six names "resolved" via the old offset in an
earlier entry are all superseded.

**A tooling bug this surfaced.** `apply_renames`' collision guard rejected
`A -> B` whenever `B` already existed, without noticing that `B` was itself
being renamed away in the same batch — a chain, not a collision, and exactly
what a block-wide shift is made of. The guard now exempts targets that are
themselves rename sources. The existing test for simultaneous swaps had not
caught it because its fixture only *referenced* the colliding name rather than
defining it as a label; the fixture now defines it, and the test fails against
the old guard.

---

### 9651 CPU1 -> 9661 CPU2: this direction is correct
Checked name by name, with the alignment pinned without names. Offset `+0x13B`
holds for the word-copied region, and it holds for real reasons:

- **Hardware:** CPU1 transmits from `0x200` (`ASR3`), CPU2's `copy_serbus_rx`
  word-copies into `dmarx_pim2` at `0xC5`. `0x200 − 0xC5 = 0x13B`.
- **16-bit anchor, behaviourally:** CPU1 does `st d, var_ect` then
  `st d, dmatx_ect` — a 16-bit ECT at `0x204`. CPU2 does `ld d, dmarx_ect` at
  `0xC9`. `0x204 − 0xC9 = 0x13B`, and a 16-bit value cannot be off by a byte.
- **Fifteen exact same-slot semantic matches:** pim2, tps, ect, inj_pw_inj1,
  pim, tha, tham, battery, nv_trim_pim, nv_trim_o2, lambda_state, adc_lambda,
  obd_inj, obd_iscv, obd_o2_sensor. Contrast the CPU2 -> CPU1 direction, where
  every name was one slot behind.

The seven remaining differences are cosmetic stem spellings at the same slot
(`cmd_startup`/`cnt_startup` — almost certainly a typo for "cnt";
`knock_retard_info`/`knock_info`; `ign_obd`/`obd_ign`; `knock_retard`/`knock`)
plus two slots where the two sides hold genuinely different readings and one
of them is wrong:

    0x216  CPU1 dmatx_ign_corr_cpu2     vs  CPU2 dmarx_add_enrichment_DB
    0x21C  CPU1 dmatx_pw_loop_mode      vs  CPU2 dmarx_dout0_duty_E1

Not alignment errors — the slot is the same — but worth resolving from each
side's writer and reader.

**The tail does not follow the offset.** Bytes 30–34 are copied individually
into CPU2's low flag area: `dmatx_error_flags1`/`_2` (0x21E–0x21F) →
`dmarx_unk_4B` (0x4B, 2 bytes — which could now be named
`dmarx_error_flags`), `dmatx_flags_46` → `dmarx_var_flags_46` (0x42),
`dmatx_flags_1` → `dmarx_flags_1` (0x4E), `dmatx_limiter_flags` →
`dmarx_limiter_flags` (0x43). Bytes 0x223–0x225 are not consumed by CPU2.
CLAUDE.md now says so, since `+0x13B` applied to a tail byte gives a wrong
address.

---

### All four DMA offsets from hardware, and what that costs the dmarx_* names
Derived every offset from the buffer registers and unpack routines, no names
involved:

| pair | CPU2 -> CPU1 | CPU1 -> CPU2 |
|------|--------------|--------------|
| `9651`/`9661` | `+0xD9` (TX `0x14D`, unpack dest `0x226`) | `+0x13B` (TX `0x200`, dest `0x0C5`) |
| `0461`/`0471` | `+0xD0` (TX `0x150`, unpack dest `0x220`) | `+0x133` (TX `0x1FA`, dest `0x0C7`) |

**Only the CPU2 -> CPU1 direction was ever wrong, and it was wrong by one in
both pairs.** The CPU1 -> CPU2 values match what the name pairs gave. So this
looks like a single mis-set byte in the original 9651 work that then travelled
to the sibling ECU with everything else.

**The thing that does not add up, stated plainly.** Under the corrected
offset, 26 of the ~28 `dmarx_*` names in each CPU1 ROM sit exactly one
variable behind their CPU2 peer — `dmarx_ign_timing` lands on
`dmatx_ign_timing_fallback1`, `dmarx_fuel_enrich` on
`dmatx_fuel_enrichment`'s neighbour, and so on all the way down the block.
Taken at face value that is 26 names agreeing with the *old* offset, which
looks like strong evidence against the new one.

It is not, because it is circular: CLAUDE.md says the old offset was
"confirmed via cross-named pairs", and these names were assigned by applying
it. Their mutual consistency is a property of how they were generated, not
evidence about the hardware.

**Two independent checks settle it the other way.** Both ECU pairs put CPU2's
`dmatx_status1_*` at exactly the address CPU1 bit-tests in `update_diag_obd`:

    MR2    CPU1 0x242   +0xDA -> dmatx_unk_168      +0xD9 -> dmatx_status1_169
    ST205  CPU1 0x23C   +0xD1 -> dmatx_unk_16B      +0xD0 -> dmatx_status1_16C

Two ECUs landing on the same *kind* of variable independently is not
coincidence, and it is a functional match rather than a naming one: on the
ST205, `update_dmatx_status_flags` sets that byte's bits 3 and 4 from
`var_flags_47`, which is exactly the pair of bits `update_diag_obd` tests.
Under the old offset CPU1 is bit-testing a flat calibration constant, which
is the nonsense this whole thread kept producing.

**Left unrenamed on purpose.** Shifting 26 names by one in two ROMs on the
back of this analysis is not something to do with a search-and-replace,
especially as the *semantic* stems shift too, not just the numeric suffixes.
Instead both CPU1 ROMs now carry a warning block at the head of the `dmarx_*`
declarations giving the derivation, the circularity, the two checks, and the
full CPU1-address <- CPU2-address-and-name correspondence for every entry. The
information is recorded where anyone reading those names will see it; the
rename is a deliberate decision for later.

---

### Diagnostic 54 traced end to end: it is PORTC.6 on CPU2
With the DMA offset fixed the rest fell out quickly. The chain, all of it read
from the code rather than inferred:

    PORTC bit 6 reads HIGH
      check_io_inputs inverts it into var_input_bits bit 3 (set when LOW)
      update_odb_flags counts unk_B8 up while it is high, clearing on low
      unk_B8 >= 5Ch  ->  nibble bit 3 of dmatx_diag_mode_16D
      nibble non-zero -> var_flags_47 bit 2
      update_dmatx_status_flags -> dmatx_status1_16C bit 3
      DMA -> CPU1 023Ch bit 3
      update_diag_obd bit-tests it -> var_error_flags2 bit 7
      commit mask 97h -> nv_diag_errors_2 bit 7 -> code 54

`unk_B8` sits in the `0B2h`-`0BAh` block that `increment_counters` bumps every
~32 ms, so `5Ch` = 92 ticks is a debounce of about **2.9 seconds**. The two
neighbouring blocks in `update_odb_flags` are the same idiom on other inputs,
with counters `unk_B6` and `unk_B7` and a `99h` (~4.9 s) debounce — three
sibling counters used identically, which also settles the `unk_B9` timing
question from earlier in the session: they are all 32 ms counters.

**ST205-only on both sides, which is the cross-check.** `D151803-9661` reads
the same PORTC.6 into the same `var_input_bits` bit, but has no debounce block
for it at all; and `D151803-9651`'s commit mask is `1Fh`, which excludes bit 7,
so the MR2 pair could not report this code even if its CPU2 raised it. Two
independent ways of not having the feature, in the two ROMs for the car that
does not have the hardware.

**So PORTC.6 on CPU2 is the chargecooler pump/level input**, monitored with a
~2.9 s debounce. That is the question this whole thread started from, and it is
now testable on the bench rather than argued about: drive PORTC.6 high for
three seconds and code 54 should appear.

What is still **not** established is what *drives* the pump. This is the
monitor. The earlier candidate — the three conditional output blocks in 0471
that 9661 writes unconditionally — remains unexplained: its thresholds decode
to over 100 degC coolant AND over 8000 RPM, which cannot co-occur, and nothing
found since changes that.

**Worth recording about the method.** Every wrong turn in this thread came from
trusting derived data over a measurement that was available the whole time: the
name-derived DMA offset over the buffer registers, a guessed table layout over
the interpolator's own code, a doc's opcode column over the vendor table. The
thing that broke the deadlock was not more analysis but Jon's two facts — the
part number and that the code was live — each of which eliminated a whole
branch immediately.

---

### Diagnostic 54 explained: the DMA offset was off by one
Jon confirmed the car's CPU2 is `D151804-0471` — the same part with the flat
table — and that code 54 was **live**, not stored. Both of my escape hatches
were gone, so the error had to be in the mapping itself. It was.

**CPU1 does not receive into the `dmarx_*` variables.** DMA lands in
`var_dma_rx_buffer` (`0x1D8` on 0461), and `copy_dma_rx` then word-copies 34
bytes from there into `0x220`–`0x241`. So the `dmarx_*` block is a *copy*, and
its correspondence to CPU2 depends on where CPU2's transmit buffer starts —
which the hardware states outright:

    0471 (CPU2)  st d, ASR3 <- #8150h        transmit buffer at 0x150
    0461 (CPU1)  copy_dma_rx dest starts     0x220
                 => offset = 0x220 - 0x150 = 0xD0

    9661 (CPU2)  st d, ASR3 <- #814Dh        transmit buffer at 0x14D
    9651 (CPU1)  copy_dma_rx dest starts     0x226
                 => offset = 0x226 - 0x14D = 0xD9

**Both are one less than the name-derived values** — `0xD1` and `0xDA` — and
`0xDA` is the number CLAUDE.md has carried all along, "confirmed via
cross-named pairs", i.e. by the same flawed method. The names sit on the wrong
byte of some 16-bit variables, and taking the modal difference launders that
into a confident wrong answer. The 16-bit variables actually settle it the
other way: `copy_dma_rx` copies *words*, so a 16-bit pair must align exactly,
and `dmatx_rpm_x_5p12` @`0x158` → `dmarx_rpm_x_5p12` @`0x228` is `0xD0`. That
was the minority vote I dismissed as a 16-bit artefact. It was the only
trustworthy vote in the set.

**So CPU1's `0x23C` is CPU2's `0x16C`, not `0x16B`** — `dmatx_status1_16C`,
not the flat table byte. And that lands the pieces exactly:

    CPU2 update_dmatx_status_flags builds a status byte bit by bit:
      bit 3 (0x08) <- var_flags_47 bit 2
      bit 4 (0x10) <- var_flags_47 bit 3
    CPU1 update_diag_obd BIT-TESTS exactly bits 3 and 4 of what it receives
      bit 3 -> var_error_flags2 bit 7 -> diagnostic code 54 on the ST205
      bit 4 -> var_error_flags2 bit 2

Two independent structures agreeing on the same two bit positions is the
confirmation. Under the old offset CPU1 would have been bit-testing a flat
calibration constant, which is exactly the nonsense that kept coming out.

`var_flags_47` bit 2 is set by `update_odb_flags` when the low nibble of
`dmatx_diag_mode_16D` is non-zero — a real, condition-driven flag. Code 54 is
live because something genuinely sets it. Finding what feeds that nibble is
the next step, and it is now a well-posed question.

**What this invalidates.** Every `dmarx_*` name whose suffix encodes a CPU2
address is off by one, and worse, any name carried across *semantically* from
CPU2 now refers to its neighbour. The six names "resolved" via `0xD1` in an
earlier entry are wrong, and `dmarx_status1_16C`/`dmarx_status2_16E` and
friends need re-deriving. Not corrected yet — it needs a careful pass over the
whole block on both pairs rather than a search-and-replace, since the
semantic names shift as well as the numeric suffixes.

**Method note.** The lesson is narrower than "check your work". Three times
this session a majority vote over derived data beat a single direct
measurement, and three times the vote was wrong. Names are derived data.
Hardware registers, vendor opcode tables and ROM bytes are measurements.
Where they disagree, the measurement wins — and if a measurement is
available at all, the vote should not have been used.

---

### The interpolator table format, finally traced
This is the useful outcome of the whole `iscv_duty` argument, and it unblocks
reading every table in these ROMs.

`table_rD_clamp` and `interp_table_pair` between them define the layout, and
neither had been read carefully before:

    table_rD_clamp:  sub d, y+00h   -> a 16-bit read: bytes [0..1] are map_min
                     cmp a, y+02h   -> byte [2] is map_max (the index clamp)
                     inc y          -> Y now base+1
    interp_table_pair: add a, #02h
                     add y, a       -> Y = base + 3 + index

So the format is:

    [0..1]  map_min, 16-bit, subtracted from the scaled index
    [2]     map_max, the index clamp = number of intervals
    [3..]   map_max + 1 data values, evenly spaced

The `fixed4/8/16/32/…` in the entry-point names is the index pre-shift, which
sets the rpm-per-step: entering at `fixed32` shifts right 5, so one index step
is 1600 rpm and `fixed16` gives 800.

**It validates itself two ways.** `table_C3EE` decodes to breakpoints at 800,
2400 and 4000 rpm — reproducing, from the bytes alone, a hand annotation a
previous session had written on 9661's copy of the same table. And
`table_C3BA` decodes to `33 64 7B 7B 83 83 83` across 400–5200 rpm, a proper
rising ignition curve.

Note what this means for the previous two entries: the "constant 0x80" claim
was right, and the "self-refutation" that withdrew it was itself wrong,
because that test used a *third*, also-incorrect guess at the format. Reading
the routine settles it; guessing at layouts and testing the guesses against
each other does not.

**Which leaves a real conflict, and it should stay open.** Statically the
table is flat: `80 80 80` at all three breakpoints, so the byte should be a
constant `0x80`, and neither bit 3 nor bit 4 should ever be set — yet
diagnostic code 54 is observed on the car. Both stock `D151804-0471` and the
`Jon_ST205_ECU` build have identical bytes there, so it is not the tune.

One thing that narrows it: **the NV diagnostic bytes are OR-only.** The commit
is `and b, #97h` / `or b, nv_diag_errors_2` / `write_rB_nv_ram` — it sets bits
and never clears them, so a code latches until diagnostic memory is cleared,
and only has to happen once. Candidates, none tested:

- a different CPU2 part number in that car;
- a transient on the inter-CPU DMA link. CPU1 does no frame-integrity check on
  the received block, so a short or misaligned frame would put some other
  variable's value at `0x23C`. Worth noting the SAMC21 sniffer in
  `hw/.../sdl.c` *does* check (`if (RxSize == 38)`) precisely because a
  partial capture misaligns every field after it;
- a setter not yet found.

The cheapest discriminator is knowing which car and part number the code was
seen on, and whether it was live or stored.

---

### Withdrawing "constant 0x80": the table parse was self-refuting

> **⚠** The withdrawal was itself mistaken — see "The interpolator table
> format, finally traced" above. The parse used here to refute the earlier
> entry was a third wrong guess at the layout. Reading `table_rD_clamp` and
> `interp_table_pair` settles the format, and the table really is flat. The
> conflict with the observed code 54 is real and remains open.
Jon reports that diagnostic code 54 does occur on the car — observed, not
inferred. That contradicts the previous entry, and the previous entry is the
thing that is wrong.

**The error.** I read the interpolator tables as: leading byte = offset to the
last entry, then (key, value) pairs. Applied to `table_C3EE` that gives one
entry and a constant `0x80`. But applied to `table_C3BA` — the RPM-indexed
ignition-timing fallback table two entries earlier in the same block — it
gives a constant `0x80` as well, and that table's data is `33 64 7B 7B 83 83
83`, plainly a rising curve. A parse that turns an ignition curve into a
constant is wrong. So nothing can be read off these tables until
`table_pair_interpolate`'s header handling is traced properly, and "the byte
is a constant" does not follow.

Everything downstream of that claim goes with it: the byte is not known to be
constant, so the tests against it do not have fixed outcomes, and diagnostic
54 is not blocked. The observation was right and the analysis was wrong.

**What survives, and is worth keeping separate from what did not:**

- `cmpb` is a bit test, opcode 0xCE — that stands, and is now supported
  independently of the documentation. Every `cmpb` immediate in 9651 is a
  single bit (`01 02 04 08 10 20 40 80`) or a contiguous mask (`0F 30 E0
  F8`), never an arbitrary threshold, which is the usage signature of a bit
  test and not of a compare. The opcode-table correction stands too.
- So `update_diag_obd` tests bits 3 and 4 of this byte, and bit 3 feeding
  diagnostic 54 on the ST205 is consistent with the car's behaviour.
- The byte therefore *varies* in service. Which makes "an RPM-derived duty or
  level, range-checked by CPU1" a perfectly reasonable reading — i.e. the
  original `iscv_duty` name may well have been right, and the case against it
  was much weaker than the previous entry claimed.

The placeholder names are being kept, since neither reading is confirmed and
`unk_` is what CLAUDE.md asks for in that state, but the annotations in all
four ROMs have been rewritten to say what is actually known and to stop
asserting the constant.

**Also checked while chasing this**, and worth recording so nobody repeats it:
`Jon_ST205_ECU`'s own `D151804-0471` build has the same table bytes as stock
(`00 80 02 80 80 80` at `table_C3EE`), so the difference is not in the tune;
and bit 7 of `var_error_flags2` is written in exactly one place in 0461, with
`nv_diag_errors_2` having exactly one writer, so the commit path really is the
only route to code 54. Those parts of the earlier analysis held up.

**Method note.** Three wrong conclusions this session, all the same shape: a
structure read correctly, then a meaning assigned to it without testing the
assignment against something already known. The fix each time was cheap and
available — convert the threshold to engineering units, check the opcode
against the vendor table, run the table parse against a table whose shape you
already know. The last of those took one line and would have caught this
immediately.

---

### `iscv_duty` was never a duty: it is a constant 0x80

> **⚠** Withdrawn — see "Withdrawing \"constant 0x80\": the table parse was
> self-refuting" above. The byte is not known to be constant; the table
> parse this rests on also turns an RPM-indexed ignition curve into a
> constant, so it is wrong. Diagnostic 54 does occur on the car. The
> `cmpb` bit-test finding and the rename are unaffected.
Following the naming doubt from the previous entry to its end. The byte is a
fixed calibration constant, and the name was a guess that had already misled
two write-ups.

**The evidence.** CPU2 writes it exactly once, from an RPM-indexed lookup:

    ld  y, #table_C3EE          (0471; table_C376_rpm on 9661)
    ld  d, var_rpm_x_5p12
    jsr table_rD_fixed32_interpolate
    st  a, dmatx_...

`table_rD_fixed32_interpolate` is a chained fall-through entry — `shr d` then
into the fixed16 entry, and so on — so the "32" scales the *index*, not the
result. And the table's data bytes are all `80h`, so it interpolates to `0x80`
at every engine speed. Read straight out of the ROM images rather than the
disassembly, both tables are byte-identical:

    9661 @ 0xC376:  00 80 02 80 80 80
    0471 @ 0xC3EE:  00 80 02 80 80 80

**Consequences.** Every test against this byte has a fixed outcome. The one
that matters here: `update_diag_obd`'s `cmpb a, #08h` and `cmpb a, #10h` are
bit tests of bits 3 and 4 (see the previous entry on `cmpb`), and `0x80` has
neither set — so `var_error_flags2` bits 7 and 2 are *always cleared* there,
and **diagnostic code 54 on the ST205 cannot be raised by that path**. The
byte is read at eight sites on CPU1, and all eight see a constant.

**Renamed, in all four ROMs**, back to the repo's placeholder convention,
since CLAUDE.md's rule is that a rename should reflect confirmed
understanding rather than a guess and we do not have one:

    D151803-9651  dmarx_iscv_duty -> dmarx_unk_242_168
    D151803-9661  dmatx_iscv_duty -> dmatx_unk_168
    D151804-0461  dmarx_iscv_duty -> dmarx_unk_23C_16B
    D151804-0471  dmatx_iscv_duty -> dmatx_unk_16B

The CPU1/CPU2 address pairs in those names check out against both pairs' own
offsets — 0x242 − 0xDA = 0x168, 0x23C − 0xD1 = 0x16B — which is another
independent check on the per-pair offsets. 9651's name is in fact the one it
carried before a previous session "simplified" it to `dmarx_iscv_duty`.

`0x80` is this family's neutral value, so a flat `0x80` table reads like a
feature calibrated off. That is inference and is marked as such in the
annotations.

**What this cost.** The guessed name propagated: 9661's declaration comment
built "the ISC duty CPU1 cross-checks against DOUT.3 in its relay health
monitor" on top of it — plausibly because `#08h` in the bit test was read as
"DOUT.3" — and 9651's `var_error_flags2` bit table described an "ISC
self-check mismatch" against test values of 0x08 and 0x10. Both wrong, both
corrected. A name is an assertion, and in a disassembly it is the assertion
everything downstream gets built on.

---

### `cmpb` is a bit test, and the reference had its opcode wrong
Chasing what feeds diagnostic 54 turned up a documentation bug with a real
consequence.

**The bug.** `roms/docs/toshiba-8x-technical-reference.md`'s instruction table
listed `cmpb a, #xx` as opcode **0xCD** and `cmpb a, $xx` as **0xDD** — the
same opcodes it gives for `cmp b, #xx` and `cmp b, $xx`. The vendor table
`bin/TASM8x.TAB` says `CMPB A,#*` is **0xCE** and `CMPB A,$*` is **0xDE**, and
the reference's own opcode matrix agrees (row Cx position E is `cmpb a`). Both
rows corrected, in the technical reference and in `-part1`.

The collision made `cmpb` easy to read as a comparison. It is not: `cmpb`
performs a bit-wise AND and discards the result, keeping only the flags —
6811 BITA/BITB. The reference's *description* column always said so; only the
opcode was wrong.

**The consequence.** `update_diag_obd` reads
`ld a, dmarx_iscv_duty` / `cmpb a, #08h` / `cmpb a, #10h`. Those are tests of
**bit 3** and **bit 4**, not comparisons against 8 and 16. So:

    dmarx_iscv_duty bit 3 -> var_error_flags2 bit 7
    dmarx_iscv_duty bit 4 -> var_error_flags2 bit 2

and on the ST205 CPU1 (commit mask 97h) bit 7 becomes diagnostic code 54,
chargecooler pump/level. On the MR2 (mask 1Fh) bit 7 is not committed at all.

`var_error_flags2`'s annotation in 9651 described bits 2 and 7 as an "ISC
self-check mismatch ... doesn't equal an expected test value of 0x10 / 0x08".
That reading is wrong and has been corrected in place.

**`dmarx_iscv_duty` is probably misnamed too.** On CPU2 (`D151804-0471`,
`calc_params`) the byte is written exactly once:

    ld  y, #table_C3EE
    ld  d, var_rpm_x_5p12
    jsr table_rD_fixed32_interpolate
    st  a, dmatx_iscv_duty

An RPM-indexed table lookup, sitting in a run of other RPM-indexed lookups
that produce `dmatx_ign_timing_fallback1` and `_fallback2`. Nothing about it
looks like a commanded valve duty, and CPU1 reads two individual bits out of
it. A calibration byte whose bits are flags, indexed by engine speed, would
fit what both sides do with it — but that is a guess, and the name should be
treated as unconfirmed until `table_C3EE`'s contents are read.

**Where this leaves diagnostic 54.** It is raised from bit 3 of a byte CPU2
derives from an RPM-indexed table — not from any sensor reading. So the ST205
ROMs carry a chargecooler-pump diagnostic that is, as far as CPU1 is
concerned, a function of engine speed and calibration data. The pump drive
itself is still not located.

**Method note, again.** Two mistakes this session came from the same place:
reading an instruction's meaning off a name or a table row without checking
it. `cmp #xx, $var` tests `var - #xx` and its thresholds needed converting to
engineering units; `cmpb` is not `cmp`. The technical reference is
authoritative for semantics but `bin/TASM8x.TAB` is authoritative for
encodings, and where they disagree the TAB file wins — it is the vendor's.

---

### Correcting the pump claim: those three pins never actuate
The entry below claims D151804-0471's PORTB.4/PORTB.1/DOUT.3 blocks are the
ECU-controlled chargecooler pump. That is wrong, and this is what checking the
two thresholds turned up.

**The ECT threshold is over 100 degC.** `dmarx_ect` is XOR-inverted, high =
hot, and its high byte is the "ECU" column in
`3S-GTE/temp_sensor_calibration.xlsx` — a measured ECU-value/thermometer
table. That table converts `0E4h` to 82.0 degC, matching the "~82 degC"
already in `adc_system.md`, which is a good check on both. It ends at `0EFh`
= 100 degC. The threshold is `0F7h`, off the top of the measured curve.

**The RPM threshold is 8000, above the fuel cut.** `cmp #xx, $var` tests
`var - #xx` (technical reference, "Branch Operations"), reading the HIGH byte
of the 16-bit `var_rpm_x_5p12`, so a threshold converts as high byte * 50 RPM.
Every other RPM threshold in 0471 converts sensibly — 3200, 3800, 4000, 5200,
and 7200/7400 as an obvious fuel-cut pair. `0A0h` is 8000 RPM, past all of
them.

The two tests are ANDed, so both `bcs` branches always take the "off" path.
PORTB.4 ends up clear, PORTB.1 set, DOUT.3 clear — **exactly the state 9661
writes unconditionally**. The two ROMs reach identical pin states by different
routes, and 0471's blocks never actuate.

**What survives.** The code difference is real and only 0471 has it, so these
pins remain the best structural candidate. CPU1's evidence is untouched and
still independent: 0461 uniquely carries diagnostic code 54 (chargecooler
pump/level) at `nv_diag_errors_2` bit 7, with commit mask `97h` against
9651's `1Fh`. So the ST205 ROMs do know about a chargecooler pump. What is
*not* established is that these three pins drive it. As calibrated they are
either a severe overheat/overspeed failsafe or a disabled feature.

**The pump drive is not located.** Back to open.

**Method note.** The mistake was reading control-flow structure — three
conditional blocks where the sibling has three bare writes — as evidence of
function, without converting either threshold into engineering units. The
structure was read correctly; it just does not mean what it appeared to. Both
conversions were cheap, and the calibration spreadsheet even self-checks
against a figure already in the docs. Convert the constants before naming the
behaviour.

The `unk_B9` timer question that prompted this is answered in passing: it is
incremented by the `#0B209h` call to `increment_counters` (base 0B2h, 9
counters, so 0B2h-0BAh), which is gated on `var_flags_41` bit 6, cleared in
`process_32ms`. So it ticks every 32 ms, and `3Dh` = 61 ticks = **1.95 s** —
the duration DOUT.3 would run for, if it ever ran.

---

### The chargecooler pump, found in CPU2 — and the DMA offset is per-pair
Ported 9661 -> 0471 the way 9651 -> 0461 was done, which put the CPU2 side of
the ST205 pair in reach and answered the pump question.

**`D151804-0471` now has a `Claude/` working copy.** Created from the parent
`.ASM` (CP437 -> UTF-8, no replacement characters), 170 renames applied,
**296 hand-named symbols**, assembles byte-identical to the shipped
`D151804-0471.BIN`. The CPU2 ROMs are small in code and large in data: 9661
has 2061 instructions against 0471's 2099, and 0471's file is three times
longer only because ~10k bytes are still one-`.db`-per-byte in its IDA
database. 15 exact function-signature matches, 35 fuzzy, 4556 uniquely-
matching instruction windows.

**The pump is three output pins in CPU2, and the MR2 ROM parks them.** At the
same point in the same tick, both CPU2 ROMs write PORTB.4, PORTB.1 and DOUT.3
in that order. 9661 writes them bare and unconditionally —
`clrb bit4,PORTB` / `setb bit1,PORTB` / `clrb bit3,DOUT`, no test at all.
0471 wraps each in a control block gated on the same two conditions:

    dmarx_ect       >= 0F7C0h      (coolant temperature, sent from CPU1)
    var_rpm_x_5p12  >= 0A0h

PORTB.4 is set when both hold; PORTB.1 is driven the opposite way; DOUT.3
additionally requires counter `unk_B9` < 3Dh, and that counter is zeroed
whenever the ECT/RPM conditions fail — so DOUT.3 is duration-limited in a way
the other two are not, which is what an ECU-controlled pump with a run limit
looks like.

> **⚠** Wrong, corrected by "Correcting the pump claim: those three pins
> never actuate" above. Both thresholds are unreachable — over 100 degC
> coolant AND over 8000 RPM, past the fuel cut — so these blocks never
> fire and 0471 ends up in the same pin states 9661 writes outright. The
> CPU1 diagnostic-code evidence in the next paragraph is unaffected.

That closes the loop with the CPU1 finding two entries above: 0461 uniquely
*reports* diagnostic code 54 (chargecooler pump/level) while running detection
code identical to 9651's, because the *driving* is over here in CPU2. Both
ROMs annotated; 9661's existing note reading those three writes as "unrelated
one-off pin inits" is correct for that ROM and has been given a cross-
reference rather than changed.

Still not confirmed, and marked as such in the annotation: which physical
device is on which of the three pins, and whether `>= 0F7C0h` is hot or cold
(`dmarx_ect`'s scaling direction was not checked — see `3S-GTE/convert.xlsx`).
The control structure is read from the code; the device mapping is inference
from the vehicle difference.

**A false lead worth recording.** 9661 has a function the port named
`selfcheck_io_pump`, which looked like exactly the thing. It is not: "pump"
there means pumping the I/O loop — a prior session's comment says it keeps I/O
reads and the CPU1 DMA link alive while `factory_selfcheck` sits in its idle
loop. The annotation is what stopped it becoming a wrong answer, which is an
argument for writing them.

**The CPU1<->CPU2 DMA offsets are per-pair, not per-family.** CLAUDE.md gave
`+0xDA` and `+0x13B` as though they were properties of the architecture. They
are properties of the MR2 pair. Measured across every `dmatx_X`/`dmarx_X` name
pair in each ECU:

| pair | CPU2 -> CPU1 | CPU1 -> CPU2 |
|------|--------------|--------------|
| `D151803-9651`/`-9661` | `+0xDA` | `+0x13B` |
| `D151804-0461`/`-0471` | **`+0xD1`** | **`+0x133`** |

Nine and eight bytes of difference — far enough to land inside a neighbouring
variable and return something plausible. CLAUDE.md now carries both rows and
the derivation (take the *modal* difference; a few pairs disagree by one or
two because a 16-bit variable's name sits on a different byte).

**The six names held back since the first pass are now resolved**, and they
cross-validate the offset. Each embeds a CPU1 and a CPU2 address; rewriting
the CPU2 half with `+0xD1` lands every one of them on a symbol the 9661 ->
0471 port had named independently, matching stems included:

    dmarx_max_retard_23B_161  -> dmarx_max_retard_235_164   (0471: dmatx_max_retard_164)
    dmarx_ign_timing_unk_166  -> dmarx_ign_timing_unk_169   (0471: dmatx_ign_timing_unk_169)
    dmarx_status1_169         -> dmarx_status1_16C          (0471: dmatx_status1_16C)
    dmarx_status2_16B         -> dmarx_status2_16E          (0471: dmatx_status2_16E)
    dmarx_unk_241_167         -> dmarx_unk_23B_16A          (0471: unk_16A, not yet named)
    scale_by_dmarx_167        -> scale_by_dmarx_16A

Two derivations from different evidence agreeing on four of six is the
strongest confirmation available without hardware. 0461 is now at **728
hand-named symbols**, still byte-identical to its shipped ROM.

**Typo fixed.** 9651's `damrx_unk_244` is now `dmarx_unk_244` in all four
files that carried it (`Claude/`, the parent `.ASM`, `_32K.ASM`, and the
`toyotune/` DIAG16 source), patched at byte level so the CP437 content could
not be disturbed — `damrx`/`dmarx` are the same length and pure ASCII, so only
6, 4, 4 and 4 bytes changed respectively. All four verified to assemble to
identical binaries afterwards, DIAG16 included. A fifth, stale copy in
`roms/d8x_assembler/` was left alone: it is a scratch/profiling snapshot that
predates the renaming work, not a maintained source.

---

### Chargecooler pump: the trail ends at CPU1's boundary
Traced what feeds 0461's diagnostic code 54, the "chargecooler pump/level"
entry found in the previous session. The answer is that CPU1 does not control
the pump at all — it only reports a fault about it — and the difference
between the two ROMs is purely in reporting.

**The path.** The generic commit routine folds the runtime error flags into
the stored diagnostic bytes: `B` holds `var_error_flags2`, is masked, then
OR'd into `nv_diag_errors_2`. The masks differ, and that single byte is the
whole story:

| ROM  | mask  | bits committed | consequence |
|------|-------|----------------|-------------|
| 9651 | `1Fh` | 0,1,2,3,4      | bit 3 -> code **47**, secondary throttle |
| 0461 | `97h` | 0,1,2,4,**7**  | bit 7 -> code **54**, chargecooler pump/level |

Each mask agrees exactly with its own ROM's diagnostic-code table, derived
independently — 9651 reports 47 and not 54, 0461 reports 54 and not 47.

**But the detection code is identical in both.** The condition behind bit 7 is
`update_diag_obd`'s ISC self-check: read the ISC duty CPU2 reports, compare
against `08h`, set bit 7 on mismatch and clear it on match (bit 2 is the same
check against `10h`). 9651's own annotation of `var_error_flags2` already says
so — "4C.2 ... ISC self-check mismatch ... Companion to bit7 (same check,
other test value)". 0461 runs the same instructions on the same variable.

So the two ROMs detect the same condition and disagree only about whether to
surface it as a fault code. Since CPU1's code is identical, **the chargecooler
pump control cannot be in CPU1** — it has to be on the CPU2 side, in
**D151804-0471**, with CPU1 doing nothing but reporting. That also fits the
output-pin evidence from the previous session: no CPU1 output bit differs
between the ROMs.

Two consequences worth keeping in view. First, `D151804-0471` has no `Claude/`
working copy yet; porting 9661 -> 0471 the way 9651 -> 0461 was done is the
obvious next move, and would also resolve the `dmarx_*_16x` CPU2 addresses
that have been flagged since the first pass. Second, whether diagnostic 54 on
this ECU *really* means the chargecooler pump, or whether the ISC self-check
bit is simply reused for it, is not settled by anything in CPU1 — the label
comes from the hand-written comment block, and the code underneath it is an
ISC duty comparison.

**`unk_23C` is `dmarx_iscv_duty`**, which is how the trail was picked up. The
function-level matcher had missed it: in 0461 this code sits inside a chunk
IDA folded into `divide_d_by_x`, so there is no function pair to walk.

### Windowed matching, to reach the code the function matcher cannot
That miss prompted a second matcher. Flatten both ROMs' code segments into a
linear instruction stream, normalise as before (symbols -> placeholder,
immediates kept), and index every window of 10, 8 and 6 instructions. Where a
window is **unique in both files and identical**, the symbols at corresponding
positions are the same symbol. It needs no function boundaries, so it reaches
chunked code the signature matcher cannot.

18142 uniquely-matching windows yielded 257 candidate mappings; 228 survived
the safety rules and were applied. 0461 is now at **722 hand-named symbols**,
from 397 at the start of the restart. Still byte-identical to the shipped ROM,
"Total real edit regions: 0".

**Cross-check.** For each applied rename, the number of operand references to
the 9651 name and to the new 0461 name should agree if the mapping is right.
**221 of 228 matched exactly, and all 228 were within 2** — the small
differences being places the ROMs genuinely diverge (`dmarx_iscv_duty` itself
is 7 references in 9651 against 9 in 0461, which is the extra reporting).

**Windowed evidence is weaker, so the rules were tightened.** Only a fragment
that is the symbol's *own* address is rewritten; anything else is refused
rather than guessed, because at this strength there is no way to tell a
referenced CPU1 variable from the CPU2 half of a `dmarx_*_NNN` pair. 11
renames were held back on that rule alone.

**Three traps, all found by the assembler or the guards rather than by eye:**

- **A label reference can be an expression.** 9651 writes one operand as
  `#(table_knock_retard_step-1)`, and the operand tokeniser treated the whole
  parenthesised expression as a single symbol — which then got "renamed" onto
  a 0461 label, producing the definition `(table_knock_retard_step-1):` and an
  assembly failure. Any rename target must be validated as an identifier
  before it is written. (0461's `unk_C375` is nevertheless the address one
  below 9651's `table_knock_retard_step`, so the label itself is worth
  chasing.)
- **An identity address mapping must not short-circuit a symbol's own
  address.** `var_cnt_CE` (9651, 0xCE) belongs at 0xC8 in 0461, but an
  unrelated identity entry for 0xCE in the address map left the name
  untouched, and the collision with the real `var_cnt_CE` was the only thing
  that surfaced it. Own-address rewriting has to take precedence over every
  other rule.
- **Not every uppercase hex run is an address.** `igf_count_rpm_lt_3000` was
  rewritten to `igf_count_rpm_lt_F6B3` before a plausibility check (RAM
  `0x000`-`0x3FF` or ROM `0xC000`-`0xFFFF`) was added. `3000` is an RPM
  threshold.

Also noted in passing: 9651 has a typo, `damrx_unk_244` for `dmarx_`. It was
left unported rather than copied into 0461; worth fixing in both.

---

### Sibling-ROM port, second pass: D151803-9651 -> D151804-0461
Redone from scratch now that 9651 is in much better shape — all 158 of its
functions are hand-named, against 101 at the first pass. Same method as
before (normalise each function to its instruction sequence with symbol
operands replaced by a placeholder, pair functions across ROMs by that
signature, then walk matched pairs in lockstep to derive symbol renames), but
the first pass's rough edges are now handled properly.

**Result.** 84 exact signature matches out of 0461's 149 functions. Applied
**98 new names and 43 updates** (2063 substitutions); 179 symbols were already
correct and left alone; 5 flagged. 0461 goes from 397 to **495 hand-named
symbols**. Verified: assembles byte-identical to the shipped
`D151804-0461.BIN`, `verify_assembly_match.py` reports "Total real edit
regions: 0".

**Names that embed an address must be adapted, and only where justified.**
Roughly a third of 9651's names carry a hex address (`inc_cnt_187`,
`table_ect_C185`, `var_ect_unk_194`). Porting them verbatim embeds 9651
addresses in 0461 names. An address map built from the confirmed pairs (275
entries, 160 of them shifted) rewrites these, but a fragment is only rewritten
when it can be justified: it is the symbol's own address, or the address of
something the matched 9651 function actually references. Everything else is
flagged rather than guessed — which is what keeps the CPU2 halves of
`dmarx_max_retard_23B_161` and friends from being silently rewritten with a
CPU1 map. Three cheap traps found along the way: `adc` parses as hex digits;
`divide_rD_32`'s `32` is a scale factor, not an address; and `clamp_rD_FF`'s
`FF` is a constant.

**Distinguish a genuine update from a reversal of a correct adaptation.**
Re-running against a moved-on source produces a list of "corrections" that
mixes two opposite things: real progress (`var_unk_knk_12D` ->
`var_pim_est_fast`) and attempts to push 9651's addresses back over 0461's
correctly-adapted ones (`var_ect_unk_142` -> `var_ect_unk_148`). The test is
to adapt the source name *first* and only then compare: if the adapted name
equals what 0461 already has, it is already right. That is what separated 43
real updates from 179 already-correct symbols.

**The chargecooler pump, found — via the diagnostic tables.** Both ROMs hold a
20-entry table of `(error variable, bit mask, diagnostic code)` triples. Aligned
by code, they are identical except at five entries. 9651 alone has code **47,
secondary throttle position** (`nv_diag_errors_2` bit 3). 0461 alone has codes
**51, 52, 53 and 54** — and **54 is chargecooler pump/level**, at
`nv_diag_errors_2` bit 7, exactly the "82.7" the comment block claims. So the
feature *is* in the ROM, and the first pass's conclusion was wrong because it
compared the hand-written comment block (identical in both, hence uninformative)
instead of the table beneath it.

The bit is set through the generic table-driven diagnostic store, not by a
direct write — `nv_diag_errors_2` is referenced only twice in 0461 outside the
table — so the next step is to find what feeds code 54's condition, indexed
through that path, rather than grepping for a bit-7 write.

> **⚠** "Found" is too strong, refined by "Chargecooler pump: the trail ends at
> CPU1's boundary" above. The diagnostic-table difference is real and stands,
> but the bit it maps is fed by the **ISC self-check**, and the detection code
> is identical in both ROMs — so no pump *control* exists in this ROM to find.

Worth noting what the pump is *not*: there is no distinct output pin for it.
Bit operations on `DOUT`/`LDOUT`/`PORTA`-`PORTD`/`DOM`/`TAIT` are identical
across the two ROMs apart from a single `bit1, PORTB` site, so the drive shares
an existing output rather than adding one.

**Secondary throttle, third independent confirmation.** The diagnostic table
now agrees with the two earlier lines of evidence (9651's `adc_handler_trac_tps`
processes ADC slot 8 while 0461 stubs it; 0461 lacks diagnostic code 47
entirely). Traction control is a separate ECU; this ECU only monitors the
secondary throttle position, and only on 9651.

**Still flagged, unchanged from the first pass.** The `dmarx_*` names embedding
both a CPU1 and a CPU2 address (`dmarx_max_retard_23B_161`, `dmarx_unk_241_167`,
`scale_by_dmarx_167`, `dmarx_ign_timing_unk_166`) need 0461's CPU2 sibling,
**D151804-0471**, to resolve — and the `CPU1 = CPU2 + 0xDA` offset should be
re-confirmed for that pair rather than assumed from 9651/9661. Also
`var_flags_4E_copy_D0`, whose `D0` is ambiguous.

---

### Sibling-ROM port: D151803-9651 (CPU1) -> D151804-0461
Scoping pass to see whether the 9651 RE work transfers to D151804-0461 — same
3S-GTE, different car; 9651 is air-to-air intercooled, 0461 has a water
chargecooler with an ECU-controlled pump. It transfers well. Method and
results below; a `Claude/D151804-0461.asm` working copy now exists with the
first batch applied.

**Method.** Names cannot be ported by address — the two RAM maps genuinely
differ. Comparing the 125 hand-named symbols the two files already share
gives a piecewise shift: delta 0 below ~0x0B3, -4 across ~0x0B4-0x0CC, -6
across ~0x0CE-0x14C, -8 across ~0x14F-0x194, back to -6 by 0x1DE-0x222, and
0/-2 at 0x300+. So 0461 allocates less RAM in the mid-range and gains some
back above 0x222.

Instead, match on *behaviour*: normalise each function to its instruction
sequence with every symbol operand replaced by a placeholder (numeric
immediates kept), then pair functions across the two ROMs by that signature.
85 of 0461's 149 functions are an exact signature match to a 9651 function —
i.e. logically identical code — plus 60 more at >=0.75 similarity. Walking
each exactly-matched pair in lockstep then yields variable renames: where
9651 uses a hand-name and 0461 an auto-name at the same instruction position,
that is a confirmed rename.

The derived deltas reproduce the anchor-based shift map exactly, which is a
useful self-check — the two derivations are independent.

**Worked confirmations.**
- `sub_D32F` (0461) = `drive_dout1_iscv` (9651): identical xref offsets into
  the same hardware registers (+A into TIMER, +C into CPR1).
- `sub_CAC1` (0461) = `calc_ect_unk_148` (9651): identical bodies; 9651
  stores to `var_ect_unk_148` (0x148), 0461 to `unk_142` (0x142) — a -6
  delta, matching the predicted map for that region.

**Applied** to `Claude/D151804-0461.asm` (created from the parent `.ASM`,
converted CP437 -> UTF-8 as with the 9651/9661 copies): 96 renames, 649
substitutions. Names embedding their own address were adapted to the 0461
address rather than copied verbatim (`var_ect_unk_148` -> `var_ect_unk_142`,
`table_ign_blend_weight` -> `table_C12C`, and so on). Verified: assembles byte-identical
to the shipped `D151804-0461.BIN`, and `verify_assembly_match.py` reports
"Total real edit regions: 0".

> **⚠** Two of the names applied here were superseded by later 9651 work and
> were wrong in 0461 until the second pass fixed them: `knock_unk_E712` and
> `some_knock_averaging_calc` are `update_pim_est_fast`/`update_pim_est_slow`
> — manifold-pressure estimation, not knock. Porting a name freezes a
> snapshot of the source ROM's understanding; when the source moves on, the
> copy is silently stale.

**A trap worth remembering.** The first attempt failed to converge because a
fuzzy match renamed `sub_FBB7` to `adc_handler_pim`, a name 0461 already
uses — a duplicate label. Any bulk rename needs a guard against target names
that already exist in the destination file, not just against duplicates
within the rename set itself.

**Secondary throttle is 9651-only, and the ADC table proves it.** Both ROMs
have a 14-slot `table_adc_handler` in the same order with identical
`table_adc_channel` bytes, so slots correspond one-to-one. Slot 8 is
`adc_handler_trac_tps` in 9651 — it range-checks the reading, drives bit 2 of
`unk_1DC`, writes `var_trac_tps_unk_152`, and sets diagnostic flags. In 0461
the same slot is a two-instruction stub: store the raw reading to
`var_adc_unk_14C`, `jmp adc_complete`. Same physical channel, sampled and
discarded. Consistent with traction control living in a separate ECU on the
9651 car, with this ECU only monitoring the secondary throttle position.

**The chargecooler pump is not yet located.** It is not on that ADC slot
(0461 does nothing with it), and it is not one of the 0461-only functions —
`sub_DC4A` (147 insns) and `sub_DCAC` (24 insns) both turn out to be knock
scaling / error-flag code, not pump drive. Note also that the "82.7 -
Chargecooler pump/level" comment appears identically in *both* files: it is
transcribed from the generic Toyota diagnostic-code list, not evidence the
feature exists in 9651. Next place to look is inline in the main loop
(`sub_C57A`) and at the DOUT/LDOUT bit writes that differ between the ROMs.

> **⚠** The conclusion in this paragraph is wrong on both counts, corrected by
> "Sibling-ROM port, second pass" above. The chargecooler pump *is* locatable
> and the diagnostic-code comment *was* evidence: 0461's diagnostic mapping
> table carries code **54 (chargecooler pump/level) at `nv_diag_errors_2` bit
> 7**, and 9651's table does not. The tables were never compared in this
> session — only the hand-written comment block above them, which is indeed
> identical in both files and is what misled the reasoning here.

**Left for a decision.** 10 renames were held back rather than guessed: the
`dmarx_*` / `var_flags_4E_copy_*` names that embed *both* a CPU1 and a CPU2
address (e.g. `dmarx_max_retard_23B_161`). Resolving the CPU2 half needs
0461's sibling CPU2 ROM, and the CPU1_addr = CPU2_addr + 0xDA offset should
be re-confirmed for that pair rather than assumed from the 9651/9661 pair.

> **⚠ That offset is direction-specific.** 0xDA is the CPU2→CPU1 direction
> only; CPU1→CPU2 is `CPU1 = CPU2 + 0x13B`. See the annotation under
> "CPU1<->CPU2 DMA cross-reference" below.
Two naming conflicts also need reconciling: 0461's
`check_batch_inj_limiters` / `check_inj_limiters` are exact signature matches
for 9651's `check_limiters_active` / `check_limiters_active_2`.

---

### CPU2 (D151803-9661): unk_ variable rename pass
Went through every remaining `unk_`/`dmarx_unk_`/`dmatx_unk_` variable in
CPU2, renaming where a confirmed role exists and adding a reference note
(pointing at the confirming code, or a cross-referenced-but-equally-
unresolved CPU1 counterpart) where it doesn't:

- `unk_44`/`unk_47`/`unk_48` -> `var_flags_44`/`var_flags_47`/`var_flags_48`
  (all fully bit-documented this session - see their declarations).
- `unk_51` -> `var_rpm_deviation_51` (confirmed physical meaning:
  `|unk_EC - var_rpm_x_5p12|`, read only by external debug tooling).
- `unk_55`/`unk_56` -> `var_dma_sync_timeout_55`/`var_dma_rearm_cnt_56`
  (serial_dma_start's timeout/retry counters).
- `unk_5A` -> `var_map_temp2_5A` (an unread scratch temp alongside
  var_map_temp/var_map_temp_x in the bilinear-interpolation helper).
- `unk_103` -> `var_enrichment_unk_103` (matches its
  var_enrichment_unk_53/FE/100 decay-chain siblings).
- `unk_111`/`unk_112` -> `var_unk_111`/`var_knock_unk_112` (still
  unconfirmed purpose, but knock_unk_112 mirrors its DMA sibling
  dmatx_knock_unk_160's naming).
- `unk_11E` -> `var_tvsv_scale_base_11E` (TVSV's RPM-table base value).
- `unk_126` -> `var_asr0n_shadow_126` (confirmed role: RAM shadow of the
  real ASR0N register - see serial_dma_start's header for the unconfirmed
  bit 6/7 semantics that remain).
- `unk_E8`/`unk_EA`/`unk_EC` -> `var_rpm_smooth_e8`/`_ea`/`_ec` (three
  distinctly-smoothed RPM trackers; their exact functional differences
  remain unconfirmed, per the existing header notes).
- `dmarx_unk_DB` -> `dmarx_add_enrichment_DB`, `dmarx_unk_E1` ->
  `dmarx_dout0_duty_E1` (both already had confirmed roles from earlier
  work).
- `dmatx_unk_158/159/15A/15D` -> `dmatx_enrichment_unk_158/159/15A/15D`
  (DMA-transmitted siblings of the var_enrichment_unk_53/FE/100/103 chain).
- `dmatx_unk_169`/`dmatx_unk_16B` -> `dmatx_status1_169`/`dmatx_status2_16B`
  (confirmed role: packed status snapshots for CPU1, individual bits
  already documented in update_dmatx_status_flags).
- `dmatx_unk_16A` -> `dmatx_diag_mode_16A` (the always-dead diagnostic-
  mode selector documented in TVSV/update_odb_flags).
- `dmatx_unk_16C` -> `dmatx_ign_advance_hi_16C` (new cross-reference:
  = CPU1's `dmarx_ign_advance_hi`, written once to the fixed constant
  0xC0 at factory_selfcheck's entry).
- `dmatx_unk_162` -> `dmatx_lambda_trim_162` (confirmed cross-reference
  to CPU1's `dmarx_lambda_trim` from earlier this session, just not
  renamed at the time).

**Left unrenamed, with reference notes added:** `unk_4D`/`unk_7F`/
`dmarx_unk_D2` (genuinely unreferenced anywhere - padding/boundary
markers), `dmarx_unk_D3`/`D4`/`D5` (used only as opaque thresholds/
multipliers, no confirmed physical meaning), `dmarx_unk_4B` (single
reference, inside TVSV's dead diagnostic gate), `dmatx_unk_15F`/`167`
(cross-referenced to CPU1 where applicable, but the CPU1 side is equally
unresolved). Verified via verify_assembly_match.py after every rename -
0 real edit regions throughout (pure renames, no byte changes).

> **⚠ `dmarx_unk_D2` is not padding.** It is `dmarx_nv_trim_pim`, CPU1's
> barometric NV trim, and it *is* written — by the bulk `dmarx` copy loop,
> which names no symbol and so is invisible to a per-symbol search. What it
> lacks is a reader: CPU1 sends the trim and CPU2 ignores it. See "the
> reason is 'no reader', not 'untouched memory'" below.

---

### CRITICAL CORRECTION: `tbs` is a destructive test-and-set, not a pure test
This session spent significant effort concluding that `var_flags_41` (CPU2)
and `var_schedule_flag_41` (CPU1, same address 0x41) were "dead" - flag
bytes that get cleared periodically by an ISR but, per an exhaustive
search (bit instructions, 16-bit spillover, indexed X/Y writes, side
effects inside every called sub-function, every `increment_counters`
range), never get set again anywhere in either ROM. That entire
conclusion was **wrong**, traced to a wrong assumption about one
instruction.

**The bug in my own reasoning:** `toshiba-8x-technical-reference.md`
described `tbs bitX, varX` as testing a bit and setting only the Z flag -
a pure, non-destructive test, like `tbbs`/`tbbc` but without the branch
built in. Under that assumption, `tbs bitN,var; bne target` looks
functionally identical to `tbbs bitN,var,target`, just longer - so a
`tbs`-tested bit that's only ever cleared really would stay clear forever
once cleared, explaining the "no setter found" mystery as dead code.

**The user pushed back twice, correctly:** first pointing out that if
`tbs`+`bne` and `tbbs` were truly equivalent, there'd be no reason for
this ROM to use the longer two-instruction form extensively instead of
the shorter combined one - a real design/space cost with no payoff under
the "pure test" reading. Then the user located and shared a real Denso 8X
test-code slide (`Test8.asm`, "Denso 8X Test Code v8.0", "BRANCH
OPERATIONS - TBS") with actual recorded test results:
```
tbs  bit0, Status06   ; test bit status AND SET IT
beq  loc_E855         ; branch if Status06.0 was clear
clrb bit0, Status06
```
"'tbs' tests the specified bit for whether it is clr or set, and *then
sets it*." "The tbbc and tbbs operands just do the test and branch, they
leave the bit untouched." Confirmed empirically: `[0041]=01` before,
`[0041]=01` after a `tbs` that read it as still-set (no branch), then
`[0041]=00`/`[0041]=01` again showing the toggle idiom's two halves.

**Corrected understanding:** `tbs` reads the bit's prior value into Z,
then unconditionally sets the bit to 1. The common `tbs`+`beq`+`clrb`
idiom is therefore a **toggle**: branch away (net 0->1) if it was clear,
otherwise explicitly clear it back (net 1->0) if it was set. Used as a
gate (`tbs`+`bne`/`beq` with no following `clrb`), it becomes a
**self-re-arming one-shot latch**: an ISR clears the bit periodically
("unlocking" it); the *first* subsequent `tbs` test both detects the
unlock (via Z) and immediately re-locks it (via the set side effect), so
further tests before the next periodic clear correctly see it as
already-handled and skip. This is exactly what the ROM's own pre-existing
comments already said ("Cleared every 16ms to trigger 16ms process",
"Unlock 64ms-gated injection schedule") - they were right all along; my
"SUSPECT DEAD" conclusion was the error, introduced by trusting a
technical-reference description that was itself never verified against
real hardware/test documentation.

**Fixed:** `toshiba-8x-technical-reference.md` and its `-part1.md`
duplicate (corrected `tbs` section, with the toggle/self-re-arming idiom
explained); `var_flags_41`'s and `var_schedule_flag_41`'s declaration
comments (both fully rewritten - the periodic gates they describe are
real, working mechanisms); `update_ign_timing_blend`'s header (CPU1); `calc_ignition_
timing`'s periodic-counters comment (CPU2); `var_flags_40.1`'s note
(CPU2); `unk_47.7`/`check_starter_running`'s one-shot-latch description
and `serial_dma_start`'s correction note (CPU2 - the original pre-
session `check_starter_running` header comment turns out to have been
correct the whole time); `var_flags_46.0`'s TVSV note (re-verified: still
inert, but because ALL its touch points - including its one `tbs` - sit
inside an already-dead diagnostic gate, not because of a missing setter).
Cross-checked every remaining plain `tbs` site in both files against this
corrected model before moving on. Verified via verify_assembly_match.py
throughout (comments/renames only, 0 real edit regions at every step).

**Lesson for future sessions:** a "no setter found anywhere, therefore
dead" conclusion about a flag that's tested via `tbs` should be treated
with suspicion by default now - re-derive from `tbs`'s destructive
semantics before concluding a gate is vestigial.

---

### Claude/ working copies converted to UTF-8 (recovering earlier silent corruption)
Both `Claude/D151803-9651.asm` and `Claude/D151803-9661.asm` were CP437-
encoded (the old IBM PC/DOS codepage IDA exported them in), not Latin-1/
CP1252 as CLAUDE.md previously claimed. Investigating a user question about
"odd bytes" (0x18/0x19 before xref type letters - already documented in
CLAUDE.md as invisible stray control bytes) turned up that they're CP437's
control-range glyphs for `↑`/`↓` (IDA's xref-direction markers) - and, more
importantly, that a **separate, much larger corruption had already silently
happened**: every CP437 byte ≥0x80 (the decorative box-drawing "SUBROUTINE"/
section-divider banners) had been mangled into the Unicode replacement
character `�` (U+FFFD) at some point during this project's prior Read/Edit
tool round-trips, which assume UTF-8. This was already baked into git HEAD
for both files (3,822 instances in the CPU2 copy, 42,235 in the CPU1 copy) -
not something this session caused, but not previously noticed either.

**Recovered, not just patched over**: the non-`Claude/` buildable siblings
(`D151803-9661.ASM`, `D151803-9651.ASM`) were never round-tripped this way
and still had clean, original CP437 bytes, including the banner lines -
which are pure unmodified IDA boilerplate never touched by any RE rename.
Reconstruction approach: line-diff the buildable file against the Claude
copy (normalizing high-byte/corruption runs to a placeholder so corrupted
and clean versions of the same boilerplate line still match as "equal"),
then for every corrupted line in the Claude copy that diffed as unchanged
boilerplate, substitute the buildable file's clean bytes (CP437-decoded).
A handful of lines (the file's own top IDA-header banner on both files, and
one mid-function section divider on CPU1 that fell outside the diff's
alignment) needed manual identification by content/context matching rather
than automatic diffing. Verified byte-for-byte: every line's ASCII-only
content matched between before/after (proving no real text was lost or
altered, only the encoding representation changed), and both files still
assemble to the identical binary as their buildable counterparts via
`verify_assembly_match.py` (0 real edit regions).

Scope: only the two actively-edited `Claude/` working copies were converted.
The rest of the repo's ~40 other `.ASM`/`.asm` files are still raw CP437 and
still carry both risks (silent corruption on any UTF-8-assuming tool
round-trip, and invisible-byte edit-tool mismatches) - not addressed this
session, left for a future decision on scope. See CLAUDE.md's updated
encoding note.

### CPU2 (D151803-9661): serial_dma_start/int_vector_0's ASR2/ASR3/TIMER3 protocol decoded
Largely closes the "serial_dma_start/int_vector_0's exact protocol/timing"
pending item - the software-side register format is now understood, even
though the electrical-level details (pins/baud rate/clock master) remain
genuinely unknown without hardware probing (see
toshiba-8x-technical-reference.md's "Known Unknowns").

- **ASR2/ASR3 register format, confirmed by arithmetic against
  `main_loop`'s own initial DMA arm** (which uses named symbols instead
  of these two functions' hard-coded constants, letting the constants be
  decoded): both are 16-bit registers written as `mode_nibble | address`.
  ASR2 (RX) = `0x9000 | var_serbus_rx` (`0x9127` on this ROM) - the raw
  incoming-frame scratch buffer `copy_serbus_rx` unpacks. ASR3 (TX) =
  `0x8000 | 0x14D` - `0x14D` is `dmatx_ve_corr_map`, the first named
  `dmatx_*` variable, meaning TX has no separate packing buffer: the
  engine streams CPU2's live `dmatx_*` variables directly.
- **`int_vector_0` confirmed = IV0** (its `IRQLL` bit-2 clear matches
  toshiba-8x-technical-reference.md's own "IV0 - Enable: set IMASKL bit
  2") - a periodic ~353Hz tick (per that doc's separate timing
  measurement), not something triggered by serial activity. So this
  whole subsystem is a fixed-rate software poll/re-arm loop, not an
  edge-triggered ISR.
- **TIMER3** is written with full 8-bit values here, which doesn't fit
  the technical reference's base-variant "Timer LSB bits [2:0]"
  description - flagged there as a probable enhanced-variant difference,
  exact bits not decoded.
- unk_55/unk_56 given confident (not fully confirmed) readings as
  timeout-retry counters; **correction**: the previous header's claim
  that this subsystem relates to unk_47.7 was wrong - unk_47.7 is never
  written anywhere in this file (by any instruction), only cleared by
  check_starter_running, which is itself an open question but unrelated
  to serial_dma_start.
- **Still open**: unk_126's bit 6/7 semantics (shadowed into the real
  ASR0N register - whether ASR0 is itself partly repurposed on this
  variant isn't established), and all electrical-level protocol details.

toshiba-8x-technical-reference.md's Appendix updated with the ASR2/ASR3/
TIMER3 findings. Verified via verify_assembly_match.py - 0 real edit
regions.

### CPU2 (D151803-9661): dmarx_unk_D6 resolved - it's CPU1's var_lambda_state
Closes the "dmarx_unk_D6's physical meaning" pending item. Discovered a
second CPU1<->CPU2 DMA offset formula in the process: for the CPU1-tx/
CPU2-rx direction (CPU1 sends, CPU2 receives - the opposite direction from
the already-documented `CPU1_addr = CPU2_addr + 0xDA`), **CPU1_addr =
CPU2_addr + 0x13B**, confirmed via four independent already-named pairs
(dmarx/dmatx tps/ect/pim/battery, all exactly 0x13B apart).

- **`dmarx_unk_D6` -> `dmarx_lambda_state`**: = CPU1's `var_lambda_state`
  (`0x211 - 0xD6 = 0x13B`, and independently confirmed by `copy_dma_tx`'s
  `st a, dmatx_unk_211` sourced directly from `ld a, var_lambda_state` -
  no intermediate computation). On CPU1, `var_lambda_state` is a
  fuel-cut/overrun-recovery timer (0x80/negative = idle, 0x66 = a decel
  fuel-cut recovery window just started, counts up by 2/call via
  `decay_lambda_state` until it overflows back to negative) - CPU2's two consumers
  (`loc_C9BC`'s `unk_E8` filter, and the fuel VE section's `dmatx_unk_162`
  clamp) both key off its sign to detect "CPU1 is currently in that
  recovery window."
- **`dmatx_unk_162`**: confirmed = CPU1's `dmarx_lambda_trim` (`0xDA`
  offset formula, exact match) - consumed by `calc_4ms_corrections`'
  lambda/AFR trim path (not itself deep-dived, CPU1 work). Matches the
  existing "likely deceleration/overrun-related" guess in the fuel VE
  section header.

CPU1's `var_lambda_state`/`decay_lambda_state`/`calc_4ms_corrections` weren't
deep-dived beyond what was needed to resolve these two DMA cross-
references - not added as new CPU1 pending work since `var_lambda_state`
already has inline comments from an earlier session (see
`divide_d_by_x+B3Cr` area, ~CA-CB in the CPU1 ASM).

Verified via `verify_assembly_match.py` - 0 real edit regions.

### CPU2 (D151803-9661): calc_params's ignition-timing/ISCV DMA group cross-referenced
Follow-up to calc_ignition_timing's write-up: calc_params's own header
flagged its 5-byte "ignition timing fallback/table values" group as "not
examined, out of scope" - checking CPU1's corresponding DMA addresses
(the `0xDA` offset formula) turned up that all five already have resolved
names on CPU1's side, so no new RE work was actually needed, just
adopting them:

- `dmatx_ign_timing_unk_165` -> **`dmatx_ign_timing_fallback2`** (= CPU1's
  `dmarx_ign_timing_fallback2`)
- `dmatx_unk_168` -> **`dmatx_iscv_duty`** (= CPU1's `dmarx_iscv_duty`,
  itself originally `dmarx_unk_242_168` - the "168" was CPU2's own address,
  already embedded in CPU1's pre-simplification name)
- `dmatx_ign_timing_fallback1`, `dmatx_ign_timing_unk_166`, `dmatx_unk_167`
  were already named; confirmed exact-address matches to CPU1's
  `dmarx_ign_timing_fallback1`/`dmarx_ign_timing_unk_166`/
  `dmarx_unk_241_167`.

All five are consumed by CPU1's `update_ign_timing_blend` (an ignition timing blend) -
traced far enough to confirm the fallback role (fallback1/fallback2
substitute for the primary values when `var_diag_errors_5.0` is set) but
`update_ign_timing_blend` itself was unexamined at the time - added to CPU1 pending work
below rather than tackled here. Full detail in fuel_calculation_system.md's
DMA cross-reference section. Verified via verify_assembly_match.py - 0 real
edit regions (renames/comments only). **Update (see "update_ign_timing_blend partially
traced" below):** this isn't knock-sensor-fault gating - `var_diag_errors_5.0`
is a repo-wide reused negate/abs() remember-bit, and `update_ign_timing_blend` uses it
purely as its own local state, unrelated to actual knock sensor faults.

### CPU2 (D151803-9661): calc_ignition_timing documented
Prose-documentation pass, closing the one still-undocumented link in the
main-loop chain (main_continue_2 -> calc_params -> calc_ignition_timing ->
TVSV -> warning-debounce - calc_params, TVSV and the warning-debounce phase
were already done).

- **`calc_ignition_timing`**: base ignition timing (`map_ignition_C12C`,
  indexed by RPM and `var_pim2_peak`) minus a `table_ignition_retard` entry
  selected by `var_input_bits.7`/PORTC.7, clamped to 0, -> `dmatx_ign_timing`.
  Also computes `var_flags_45`'s two hysteresis bits (high-RPM latch,
  cold/off-boost latch), `word_16D` (an RPM-retard table entry gated on
  both), and `var_max_retard_unk`/`dmatx_max_retard_161` - the per-condition
  knock-retard ceiling sent to CPU1 (= `dmarx_max_retard_23B_161`, already
  cross-referenced in fuel_calculation_system.md). The rest of the function
  is periodic housekeeping that happens to share this tick (counter
  increments/decay calls, three debounced PORTB output-bit drives whose
  physical purpose isn't confirmed) plus items 3/4 of the fuel VE section
  (already documented above `calc_params`).
- **`drive_DOUT0`**: a small standalone function embedded in the same
  chunk - same software-PWM-comparator idiom as `drive_DOUT2_tvsv`, but
  driving DOUT.0 from a duty cycle received directly over DMA
  (`dmarx_unk_E1`) rather than computed locally.

Verified via `verify_assembly_match.py` against the buildable `.ASM` -
0 real edit regions (comment/header additions only, no byte changes).

### Tooling: Makefiles now build via the Python assembler, not Tasm32.exe
`roms/3S-GTE/makefile.lib`'s assemble step now calls `roms/d8x_assembler/asm_d8x.py`
instead of `Tasm32.exe`. `checksum.exe`/`scramble.exe` are untouched - they still run
as separate Makefile steps on the assembler's plain `.bin` output.

Before switching, every buildable ECU source in the repo was assembled with both
`asm_d8x.py` and real `Tasm32.exe` and compared byte-for-byte. One genuine
discrepancy turned up: `asm_d8x.py`'s plain `.bin` output zero-filled the gap
*between* `.org` blocks, while `Tasm32.exe -f5F` fills that gap with `0x5F` - this
only showed up on `Jon_ST205_ECU`'s sparse-layout sources (16663/32768 bytes
differed), not on any of the other, contiguous-layout ECU sources, and matters
because `checksum.exe` sums every byte of the image. Fixed by adding a `fill_byte`
parameter to `Assembler.Assemble()` (default `0x00`, so existing callers/tests are
unaffected) and a `-p`/`--fill` CLI flag; `makefile.lib` now passes `-p 5F` to match
`Tasm32.exe`'s old behavior exactly. Re-verified all 7 distinct ECU sources
byte-identical against real `Tasm32.exe` output after the fix.

`checksum.exe`/`scramble.exe` themselves fail to launch in at least one dev
environment (`STATUS_DLL_NOT_FOUND`, independent of this change - confirmed by
running them standalone with no arguments) - this is the pre-existing DLL-load
caveat CLAUDE.md already documents for the `bin/*.exe` tools, not a regression.
Full `make.exe rom` was smoke-tested through the assemble step (succeeds, produces
a correct `.lst`) but the final checksummed `.bin` could not be produced end-to-end
in that environment for this unrelated reason.

### CPU2 (D151803-9661): shared utilities documented
Sixth slice of the prose-documentation pass - a survey of the 63
functions with clean `; End of function` markers turned up a handful of
pervasively-used utilities that had no header of their own (most of the
list is generic math-library code - divide/multiply/table-interpolate -
already adequately self-explanatory from their names and existing
per-line comments).

- **`increment_counters`**: previously entirely undocumented despite
  being called dozens of times throughout the ROM via the
  `ld d, #((counter << 8) + N); jsr increment_counters` idiom. Now
  explained: saturating-increments N consecutive byte counters starting
  at the given direct-page address.
- **`check_starter_running`**: force-resets the NE pulse counters (once
  per sustained-set period, via a one-shot latch) while `var_input_bits.2`
  is held for >= 48ms.
- **`check_startup`**: clarified that the real function is just its
  3-instruction body (the shared reset-detection check) - the long
  "FUNCTION CHUNK AT..." list above it is IDA misattributing unrelated
  code (calc_params, TVSV, factory_selfcheck, etc.) as its chunks, the
  same artifact CPU1's `divide_d_by_x` has.

### CPU2 (D151803-9661): OBD/diagnostic datastream fully documented
Fifth slice of the prose-documentation pass, closing the loop with the
vehicle speed/VF write-up above: `update_odb_flags`, `next_odb_byte`,
`table_odb`, and `output_odb_bit`.

- **`update_odb_flags`**: computes two OBD status bytes (`var_obd_flags1`
  reflects enrichment-mode bits sourced from the enrichment chain and
  `dmarx_var_flags_46`/`dmarx_unk_DB`; `var_odb_flags2` reflects
  diagnostic-condition/lambda/A-C/idle/starter bits - one bit, `.3`, is
  permanently forced set and marked "Unused (Neutral switch on A/T)" in a
  pre-existing comment, a placeholder not read from real hardware). Also
  selects the VF diagnostic signal's voltage level (0V/2.5V/5V, encoded as
  `var_vf` = 0/8/16) from lambda/O2-sensor/diagnostic-condition state, and
  is confirmed as the sole write site for `dmatx_unk_16A` (already known
  to always be 0, from earlier sessions' dead-code finding).
- **`next_odb_byte`/`table_odb`**: `next_odb_byte` walks an 11-entry table
  of ECU values (NE period, injector/ignition/ISCV OBD snapshots, RPM,
  MAP, ECT, TPS, speed, O2 reading, a fixed zero, and the two status
  bytes above) every 4ms, loading each into a shift register.
- **`output_odb_bit`**: shifts that register out one bit at a time onto
  PORTA.4, called from `int_vector_c_timer`. Confirmed **mutually
  exclusive** with `generate_vf_PORTA_4` (documented previously) on the
  same `var_input_bits.1` gate - PORTA.4 is a shared pin, outputting
  either the VF voltage/PWM signal or the OBD serial bitstream depending
  on whether a scan tool has activated the datastream. Updated
  `generate_vf_PORTA_4`'s own comment to reference this now-complete
  picture.

### CPU2 (D151803-9661): vehicle speed and VF diagnostic signal documented
Fourth slice of the prose-documentation pass.

- **`int_vector_4_kph`**: vehicle speed sensor hardware ISR (fires on ASR3
  edges). Alternates capturing rising/falling edges, applies a
  plausibility filter that rejects sub-250-tick periods as bounce/noise
  (skipped if enough time has already elapsed that any edge is obviously
  valid), and increments a saturating edge counter.
- **`update_spd`**: turns the accumulated edge count into `var_spd`, called
  every ~536ms from `iv6_4ms_process`. Uses a two-slot counter (primary +
  carry-over) as a simple period-to-period smoothing tap, then floors
  results of 2 or fewer counts to 0 (stopped) to avoid a noisy near-zero
  reading.
- **`generate_vf_PORTA_4`**: drives PORTA.4 as a TIMER-based PWM output
  encoding `var_vf` - Toyota's "VF" diagnostic-terminal duty-cycle signal,
  intended to be read with an analog voltmeter on the diagnostic
  connector. Skips while the OBD serial datastream is active so the two
  outputs don't contend for the same terminal.

Also fixed a stale cross-reference: `factory_selfcheck`'s header quoted
`loc_D2E9`'s old placeholder comment ("some kind of reset, wait for a bit
and then clear all RAM"), which was rewritten to a proper explanation in
an earlier pass. Updated the quote to match.

### CPU2 (D151803-9661): I/O input reading and DMA receive unpacking documented
Third slice of the prose-documentation pass.

- **`check_io_inputs`**: reads 8 digital inputs into a bitfield (PORTB.6/7,
  IRQLL.0 starter-running, PORTC.6, PORTA.6/7, SMRC_SIR's SIN1/SIN2), then
  applies a two-sample de-glitch filter (a bit only updates in
  `var_input_bits` if it matched in both this call and the previous one)
  before anything else trusts it. Called very frequently - confirmed
  twice-back-to-back in `loc_C88E`'s startup sequence primes both samples
  before the first real de-glitch.
- **`copy_serbus_rx`**: unpacks the raw DMA receive buffer (`var_serbus_rx`
  - the literal ASR2 destination, per `reset_vector`) into the named
  `dmarx_*` variables. Confirms `dmarx_pim2` is the first word-sized
  `dmarx_*` variable, at the same relative offset as `var_serbus_rx`'s own
  start (33 words copied verbatim, then 4 explicit single-byte copies for
  tail flag variables that don't fit the word stride:
  `dmarx_unk_4B`/`dmarx_var_flags_46`/`dmarx_flags_1`/
  `dmarx_limiter_flags`).
- **`serial_dma_start`/`int_vector_0`** - scoped out, not traced in
  detail: a low-level serial DMA hardware timing state machine
  (`ASR0N`/`ASR2`/`ASR3`/`TIMER3`, `unk_55`/`unk_56`/`unk_126`) that sets
  the "new DMA frame ready" flag `copy_serbus_rx` gates on. The overall
  role is clear; the exact protocol/timing meaning of each state value
  isn't - flagged as a dedicated future target rather than rushed here.

### CPU2 (D151803-9661): NE (crank position) interrupt architecture documented
Second slice of the prose-documentation pass, directly upstream of last
session's `calc_rpm`/`main_loop` write-up: full architecture of
`int_vector_e_asr2`/`int_vector_c_timer`/`int_vector_6_sw_int`/
`iv6_ne_process`, resolving two pre-existing "; ????" comments in the
process.

- **`int_vector_e_asr2`** (hardware ISR on every NE edge): updates
  `var_ne_count` (position 0-5/cylinder 0-3 counter) - confirmed the
  G1/G2 sync markers (`0x35`/`0x15`) are identical to CPU1's own
  documented convention (`docs/ignition_system.md`), even though CPU2
  reads G1/G2 via direct `PORTD_ASRIN` pins rather than CPU1's
  timer-capture scheme.
- **`int_vector_c_timer`** (periodic hardware TIMER ISR): drives
  `output_odb_bit` periodically, otherwise just a trigger source.
- **`int_vector_6_sw_int`** - the key piece: this is the actual "IV6"
  vector (external interrupt 6), triggered in software by both ISRs
  above. Runs `iv6_ne_process` and `iv6_4ms_process` as siblings sharing
  one interrupt priority level, each gated by its own test-and-set
  "already ran" flag (`var_flags_40.4`/`.3`) so bursts of re-triggers
  collapse into at most one pass of each per invocation.
- **`iv6_ne_process`** (the NE background processor): samples the ASR2
  hardware edge-counter into a 3-slot `var_ne_table` ring buffer at even
  crank positions only, sums it into `var_ne_sum` (which `calc_rpm`
  converts to RPM). **Resolved the "; ????" comments**: `var_cnt8ms_AF`
  doubles as a "no valid previous NE data" flag (via `xch`, which both
  stores this call's flag and retrieves the previous call's), used to
  fall back to the same `0x5500` sentinel `init_ne_counters` uses when
  there's no valid prior ASR2 sample to diff a period against.

Full detail in the header comments above `int_vector_e_asr2` and
`iv6_ne_process` in the ASM.

### CPU2 (D151803-9661): boot sequence and main control-flow backbone documented
First slice of the "broad prose-documentation gap" work: full write-up of
`reset_vector` -> `clear_variables` -> `loc_C88E` -> `main_loop` ->
`calc_rpm`, plus the runtime reset-recovery path that closes the loop.
Previously only individual pieces of the periodic-tick chain *past*
`main_continue` were documented - this fills in everything before it.

- **`reset_vector`**: raw hardware init. Notably, `ASR3` (the DMA TX
  register) is set to `dmatx_ve_corr_map`'s address - confirming that
  variable is literally the first byte of the entire inter-MCU DMA TX
  buffer, not just "one item in the fuel VE section" as documented
  elsewhere.
- **`clear_variables`**: zero-fills two RAM ranges (byte-wise
  `var_flags_40`-`unk_7F`, word-wise `var_ne_count`-`word_16D`) - the
  working-variable region, distinct from the reset-recovery path's clear.
- **`loc_C88E`**: a shared soft-init entry point reached both from cold
  reset and from the runtime reset-recovery path below - re-inits NE
  counters and several fixed-default flags/counters, primes ADC, re-arms
  interrupts, then spins until `unk_47.5` sets before falling into
  `main_loop`.
- **`main_loop`**: the actual free-running top-level loop - re-primes
  peripherals, conditionally processes a received DMA frame, runs several
  small per-tick debounce checks, computes RPM (via `calc_rpm`, or a
  stall/restart reset path when `var_cnt8ms_AF` is still low), then hands
  off to `main_continue` - the already-documented periodic-tick chain.
- **`calc_rpm`**: converts `var_ne_sum` to RPM via a normalize/table-
  lookup/de-normalize reciprocal approximation (left-shift to normalize,
  correction-table lookup, then the appropriate power-of-2 divide from
  the shared `divide_rD_128`-`divide_rD_2` cascade) - avoids a full
  division despite RPM's huge dynamic range. Exact table constants not
  independently re-derived; the overall algorithm shape is confirmed.
- **Closed the loop**: confirmed `loc_D2E9` (reached via the shared
  `IRQLL.0`/`PORTB.6` reset-detection check embedded in `check_startup`
  and `selfcheck_io_pump`, called throughout the periodic tick) does a
  hardware settle delay, clears RAM `0x0040`-`0x02FF` (a third,
  still-different range from `clear_variables`'s two), resets the stack,
  re-inits PORTA/PORTB/PORTD_ASRIN/DOUT, and jumps back to `loc_C88E` -
  i.e. a full soft-reset triggerable by any reset/interrupt condition
  detected anywhere in the tick chain, not just at power-on. Resolved a
  pre-existing tentative comment ("Some kind of reset...") into a
  confirmed explanation.

Full detail in the header comment above `reset_vector` in the ASM.

### CPU2 (D151803-9661): three flagged loose ends resolved
- **dmarx_word_226 double-claim, resolved**: verified via the DMA offset
  formula against both ROMs' assembled `.lst` files. `dmatx_ve_corr_map`
  (`0x014D`) is the real match for CPU1's `dmarx_word_226` (`0x0226`, off
  by the already-documented 1-byte padding). `dmatx_scaled_ve` (`0x0153`)
  does not match at all (7 bytes off) - it's actually CPU1's
  already-separately-named `dmarx_scaled_ve` (`0x022C`), just never
  cross-referenced. Fixed `calc_params`'s header on CPU2, added a
  cross-reference comment at the CPU1 consumer site (chunk `CE6C`'s
  `loc_E4EB`), and updated the DMA cross-reference table in
  `fuel_calculation_system.md` (which also had stale pre-rename CPU2
  variable names - fixed those too).
- **unk_51's consumer, resolved**: found `serial_debug_check` (already
  named, never examined) implements a generic "read arbitrary 16-bit RAM
  word by index" debug protocol over the K-line serial link, polled every
  4ms from `iv6_4ms_process`. Special index `0x1F` returns `rom_version`
  - an "identify device" query, confirming this is a live-data/debug-tool
  protocol with no apparent bounds-check on the index. `unk_51`'s "no
  in-ROM reader" finding from two sessions ago is now explained: its
  consumer is external tooling, not ECU logic - not dead code. Full
  protocol byte-framing not traced (a worthwhile future subsystem doc,
  flagged in Pending work).
- **main_continue's RPM-delta computation (loc_C9BC), resolved**: a gated
  low-pass filter for `unk_E8` (which feeds `update_rpm_filter_EA`).
  `dmarx_unk_D6`'s sign selects between two modes: negative (and RPM in a
  ~450-1250rpm idle-ish band) gives a slow ~1/32-per-call approach with a
  minimum-step-of-1 safeguard; otherwise `unk_E8` snaps directly to
  current RPM. `dmarx_unk_D6` itself (a signed byte from CPU1, used only
  by its sign here and at one other site) remains uncharacterized on
  CPU1's side.

### CPU2 (D151803-9661): loc_ sweep - audited for mis-classified routines
Swept all 284 `loc_` labels for the specific failure mode of "this is
actually a callable subroutine that never got promoted from IDA's default
name" - checked for every `jsr loc_*`/`bsr loc_*` call site (a `loc_`
label reached via a *call* instruction, not just a branch, is functionally
a subroutine regardless of its name). Found exactly **one**:
`loc_C613` (called 3x, all from the TVSV/warning-debounce area documented
last session) -> renamed to `table_pair_interpolate_rpm_entry`: an entry
point into the already-named `table_pair_interpolate` that defaults B=0
and preserves RPM in D across the call (table_pair_interpolate's own first
instruction stashes D for the duration).

Everything else among the 284 is a genuine internal branch target (`bra`/
`beq`/`bne`/etc.) within an already-named function - the expected, correct
state per IDA's convention (`loc_` = internal label, `sub_` = callable
routine), not an oversight. This sweep is a check, not a renaming task in
itself - no further "loc_ hiding a real function" work is needed on CPU2
unless new code gets traced that calls into a currently-unexamined `loc_`.

### CPU2 (D151803-9661): periodic warning/diagnostic-output debounce phase documented
`loc_D037`-`loc_D0B0` (immediately after the TVSV block's `drive_DOUT2_tvsv`,
scoped out as a separate item last session) - part of the same main-loop
periodic tick as the enrichment chain (falls through to `loc_D317` ->
`loc_D333` -> `update_ect_enrich_clamp`). Two independent debounced
warning checks:

1) **PORTA.2**, gated on `dmarx_battery >= 11.4V` and `dmarx_unk_D4 >
   0x0F`: compares an RPM x `dmarx_word_CB` product against a MAP-indexed
   2-point table (one of two curves, selected by a battery-voltage
   threshold - the higher-voltage curve is systematically lower/stricter),
   with a two-stage debounce (~2.9s then ~32ms) before setting the output.
   `dmarx_word_CB` is used nowhere else in the file - its physical meaning
   isn't confirmed. The shape (RPM/MAP/battery-dependent, decreasing
   threshold curve) is suggestive of a charging-system or load
   rationality check, flagged as a hypothesis, not a confirmed reading.
2) **PORTA.3**, gated on ECT/speed/RPM/PIM/THAM all simultaneously
   exceeding fixed thresholds (a combined high-load condition), debounced
   over ~4.9s. Suggestive of an overheat/high-load warning, likewise not
   independently confirmed.

Both use the same "clear a debounce counter unless condition holds, set
output once counter crosses a threshold" idiom seen elsewhere (e.g. the
TVSV limiter-cooldown scale). Full trace in the ASM header above `loc_D037`.

### CPU2 (D151803-9661): TVSV boost-control duty-cycle calculation documented
Full prose write-up for `loc_CE86`-`loc_D036` (previously flagged as an
"entirely unexplored" subsystem, but turned out to already have
meaningful variable names from earlier work - just never had the
connecting narrative). Computes `var_tvsv_117`, a 0-200 PWM duty consumed
by `drive_DOUT2_tvsv` to drive the TVSV solenoid via `DOUT.2` (confirmed:
`var_tvsv_cnt` free-runs 0->200, `DOUT.2` high while `var_tvsv_cnt <
var_tvsv_117`).

Calculation shape: a limiter-cooldown scale (`var_tvsv_scale_limiter`,
reduced for ~1s after a CPU1 boost/rev-limiter event) combines with a base
RPM table, then (via a dead code path - see below) four independent
saturating-multiplied correction factors - TPS/RPM map, remaining
knock-retard margin, TPS/gear map, intake air temp - into
`var_tvsv_scale_total`, which is rate-limited against the previous
cycle's output (`var_tvsv_117` itself, a feedback term) before a final
RPM-based ceiling clamp.

**Notable finding - dead code, confirmed via the assembled `.lst` and the
startup RAM-clear range, not just a grep:** `dmatx_unk_16A` is written
**only as 0** anywhere in this ROM (one explicit write in
`update_odb_flags`, plus `clear_variables_high`'s startup sweep covering
its address `0x016A`). Two separate pieces of code gate on
`dmatx_unk_16A == 0x0F`:
- The TVSV block's main ECT/THA/RPM/speed override gate (`loc_CEA3`-
  `loc_CEF8`) - this entire branch is unreachable; TVSV always takes the
  "not 0x0F" fallthrough (defaults toward off/minimum) in the code as
  currently understood.
- A `+6` ECT adjustment in the enrichment chain documented two sessions
  ago (`loc_CAC3`) - the opposite effect: that `beq` never fires, so the
  `+6` always applies.

Flagged inline at both sites (`loc_CE86`'s header and `loc_CAC3`) and
cross-referenced. Not 100% provably exhaustive (an exotic indirect-write
mechanism can't be entirely ruled out) but thoroughly checked - same
confidence level as the `unk_51` "no reader" finding two sessions ago.

**Scoped out, not traced:** `loc_D037` (immediately after
`drive_DOUT2_tvsv`) is a different, unrelated battery-voltage/PIM-gated
calculation driving `PORTA.2` - flagged inline, moved to Pending work.

### CPU2 (D151803-9661): remaining 6 sub_ functions resolved
All 11 originally-unresolved `sub_` functions on CPU2 are now named (5 from
the prior enrichment-decay-chain session, 6 this session). Confirmed the
prediction that some would turn out to be library functions shared with
CPU1:

- **`interp_table_pair`** (was `sub_C67C`): shared linear-interpolation
  tail primitive for CPU2's whole table-interpolation family (used by
  `table_rB_fixed_rA_interpolate`, `table_rD_fixed8/16/32_interpolate`,
  and `map_rD_rX_map_interpolate`) - analogous role to CPU1's
  `interp_y_pair` (`sub_C45C`), not a byte-for-byte match but the same
  function-family position.
- **`signed_proportional_update`** (was `loc_C790`): verified
  **byte-for-byte identical** to CPU1's function of the same name
  (`sub_C56D`) - confirmed instruction-by-instruction, not just inferred
  from calling convention. Moves `*Y` a fraction (`B/256`) of the way
  toward `D`, signed.
- **`update_rpm_filter_EA`** (was `sub_CCDF`): smooths `unk_EA` toward `D`
  at ~12.5%/call via `signed_proportional_update`, with a hard reset to
  raw RPM when `dmarx_var_flags_46.0` is clear. `unk_EA` joins `unk_EC`
  (see last session's `update_rpm_smooth_filter`) as a second,
  differently-smoothed RPM tracker - their distinct purposes not
  confirmed. Only reached with `D` already set to an RPM-delta/ratio value
  computed further up in `main_continue` - that computation itself isn't
  traced.
- **`update_ect_enrich_clamp`** (was `sub_CAE9`): refreshes
  `var_unk_ect_table_10A`, the ECT-table clamp ceiling consumed by the
  enrichment chain documented last session (`main_continue_2`'s fuel
  enrichment `min()`). Called periodically (~64ms) alongside
  `update_odb_flags`, not from the enrichment chain itself - closes a
  loose end from that earlier write-up.
- **`factory_selfcheck`** (was `sub_D1DB`) + **`selfcheck_io_pump`** (was
  `sub_D2D3`): a substantial find - CPU2's manufacturing/dealer diagnostic
  self-test entry point. Gated on a diagnostic-connector-shorted-at-
  standstill input combination, dispatches on a CPU1-supplied
  `dmarx_flags2` command byte to either run a full RAM check + ROM
  checksum (verified against `0xAA55`) with a pass/fail PORTA blink
  pattern, or force PORTA/PORTB/DOUT to a fixed output-test pattern.
  `selfcheck_io_pump` keeps I/O and the CPU1 DMA link alive while parked
  in the test loop, mirroring `check_startup`'s own reset-detection check
  so a genuine reset can still interrupt self-test.
- **`update_dmatx_status_flags`** (was `sub_D59A`): packs 10 individual
  status bits (`var_flags_40.6`, `unk_47.2/3`, `var_enrich_flags.5/6`,
  `var_input_bits.5/6/7`, `PORTC.7`, `PORTD_ASRIN.5`) into two DMA bytes
  (`dmatx_unk_169`/`dmatx_unk_16B`) for CPU1. Physical meaning of the
  individual source bits beyond their existing names isn't confirmed.

Full header comments added at each function in the ASM (bit-by-bit for
`update_dmatx_status_flags`, dispatch-table-style for
`factory_selfcheck`). No CPU2 `sub_` functions remain - any further CPU2
work is now `loc_`-level tracing (284 remaining) or full subsystem
write-ups (the TVSV/boost-control section is one such write-up, done in a
later session - see "TVSV boost-control duty-cycle calculation documented"
above), not "find and name the unresolved function" work.

### CPU2 (D151803-9661): first systematic pass - enrichment-decay chain
CPU2 turns out to be far more advanced than the prior "not yet started"
note implied: ~52% of its labels already have meaningful names (683 total,
354 non-generic) and only 11 `sub_` functions remained genuinely
unresolved, from earlier targeted DMA cross-reference work. This session's
first systematic pass on CPU2:

**Resolved 5 of the 11 remaining `sub_` functions**, all clustered around
`calc_ignition_timing`'s periodic (8ms/32ms) gated calls:
- `sub_C9E2` -> `update_rpm_smooth_filter`: maintains `unk_EC`, a
  low-pass-filtered RPM tracker (rounded average, reset to 0 on stall/
  restart elsewhere), and writes `unk_51` (an RPM-deviation magnitude) -
  but **`unk_51` has no reader anywhere in this file**, so its actual
  purpose/consumer is unconfirmed; left unrenamed.
- `sub_CB2E` -> `decay_enrichment_unk_53`, `sub_CBEB` -> `decay_unk_103`:
  multiplicative decay (x0xF0/256, ~93.75%) toward zero when their
  respective variable is nonzero.
- `sub_CB54` -> `decay_enrichment_unk_FE`: multiplicative decay
  (x0xF8/256, ~96.9%), additionally gated on `var_cnt32ms_B2 < 0x3D` or
  `dmarx_pim2`'s high byte `< 0x33`.
- `sub_CBA5` -> `decay_enrichment_unk_100`: the one exception - a linear
  decrement (-3, clamped to 0) gated on an ECT-table lookup vs
  `dmarx_unk_D4`, not a multiplicative scale.

**Discovered the pattern they all belong to**: `main_continue_2` ->
`main_continue_3` -> `loc_CB3D` -> `loc_CB6D` -> `loc_CBCE` (falls into
`calc_params`) is a chain of 5 enrichment-term calculations (fuel
enrichment, warmup enrichment, and 3 ECT/THA-table-lookup terms), each
sent to CPU1 as a `dmatx_*` value. The 4 decay functions above are each
that periodic "fade toward zero when not actively refreshed" companion
for one specific term in the chain - not called from the chain itself, but
from `calc_ignition_timing`'s timer-gated calls. Full write-up as a header
comment above `main_continue_2` in the ASM. The individual terms'
real-world physical meaning (beyond "ECT/THA table lookup, gated on
`var_flags_40.0`/`dmarx_var_flags_46.0`") is NOT confirmed.

**Corrected a pre-existing doc error**: the header comment above
`calc_params` claimed its "Fuel VE / speed-density section" spanned a
single `CC53-CCDA` address range covering 6 items. Verified via the
assembled `.lst` that items 3/4 (`dmatx_ve_corr_map`/
`dmatx_ve_corr_map_tps`) are NOT in that range - they're actually computed
much later, at `CE4E`/`CE67`, deep inside `calc_ignition_timing` itself,
interspersed with unrelated ignition-retard-map and PORTB output logic.
Also flagged a pre-existing internal inconsistency noticed while fixing
this: items 2 and 3 both separately claim to equal CPU1's
`dmarx_word_226`, which can't both be true (not resolved this session).

**Found and scoped out a new large subsystem**: `loc_CE86` onward (right
after the corrected VE section) is a substantial, entirely unexplored
TVSV/boost-control duty-cycle calculation (knock retard, ECT, TPS, RPM,
gear ratio, and limiter flags all feed into it) - matches the "boost
control" role from the architecture notes. Flagged in the ASM and moved to
Pending work below rather than traced this session.

### ramp_limit_inj_pw / ramp_limit_inj_pw_simple full branch trace (was "NOT fully traced")
Full branch-by-branch trace of `ramp_limit_inj_pw`'s nine-way branch
structure (`loc_DBB5`/`DBDE`/`DBF1`/`DC0C`/`DC17`/`DC24`/`DC34`/`DC35`/
`DC37`), re-verifying `mov` direction at every step. Full detail in
fuel_calculation_system.md's "Branch-by-branch trace" section; header
comments added at `ramp_limit_inj_pw`, `ramp_limit_inj_pw_simple`, and
`calc_inj_pw_base` in the ASM.

**Key finding (later revised - see below):** `unk_1C0`/`unk_1C4`/`unk_1C6` do
not have single fixed identities (candidate / carried-forward value /
ceiling) - each gets overwritten with a different one of {fresh VE-map
candidate, `var_adc_lambda`, the `unk_1C8` ceiling, a ratio-deviation
result, `var_inj_pw_base`} depending on which branch runs. This explains why
no clean rename was found in earlier passes - there isn't one to find.
`unk_1C2` is the one variable in this cluster with a stable role (a ratio,
nominally `0xCCCD`).

> **Revision:** `unk_1C4` has since been taken out of that list and named
> `var_fuel_trim_slow`. It carries a complete long-term-trim control law
> (coarse `+/-0x07AE` on the `var_lambda_avg` deadband, fine `+/-0x0010`
> gated on the STFT rails, saturating, applied as a divisor on
> `var_inj_pw_base`). The two `ramp_limit_inj_pw` writes that motivated the
> original reading are the limiter *clamping* it to `unk_1C8` and writing
> back its rate-limited result - operations on the trim, not rival meanings
> for the slot. `unk_1C0`/`unk_1C6` keep their `unk_` names; that half of
> the finding stands. See `fuel_calculation_system.md`.

**Correction to a prior-session claim:** `ramp_limit_inj_pw_simple` is
called from `loc_DA58` when `var_adc_lambda` (signed lambda sensor
voltage) is below `0x4D`, not `var_inj_pw_base` as previously documented -
`X` holds `var_adc_lambda` at that point, loaded earlier in the same block
and never reloaded before the gate.

**Partially resolved:** `unk_1C8` (compared as a PW-scale ceiling in
`ramp_limit_inj_pw`) is written from a computation near `loc_E665`
(~`E620`-`E6B0`) that folds in `var_pim2`-derived `dmatx_pim`, confirming
the "PIM/MAP-pressure-linked" read. The rest of that computation's inputs
(`var_pim_tps_est`, `var_pim_est_fast`/`135`, `var_nv_trim_unk_98`, `var_inj_pw_unk_1CA`) are
not traced - moved to Pending work below, grouped with the neighboring
`E363`-onward exploration since it's in the same address range.

### CPU1<->CPU2 DMA cross-reference (working copy created, targeted lookup only)
Created 3S-GTE/D151803-9661/Claude/D151803-9661.asm as CPU2's working copy
(exact copy of the buildable D151803-9661.ASM, verified assembles cleanly
with 0 errors - same tasm32 toolchain, same verify_assembly_match.py
workflow applies here too). This was a targeted investigation to resolve
one specific CPU1 open question, not a systematic RE pass over CPU2 - most
of CPU2's ROM is still unexamined.

**DMA buffer offset formula established:** CPU1 and CPU2 share the same
physical inter-MCU DMA buffer, addressed at a fixed offset:
**CPU1_address = CPU2_address + 0xDA**. Confirmed via three independent,
already-cross-named variable pairs (from work predating this journal):
CPU1's `dmarx_max_retard_23B_161` (addr 0x23B) = CPU2's
`dmatx_max_retard_161` (addr 0x161); CPU1's `dmarx_ign_timing_unk_166`
(addr 0x240, not 0x166 despite the name) = CPU2's
`dmatx_ign_timing_unk_166` (addr 0x166); CPU1's `dmarx_unk_241_167` (addr
0x241) = CPU2's `dmatx_unk_167` (addr 0x167). All three give exactly
0x23B-0x161=0x240-0x166=0x241-0x167=0xDA. **Caveat:** this exact offset has
a 1-byte discrepancy for the specific word-sized (2-byte) variables
resolved below (structural/positional matching was used there instead of
the numeric formula) - there's likely a single padding/alignment byte
somewhere in the buffer between the two regions used to confirm the
formula. Worth re-deriving per-region if this matters for other variables.

> **⚠ Corrected later — this offset is direction-specific.** `CPU1 = CPU2 +
> 0xDA` holds only for the **CPU2→CPU1** direction (CPU2 `dmatx_*` = CPU1
> `dmarx_*`), which is all this entry examined. The **CPU1→CPU2** direction
> is `CPU1 = CPU2 + 0x13B`. Applying 0xDA to a `dmatx` address lands inside
> CPU2's `var_serbus_rx` buffer, not its DMA block. See "Resolve the third
> fuel trim across both CPUs" below.

**Resolved: `dmarx_word_226`/`228`/`22A`'s identities** (was open in
fuel_calculation_system.md) - matched by structural position (three
consecutive word-sized DMA slots on both sides, CPU2 at 0x14D/0x14F/0x151):
- `dmarx_word_226` = CPU2's `dmatx_map_table_unk_14D`: `table_map_unk_C53D`
  lookup indexed by `dmarx_pim2` (MAP), `/32` - a MAP-only VE correction.
- `dmarx_word_228` = CPU2's `dmatx_unk_14F`: `map_map_tps_C51F` bilinear
  lookup indexed by MAP and `dmarx_tps` (TPS), `/32` - zeroed when
  `dmarx_var_flags_46.2` is set (CPU1's idle-debounce flag, relayed back to
  CPU2 via DMA).
- `dmarx_word_22A` = CPU2's `dmatx_unk_151` = `var_ve_x_pim_x_rpm_unk_10C`
  (saturated): CPU2's base VE map (`var_map_ve`, from `map_c006_ve`,
  indexed by RPM and MAP) multiplied by RPM and by MAP again - i.e.
  **VE x MAP x RPM**, the classic speed-density load term.

This confirms CPU1's `calc_inj_pw_base` (chunk D931) is doing a
speed-density base fuel load calculation, with CPU2 supplying the VE map
lookup and two correction tables. Full detail folded into
fuel_calculation_system.md's section 3.

### DC77/DD38/DD59 continuation - periodic I/O debounce / diagnostic phase
Follows directly from D931's fuel-calc hand-off (see below), but turned out
to be a DIFFERENT kind of code: not fuel-pulse-width calculation, but a
periodic I/O-debounce and diagnostic/error-flag-checking phase. Full
write-up folded into the header comment above loc_DC77 in the ASM (this
section was reached via the fuel-calc work, not big enough on its own for
a separate doc file).

Key findings:
- Two RPM-hysteresis blocks for var_flags_4F.0, resetting the same
  var_4ms_cnt_B6/B7 debounce counters used elsewhere (calc_iscv, chunk
  D3A5).
- **A third, independent instance of the var_flags_4E-aliasing trick**,
  this time for `unk_1CF` (not `var_trim_state`) - two confirmed
  short-lived windows: one wrapping a battery/starter (STA) diagnostic
  latch (loc_DD02-DD38), one wrapping a long O2-heater/lambda/coolant
  diagnostic check run (loc_DDB8-DE7B, reached via update_diag_obd, itself called
  from a *different, later* point in the main loop - the same short second
  var_trim_state-alias instance that calls update_lambda_stft). Added a matching
  `unk_1CF_alias` .equ (same technique as var_trim_state_alias) and applied
  it to both confirmed windows.
- Resolved two previously-flagged "not deep-dived" helpers: `check_cnt_187_window`
  (resets var_cnt_187, sets var_flags_4F.7 if outside [3,0x131)) and
  `inc_cnt_187` (saturating increment of var_cnt_187) - a simple counter/error-flag
  pair.

**`var_flags_4E_copy_2` investigated and resolved** (was left open at the
end of the previous pass): it is a genuinely different variable from
`var_flags_4E_copy2` (no underscore, used by the var_trim_state alias), but
it is **not** a big overlapping protect-window mechanism. It's a
last-known-good real-value cache, refreshed with the current real
var_flags_4E at multiple independent points (confirmed at chunk CB1E's
loc_CD0B, right after the boost-limit-flag update, and again at
calc_4ms_corrections' loc_EF48) and consulted/restored elsewhere (right
after chunk C9DA, and at loc_DF2A in the DC77/DD69 diagnostic phase)
whenever code needs a valid real value that isn't otherwise fresh - e.g.
because var_flags_4E is mid-excursion for the var_trim_state or unk_1CF
aliases. Confirmed by reading the code right after loc_DF2A's restore: it
uses var_flags_4E.7 exactly per its documented meaning (boost-limit
error), consistent with a genuinely-real value. **Does not affect** the
var_flags_4E interpretations in chunks C9DA/CB1E/D1DD/D3A5, calc_iscv, or
calc_4ms_corrections - all confirmed still correct.

### D931 fuel pulse-width calculation (was flagged "not deep-dived" earlier this session)
Full documentation in fuel_calculation_system.md.

The core base injector pulse-width calculation: open-loop/closed-loop path
selection (init_pw_closed_loop/init_pw_open_loop), a VE-map candidate calc from CPU2 DMA words
(dmarx_word_226/dmarx_word_228/dmarx_word_22A) scaled by a fixed constant
(0x1EB8), and a ~0.8x-per-step (0xCCCD/0x10000 Q16) rate-limited blend
toward that candidate (ramp_limit_inj_pw/ramp_limit_inj_pw_simple, both flagging overflow via
set_knock_sensor_err_flag). Result: var_inj_pw_base (was unk_1BE), fed
downstream to the per-injector dead-time/battery driver logic already
documented under "Injector system".

**Update - VE-map candidate calc mechanics resolved:** after correcting the
mov-direction misreading (see below), re-traced the D998-DA10 candidate
calc and found the "why" behind its odd-looking high-word substitutions:
mult_rDrX auto-saturates its own D output to 0xFFFF on overflow (confirmed
by reading its body), and this code deliberately overrides that lossy clip
with the true high-word magnitude instead, preserving proportional
information rather than losing it to a flat pin. A deliberate, sensible
technique, not an oddity - see fuel_calculation_system.md's updated
section 3 for the full corrected trace.

**Major finding - var_flags_4E/var_trim_state aliasing:** for roughly
address range 0xD931-0xE380 (chunks D931, DC77, DD38, DD59, E112, and the
start of E363), var_flags_4E is deliberately overwritten to hold
var_trim_state's value and used as a scratch register, reusing the
existing tbbc/tbbs/setb/clrb-on-var_flags_4E instruction encodings against
var_trim_state's bits instead of compiling separate code. Confirmed by the
snapshot-at-entry (var_flags_4E_copy2/var_flags_4F_copy2), the commit-without-restore
at loc_DC77, and an identical short-lived instance later
(var_trim_state -> var_flags_4E -> jsr update_lambda_stft -> var_flags_4E ->
var_trim_state) right before the real var_flags_4E is finally restored
around address E37F (chunk E363). **Any "var_flags_4E" bit-test in this
address range means var_trim_state, not flags_4E's documented bits** - see
fuel_calculation_system.md for the full evidence trail. This doesn't
affect any subsystem documented earlier this session (calc_iscv,
injector_warmup, and the C9DA/CB1E/D1DD/D3A5 chunks are all at addresses
below 0xD931).

Renames: unk_1BE -> var_inj_pw_base (clamp range matches known injector PW
units elsewhere in the ROM). unk_1C0/1C2/1C4/1C6/1C8/1BD left unrenamed -
participate in the ramp-limiter but their precise distinct roles weren't
pinned down with confidence.

**Readability alias for the trim_state aliasing:** added
`var_trim_state_alias` (`.equ var_flags_4E`, same address, .equ referencing
another label - zero bytes changed, verified via verify_assembly_match.py)
next to var_flags_4E's declaration, and applied it to every reference
confirmed this session: calc_inj_pw_base's own body, reset_pw_ramp_limiter/ramp_limit_inj_pw/ramp_limit_inj_pw_simple,
and update_lambda_stft's full body (through locret_DB74, including clear_trim_state_bit2/
clear_trim_state_bit0 - discovered this session to be a SEPARATE short-lived instance of
the same trick, called from much later in the main loop, not part of
D931's direct continuation). Also found var_cnt_6A's consumer while
tracing update_lambda_stft: loc_DB34 gates trim_state.5 on "var_cnt_6A >= 3 ticks".
NOT yet renamed: loc_DC77's body past its entry commit, and chunks
DD38/DD59/E112/start-of-E363 - confirmed to be the same alias (no
var_flags_4E_copy2 restore happens before ~E37F) but not read/traced, so
left as "var_flags_4E" rather than renamed blind.

### The 5 remaining divide_d_by_x chunks (D9C9/D1DD/D3A5/CB1E/C9DA)
All five chunks from the old pending-work table were traced this session.
**Correction:** "D9C9" doesn't exist as an address in the ROM - its listed
size (306 bytes) exactly matches chunk `D931`, so that's almost certainly
what was meant. All five are, as the header comment above `divide_d_by_x`
already noted, unrelated code blocks IDA misattributes as chunks of that
function - not part of division at all. Header comments were added at each
chunk's entry point in the ASM; this is the narrative summary.

**C9DA (294 bytes) -> falls into CB1E:**
- A debounce chain (`var_io_input1` bits 2/3, both undocumented signals,
  plus startup timing) that sets `var_ignition_flags.6` (previously
  undocumented - added to ignition_system.md) and `var_flags_46.6`. This
  resolves the open question left in idle_control_system.md: bit 6 gates
  whether the ISCV runs closed-loop (`calc_iscv`) or a fixed override -
  see chunk D3A5 below. Also sets `var_flags_4E.7` in this path, though
  that bit is documented elsewhere as "boost limit exceeded" - not
  confirmed whether that's the same condition or bit reuse.
- Calls apply_enrich_and_trims (fuel enrichment scaling, confirmed), calc_dmatx_pim, validate_nv_trim_pim,
  validate_nv_trim_o2 (NV trim validation, see D1DD below) - only validate_nv_trim_o2 was
  traced.
- The overrun/deceleration fuel-cut decision feeding `injector_warmup`
  (already documented via injector_warmup's own header comment).
- `var_lambda_state`-gated calls to `inj_overrun_end`/`inj_overrun_end_2`
  (siblings of injector_warmup, not deep-dived).

**CB1E (373 bytes) -> falls into check_clear_speed_limiter:**
- Closed-loop mode entry/exit (`var_flags_4E.1`) from injector 1 pulse
  width and `var_lambda_state`.
- A MAP-vs-RPM boost/overrun latch (`var_flags_4E` bits 3/4), debounced
  over ~976ms.
- **The rev limiter** (`reset_rev_limiter`, `var_rev_limit_rpm`,
  `var_limiter_flags.6`): default cut is `0x9400` (RPM*5.12 high byte
  0x94 = ~7400rpm). Alternate values in comments next to the hardcoded
  constants are per-tuner: `9e00h` (~7900rpm, "Marf") and `a5h`
  (~8250rpm, "Jon") - these names match the "Marf ECU" and "Jon ST205
  ECU" person-named folders elsewhere in this repo. Confirms the repo's
  tuning history is partially preserved as commented-out alternates
  directly in the disassembly, not just in the separate ECU folders.

**D1DD (232 bytes) -> falls into loc_D2D2 (calc_4ms_corrections call site):**
- Periodic counter increments plus calc_rpm_delta, decay_lambda_state (lambda_state
  decay), ramp_misfire_correction, inc_cnt_187 (not deep-dived).
- A **second closed-loop lambda trim system** (`closed_loop_control`
  label), distinct from the RPM/MAP-zone `nv_afr_trim_base` system in
  calc_4ms_corrections' chunk CE6C. Gated on ECT 83-104C, off-idle,
  RPM<3200, battery>=11.4V, and `var_trim_state==4`. Accumulates O2
  sensor polarity into `var_o2_vote_accum` over 17 samples
  (`var_o2_vote_cnt`), then nudges `var_nv_trim_unk_96` by +/-1 via a
  majority-style threshold. Not renamed - didn't confirm what
  specifically distinguishes this from the zone-based AFR trim (e.g.
  "cruise" vs "part-throttle"), worth a follow-up.
- `validate_nv_trim_o2`: validates `var_nv_trim_unk_96` against `nv_96_limits` and
  wipes ALL NV RAM via `clear_nv_ram` if out of range - same defensive
  pattern as the AFR trim validation in chunk CE6C.

**D3A5 (228 bytes) -> ends at the var_iscv_pwm store:**
- The ISCV **fixed-opening override** layer - runs right after `calc_iscv`
  every 4ms and can substitute a fixed `0x0200`/`0x0300` pulse width
  instead of `calc_iscv`'s computed `var_iscv_19D`, during startup or
  various "not ready" flag conditions. This significantly extends
  idle_control_system.md, which previously only covered `calc_iscv`'s own
  output and didn't document that it can be bypassed entirely. Folded
  into that doc directly (new "Fixed-Opening Override" section).

**D931 (306 bytes, journal previously mislabeled "D9C9") -> falls into loc_DC77:**
- Closed-loop mode entry (`var_flags_4E.1`, mirrors CB1E's logic) and what
  looks like the **core fuel-injection base pulse-width calculation**:
  combines CPU2 VE/fuel-map DMA words (`dmarx_word_226/228/22A`) with
  `var_lambda_integrator` to produce `unk_1BE`/`unk_1C0`/`unk_1C4`. Calls
  init_pw_closed_loop/init_pw_open_loop (open-loop vs closed-loop variants?), ramp_limit_inj_pw,
  ramp_limit_inj_pw_simple. **Not deep-dived** - this looks comparable in importance to
  calc_4ms_corrections or calc_iscv and deserves its own dedicated session
  rather than the breadth-first treatment given to the other four chunks.

### calc_iscv — idle speed control (was untouched, "Not yet started")
Full documentation in idle_control_system.md.

Computes the ISC valve duty target every 4ms: sums several flare/enrichment
terms into a target idle RPM, compares against actual RPM for an error term,
runs that error through twin RPM-band tables (table_iscv_rpm_C357/C361) to
update two running values (var_iscv_target_base, var_iscv_idle_base), adaptively learns
var_idle_trim into NV RAM once idle is stable, and finishes with a bilinear
map (table_idle_C2FE) to produce var_iscv_19D. Downstream (divide_d_by_x)
combines this with battery dead-time compensation into var_iscv_pwm, which
drive_dout1_iscv turns into a CPR1/DOUT.1 timed pulse - the same
timer-compare PWM pattern used for ignition (CPR0) and injection (CPR4/6/7/5).

Renames: var_iscv_unk_195 -> var_iscv_target_rpm, var_iscv_unk_19B ->
var_iscv_target_base (both confidently justified by tracing their sole
producers/consumers; see idle_control_system.md). Several other unk_
variables (var_iscv_ect_term/1A1/1A3/1A5/1A7/9E/E2) are understood at the "some
flare/ramp/compensation contribution" level but not renamed - see that doc's
Open Questions section for specifics worth revisiting.

**Correction to a prior-session assumption:** while adding inline comments I
initially guessed `var_flags_46.6` meant "sensor error/limp mode" (by
analogy with bit 7, which genuinely is the documented ISC sensor error flag).
Tracing bit 6's only writer (divide_d_by_x:loc_CA11) shows it clears based on
post-start timing counters, not an error condition - comments were corrected
to avoid asserting a specific meaning. Worth remembering: bit meanings within
the same flag byte are not analogous just because they're adjacent.

### divide_d_by_x (was sub_C59B)
- 16-bit unsigned software division: D = D / X
- 962 occurrences renamed throughout file
- Algorithm: normalise (count leading zeros into Y), restoring long division, de-normalise
- IDA incorrectly groups 30+ engine management chunks as "function chunks" of this function
- Returns: D = quotient, C = 1 on overflow (saturates to 0xFFFF)

### Chunk C667 — reset_vector / startup sequence
- reset_vector: hardware init (ASR timers, ASR2=0x81DE DMA RX, ASR3=0x9200 DMA TX, ports, serial flush, stack)
- clear_variables: byte-fill var_flags_40..unk_7F, word-fill var_diag_errors_4..dmarx_ign_advance_lo
- loc_C67A: software defaults (flags, counters, sensor defaults, ignition limp mode, idle trim restore)
- adc_start: enable serial RX interrupt, kick ADC phase 1, spin-wait at loc_C718 until complete, send first DMA frame
- loc_C749: 4ms main loop entry / watchdog re-entry point

### iv6_4ms_process
- Triggered by IV6 software interrupt every 4ms from int_4ms_watchdog
- Every tick: increment counters, read I/O, ISC relay health monitoring, start DMA, init_ne_on_start, sub_EBF3, alternating knock processing, speed/gear update every 344ms
- Timer sub-slots via TIMER bits after >>3:
  - Every 8ms: increment secondary counters + copy DMA TX
  - Every 16ms: clear var_schedule_flag_41.7
  - Every 32ms: clear var_schedule_flag_41.6 or bits 4+5
  - Every 64ms: clear var_schedule_flag_41.7 (separate slot)
- Renames: dmarx_iscv_duty (was dmarx_unk_242_168), var_iscv_relay_cnt (unk_AB), var_iscv_error_cnt (unk_AC)

### update_idle_timing_ramp (was sub_EBF3)
- Tiny 5-instruction function called every 4ms
- Ramps unk_15E up by 4 per call, saturated at 0xFF
- Only when var_flags_4E_copy_1D3 == 0x08 (only idle bit set)
- Feeds into calc_ign_timing_min to compute var_ign_timing_min

### calc_4ms_corrections (was sub_EA22)
Main 4ms ignition and fuel correction function. 202 references. 6 IDA chunks.

Sections:
1. Dwell: var_ign_dwell_offset = battery * RPM / 32, var_ign_dwell_min from RPM table
2. Closed loop enable: 368ms post-start, RPM>1000, speed>3kph, ECT>70C, battery>8.6V
   > **⚠ `368ms` is wrong by 16x — it is ~2.9 s** (`var_cnt_startup` 0x5C on a
   > 32 ms tick, not 4 ms). See "Counter documentation: tick rates and real
   > durations" below.
3. Idle/overrun detection via IDL signal, gear ratio, RPM slope
4. Open-loop ignition correction (var_open_loop_ign_corr) integrates toward 0x80
5. Per-cylinder RPM deviation -> var_ign_advance_trim (misfire detection)
6. Knock retard assembly -> dmatx_knock_retard
7. var_ign_advance_max ramp
8. var_ign_knock_retard_base and var_ign_cold_advance

Helper functions renamed/documented:
- decay_overrun_advance (sub_EA97): var_overrun_advance -= 9, clamp 0
- clamp_overrun_advance (sub_EAA3): return min(var_overrun_advance, 0x2B)
- calc_ign_timing_min (sub_EB57): compute var_ign_timing_min from RPM/idle/knock
- ramp_misfire_correction (sub_EC07): var_cyl_rpm_filtered += 4 when misfire active
- check_clear_speed_limiter_tps (sub_EE93): clear limiter when speed/TPS conditions met
- check_clear_speed_limiter_rev (sub_EEA8): clear limiter (rev variant)
- check_set_overrun_flag (sub_EF2C): set var_flags_4E.6 (overrun fuel cut)

Key variable renames (calc_4ms_corrections):
- unk_A3         -> var_overrun_advance
- unk_155        -> var_lambda_ign_corr
- unk_156        -> var_open_loop_ign_corr
- unk_15C        -> var_ign_corr_combined
- unk_161        -> var_cyl_rpm_delta
- unk_162        -> var_cyl_rpm_filtered
- unk_163        -> var_rpm_ne_sum3
- unk_165        -> var_rpm_ne_sum3_prev
- unk_167        -> var_rpm_div25_prev
- unk_178        -> var_cyl_proc_idx
- unk_179        -> var_ne_sum3_prev
- unk_17B        -> var_cyl_rpm_dev (4-element array)
- dmarx_unk_23C  -> dmarx_lambda_trim
- dmarx_unk_239  -> dmarx_fuel_ign_corr
- dmatx_unk_216  -> dmatx_ign_corr_cpu2
- unk_1D2        -> var_flags_4E_saved
- unk_1D4        -> var_flags_4E_temp

### Chunk CE6C — lambda closed-loop fuel trim
576 bytes. Full documentation added.

Sections:
1. ECT warmup flag: var_flags_4E.2 via hysteresis at 69/75C (opcode trick 0x8C)
2. Overrun fuel multiplier (var_overrun_fuel_mult): RPM table lookup when decel conditions met
3. Acceleration enrichment: var_accel_enrich = TPS_table * var_overrun_fuel_mult
4. Open/closed loop selection: comprehensive gate list including ISC duty, ECT, PW, battery, trim_state
5. Lambda integrator (var_lambda_integrator, 16-bit, 0x8000=stoich): integrates via step tables
6. NV trim validation: wipes nv_afr_trim_base..end if any cell out of bounds
7. NV AFR trim update: select cell by RPM/MAP zone, adjust +/-1, write to PRAM, propagate

Helper functions:
- update_lambda_avg (sub_D187): var_lambda_avg = (old+new)/2, increment trim counters
- write_rB_nv_ram: write trim B to PRAM cell at X with delta correction
- read_nv_afr_trim (sub_D1A1): read PRAM trim by PIM zone, interpolated

Key variable renames (chunk CE6C):
- word_62         -> var_lambda_integrator
- unk_11F         -> var_overrun_fuel_mult
- unk_120         -> var_accel_enrich
- unk_60          -> var_lambda_state
- unk_61          -> var_lambda_byte
- unk_64          -> var_lambda_avg
- unk_1D1         -> var_trim_state
- nv_unk_trim_86  -> nv_afr_trim_base
- nv_unk_trim_94  -> nv_afr_trim_top
- nv_unk_trim_95  -> nv_afr_trim_end
- unk_121         -> var_lambda_step
- unk_123         -> var_lambda_step_lo
- unk_124         -> var_lambda_step_hi
- var_unk_trim_67 -> var_trim_cell_idx
- var_cnt_trim_69 -> var_trim_stable_cnt
- dmarx_enrich_232/233, dmarx_warmup_enrich, dmarx_idle_enrich, dmarx_fuel_trim_231

### injector_warmup (sub_CD68) — now commented
Fires one batch injection pulse (via injectors_batch_update), gated on RPM
being past the cranking/stall band, an idle-debounce latch (var_flags_44.0), and
the throttle-closed debounce timer having settled (var_flags_46.2 clear).
Picks between an ECT-indexed table (normal case) or an RPM-indexed table
(when var_limiter_flags.0 shows an overrun fuel-cut is being recovered from
this cycle, per the caller at divide_d_by_x:loc_CAD4/loc_CADD) before scaling
the result down (divide_rD_64) and firing the injectors.

**Correction to a prior-session comment:** `var_flags_46.0` was labeled
"engine running flag" (in `injector_cold_start`'s header). Tracing its sole
writer (divide_d_by_x:loc_C93D) shows it is actually set when RPM < 200 and
cleared when RPM >= 400 (200-400 is a hysteresis band) — i.e. it's a
**"RPM low" / cranking-or-near-stall** flag, opposite polarity from what
"engine running" implies. Comments at loc_C93D/C945 and in
injector_cold_start's header/body were corrected to match. This also matters
for injector_warmup, whose first gate is the same bit.

**Not fully verified:** `table_ect_unk_C1D8`'s header byte (06h) implies 3
(x,y) pairs but 4 pairs are laid out after it in ROM — the exact table
layout/consumption by `table_ect_pair_interpolate` for this specific table
wasn't reconciled and is worth a closer look later.

**Tooling note:** `D151803-9651.asm` (and presumably other IDA-exported
`.ASM`/`.asm` files in this repo) contain stray single control bytes (0x18)
immediately before the trailing xref type-letter in `; CODE XREF: ...+Nj/p/r/w/o`
comments (e.g. `loc_CAD4` + `0x18` + `p`). These are invisible when the file
is read normally but break naive exact-string edits. When editing a line that
ends in one of these xref comments, match only up to just before the final
offset+type-letter, or avoid touching that line's trailing comment at all.

### check_limiters_active / check_limiters_active_2 (near injector_drive, ~F418)
Renamed from sub_ defaults and inline-commented (fuel-cut/limiter-flag check
helpers called from injectors_batch_update and injector_update). Not yet
given a full header-block writeup in the gold-standard style - the inline
comments explain each instruction but the overall purpose/caller contract
hasn't been folded into a subsystem doc. Worth a follow-up pass.

### Tooling: `.equ` directive support added to d8x_assembler
`asm_d8x.py`/`directive.py` had no handler for `.equ` at all - an unrecognized
directive was reported as a per-line error, but because `HandleLabel` always
ran *before* directive dispatch and unconditionally bound the label to the
current PC, the label still ended up defined (just wrong: PC instead of the
aliased variable's address). This silently broke `var_trim_state_alias` and
`unk_1CF_alias` (see "D931 fuel pulse-width calculation" above) - both
resolved to wherever they happened to sit in the RAM layout instead of
`var_flags_4E`'s real address, which then surfaced as confusing "No
instruction encoding" errors on the `setb`/`clrb`/`tbbc` lines that use them
(bit instructions require the aliased target's real direct-page address).
**This means the earlier claim that these aliases were "verified via
verify_assembly_match.py" was not actually reproducible** - fixed now by
adding a proper `HandleEqu` (binds the label to the parsed expression's
value via `SetLabel`, not PC) and teaching `asm_d8x.py`'s line handler to
withhold the normal PC-based label assignment on an `.equ` line. All 70
existing unit tests still pass, and Claude/D151803-9651.asm now both
assembles with 0 errors and matches the buildable D151803-9651.ASM with 0
real edit regions via verify_assembly_match.py - the aliasing technique is
now genuinely confirmed byte-safe.

---

### CPU1 (D151803-9651): flags-variable and unk_ variable pass

Brought CPU1 up to the standard CPU2 reached in the previous session (the
same two-part brief: every "flags" variable documented bit by bit, every
`unk_` variable either properly named or given a reference to where it is
set and read). Assembly equivalence re-verified after every edit -
`verify_assembly_match.py` reported "Total real edit regions: 0" throughout.

**Flags variables - all bits now documented.** Filled in every blank in the
pre-existing address-keyed bit templates and added templates where none
existed: `var_flags_40` (was `unk_40`), `var_schedule_flag_41`,
`var_flags_42`, `var_limiter_flags`, `var_flags_44` (was `unk_44`),
`var_ignition_flags`, `var_flags_46`, `var_flags_47` (was `unk_47`),
`var_diag_errors_5`, `var_io_input1`/`var_io_input2`,
`var_error_flags1`/`var_error_flags2`, `var_flags_4D`, `var_flags_4E`,
`var_flags_4F`, plus `var_flags_1DC` (was `unk_1DC` - a flags byte that
earlier bit-op sweeps missed entirely because it is manipulated with
whole-byte AND/OR masks rather than `setb`/`clrb`).

**Renames (18).** `unk_40`->`var_flags_40`, `unk_44`->`var_flags_44`,
`unk_47`->`var_flags_47`, `unk_1DC`->`var_flags_1DC`,
`unk_1BD`->`var_pw_loop_mode`, `unk_302`->`var_nv_trac_tps`
(+`nv_302_limits`->`nv_trac_tps_limits`), `unk_101`->`var_tps_closed_ref`,
`unk_EF`->`var_tps_closed_cnt`, `unk_FA`->`var_pim_baseline`,
`unk_11D`->`var_tps_delta_prev`, `unk_11E`->`var_tps_delta_rate`,
`unk_A6`->`var_limiter_ign_ramp`, `dmatx_unk_206`->`dmatx_inj_pw_inj1`,
`dmatx_unk_211`->`dmatx_lambda_state`, `dmatx_unk_21C`->`dmatx_pw_loop_mode`,
`dmarx_unk_243`->`dmarx_status1_169`, `dmarx_unk_245`->`dmarx_status2_16B`,
and the three ROM constant tables `unk_C2EE/C2F2/C2F7`->`table_unk_*`.

The two `dmarx_status*` names come from CPU2's side: that ROM's
`update_dmatx_status_flags` already documents both bytes as packed status
snapshots and gives the exact bit-to-source mapping, so the CPU1 receive-side
names now match across the DMA boundary.

**Reference notes (43).** Every remaining `unk_` declaration got a factual
"written by X, read by Y" note generated from the actual instruction stream
(not from the IDA xref comments), so the fallback half of the brief is
satisfied for all of them. Deliberately left named `unk_` per CLAUDE.md
rather than guessed at.

**Findings worth flagging (all corrections or dead code, not just naming):**
- **`var_schedule_flag_41`'s entire bit table was mislabeled `40.X`** - a
  copy/paste from the `unk_40` declaration above it during last session's
  `tbs` correction. The content was right, the address prefix was wrong.
  Fixed to `41.X`.
- **`var_flags_40.6` looks genuinely dead**: no `setb` exists anywhere in the
  file, only `clrb` plus non-destructive `tbbs`/`tbbc` reads. It starts clear
  and is only ever re-cleared, so every "jump if set" site never jumps -
  including `check_set_overrun_flag`'s own "init guard active: skip" gate.
- **`unk_14A` is permanently zero**: exactly one reference in the whole file
  (`sub a, unk_14A` in the rev-limiter hysteresis check) and no write site at
  all, which makes the subtract a no-op. Reads like a tunable that was
  disabled by zeroing rather than a live variable.
- **`unk_E0` is completely unreferenced** - a genuinely unused RAM byte.
- Eight more are write-only in this file (written, never read here) - either
  consumed by CPU2 over the DMA buffer or vestigial; each is marked as such.

> **⚠ Both bullets are wrong, for the same reason.** They were derived from
> per-symbol searches, and `increment_counters` advances a whole address
> RANGE from a packed `COUNTER_ARG` — none of its writes name the symbol, so
> they are invisible to that method. `unk_E0` is the last byte of
> `COUNTER_ARG(var_cnt_CD, 0x14)` and is incremented every tick (now
> `var_cnt_E0`); several of the "write-only" eight are counters whose
> explicit writes are *resets* and whose reads are elapsed-time tests. See
> "CPU1: loc_DA63 is the O2 jump-and-ramp controller" below.
- **`var_flags_4D.2` was documented wrongly** by an earlier pass as
  "acceleration enrichment... opposite direction" to `var_flags_44.2`. It is
  actually the *second* derivative of throttle position (`var_tps_delta_rate`)
  in the *same* closing direction - the pair distinguishes "closing fast"
  from "closing ever faster". Corrected.
- **`injector_cold_start`'s `var_flags_42.4` gate was mis-described** as an
  "ADC phase 1 complete" check (a guess predating the `tbs` correction). It
  is the function's own private one-shot self-lock; the real ADC-phase flag
  is bit1. Corrected at both the declaration and the use site.
- **`var_flags_44.7`**: because its `tbs` self-lock fires on the very first
  4ms tick after STA goes high, the NE-counter resync guarded behind it can
  only run on that same tick - when `var_4ms_cnt_sta` is still 0 and the 0x0C
  threshold therefore always fails. As written that resync path reads as
  unreachable. Flagged rather than asserted; ruling it out for certain needs
  confirmation that nothing else advances `var_4ms_cnt_sta` while bit7 is held.

**Still open on CPU1** (unchanged by this pass): the pending-work list below.
This pass was breadth-first over variables, so `calc_dmatx_pim`, `loc_E112`/`E363`,
`update_ign_timing_blend`'s middle blend and the second lambda-trim system are all still
untouched - several of the reference notes above point into them.

### CPU1 (D151803-9651): function Inputs/Outputs pass

Second half of the same brief - "each callable function should have inputs
and outputs section, if there are values passed in and out via registers,
otherwise it should document which variables are read and written to". Now
**145 of 150 call targets** carry one (the other 5 are two-instruction branch
stubs whose one-line comment already says everything). Purely additive: zero
deleted lines, and `verify_assembly_match.py` stayed at 0 real edit regions
throughout.

**Method.** The variable footprints were *generated from the instruction
stream*, not transcribed by hand or taken from the IDA xref comments - a
small extractor walks each function body (following its chunks), classifies
each operand as read or written per opcode form, and emits sorted
`Reads:`/`Writes:`/`Calls:` lists. Validated by running it against
`update_tps_closed_ref`, whose footprint had already been derived by hand earlier in the
session: exact match. This matters because the IDA `DATA XREF` headers are
incomplete - they show a couple of representative sites and then "...".

**Hand-written headers** for the functions where purpose needed prose rather
than a footprint: `iv6_ne_process` (the ~212-instruction crank-synchronous
process, and why it is split off from the hardware NE vector via the IRQLL.1
software interrupt), `knock_processing` (and how it differs from
`knock_mcu_update` next to it), `factory_self_test`, `check_io_inputs`, `copy_dma_tx`,
`clear_nv_ram`, plus register-level Inputs/Outputs for `deglitch_io_input`,
`write_rB_nv_ram`, `increment_counters`, `add_d_base_offset`,
`scale_d_by_a_frac` and both divide cascades. `calc_iscv` already had an
excellent SECTION 1-6 breakdown and just gained the footprint.

**Things established while writing these:**
- **`factory_self_test` is a factory/end-of-line self-test**, and its entry interlock
  (diagnostic mode AND starter AND two PORTA pins AND TRAC TPS > 0x9A) is why
  it normally returns immediately. It sets `var_flags_40.0` and then scribbles
  a walking 0..255 pattern over all of RAM (0x40-0x300) to test the chip -
  **which is what `var_flags_40.0` is for**, and explains why that one bit is
  read in dozens of otherwise unrelated places: they are checking "is my state
  currently garbage?". That closes the loop on the widest-read bit in the ROM.
- **`deglitch_io_input` is a two-sample debounce**, derived bit by bit:
  `[X] = ((N XOR C) AND T) + (N AND C)`, so a bit only moves once two
  consecutive samples agree. The `add` works as an OR because the terms are
  disjoint per bit. This is also why `var_io_input1`/`2` have no direct store
  site - they are written here through `X`.
- **`write_rB_nv_ram` maintains a per-entry check byte** at `[X+1]`
  accumulating `(old - new)`, written together with the value in one 16-bit
  store so the pair cannot be torn by an interrupt. Same value/complement
  idea as `clear_nv_ram`'s 0x6699 seed, and it is what the startup validity
  check tests before deciding to wipe NV RAM.
- **The `divide_rD_N_saturate` family does not actually saturate** - it
  performs exactly the same shifts as the plain family. The separate labels
  are a readability convention marking call sites that follow a saturating
  multiply. Noted in the header so nobody infers behavior from the name.
- `add_d_base_offset` and `inj_overrun_end_2` are further instances of the
  fall-through / shared-tail code-reuse pattern already documented for
  `set_knock_sensor_err_flag`.

---

## Previously completed (prior sessions)

### Maths/interpolation library
- table_pair_interpolate family (1D piecewise linear)
- table_rD_fixedN_interpolate cascade, table_rD_clamp
- table_advance_y_to_entry (sub_C459), interp_y_pair (sub_C45C)
- 2D map: map_rD_rX_interpolate (bilinear)
- Divide: divide_rD_N, divide_rD_N_signed, divide_rD_N_saturate
- clamp_rD_FF, clamp_rB, clamp_rD
- Multiply: mult_rDrX, mult_rDrX_saturate, mult_rBrX2, mult_rBrX, mult_rArX
- scale_d_by_a_frac (sub_C539), signed_proportional_update (sub_C56D)

### NE interrupt & RPM (int_vector_e_ne, calc_rpm)
- 24 NE pulses/rev. ne_count bits 3..0=position(0..5), bits 7..4=cylinder(0x00/10/20/30)
- G2 sync at 0x35, G1 sync at 0x15. Ring buffer var_ne_0/1/2
- var_ne_sum3 = 3 pulse periods = 45 degrees
- RPM = 1,875,000/var_ne_sum3. var_rpm_x_5p12 = RPM*5.12. var_rpm_div_25 = RPM/25

### Knock sensor system (knock_mcu_update, knock_processing, knock_retard_decay)
Full documentation in knock_sensor_system.md
- knock_mcu_update: bit-banged PORTB protocol, position dispatch, 3-bit knock level decode
- Positions 0/1: read knock data bits. Position 2: decode via 3xshr+rorc
- V clear=knock, V+C set=no knock, V+C clear=borderline
- knock_retard_decay: -2 per 4ms, resets nv_table_knock_info to 0x9A9A on error
  > **⚠ The rate is -2 per 256 ms.** The function is *called* every 4 ms but
  > only acts once `var_cnt_knock_decay` reaches 0x40.
- Per-cylinder retard in nv_table_knock_info[3] (PRAM)

Key renames:
- var_knock_unk_1B3 -> var_knock_retard
- var_knock_unk_1B8 -> var_knock_event_cnt
- var_knock_unk_1B9 -> var_knock_retard_prev
- var_knock_unk_1BA -> var_knock_retard_max
- var_knock_unk_1BB -> var_knock_retard_prev2
- var_knock_unk_1BC -> var_knock_cyl_idx
- dmarx_knock_unk_23A_160 -> dmarx_knock_retard_cpu2
- table_knock_C395 -> table_knock_retard_step
- table_knock_rpm_C39B -> table_knock_rpm_bands
- sub_F6C5 -> knock_retard_decay

### ADC system (int_vector_1_serial_rx + 14 handlers)
Full documentation in adc_system.md

Phase 1: sequential scan commands 0x00-0x0D (14 channels)
Phase 2: 8-slot schedule via table_adc_ch_normal or table_adc_ch_trac
- slot 0: SKIP, slot 1: O2 heater/battery, slot 2: LOW-PRI, slot 3: DIAG
- slot 4: SKIP, slot 5: TRAC-TPS, slot 6: TPS, slot 7: DIAG
Low-pri groups (indexed by adc_idx>>3): ECT, THAM/THA, Battery, ISCV channels

Handler renames:
- adc_handler_unk_1CB -> adc_handler_iscv_pos
- adc_handler_unk_1CC -> adc_handler_iscv_fb
- adc_handler_unk_1CD -> adc_handler_iscv_3
- adc_handler_unk_1CE -> adc_handler_iscv_4

### Ignition system (int_vector_9_ignition + iv6_ne_process + helpers)
Full documentation in ignition_system.md

- CPR0 compare register fires int_vector_9_ignition to toggle DOUT.0 (coil)
- DOUT.0=0: coil charging, DOUT.0=1: spark fired
- 65ms emergency fixed dwell (CPR0 += 16250) when no pending on-time
- Timing units: ~0.5 deg/count, 0x2B = 0 BTDC reference
- ignition_timing_to_cpr (sub_F263): degrees -> CPR units via ne_sum3/45

Key renames:
- sub_F229 -> ignition_schedule_off
- sub_F240 -> ignition_schedule_on
- sub_F263 -> ignition_timing_to_cpr

### Injector system
- table_injector_control: 3-row [LDOUT bit, LDOUT mask, CPRn] for 4 injectors
  DOUT.4/6/7/5 and CPR4/6/7/5 (injectors 1-4)
- injector_drive: 52us minimum, battery dead-time, accumulated injection, 180deg max
- injectors_batch_update: all 4 simultaneously (cold start, throttle pump, overrun)
- injector_cold_start: ECT/THA temperature gates, 5ms vs 10ms pulse
- async_throttle_inject: TPS delta>=14, RPM<4000, ECT-based pump shot/32
- calc_inj_phase_lead (sub_F375): NE advance count = 34 - f(PW*RPM)
  table_inj_phase_trim (sub_F375): 4 entries all 0x0D

---

## Naming status (both MR2 ROMs)

**Every callable in both ROMs is now properly named.** Measured, not asserted:

| ROM | call targets | still `sub_`/`loc_` |
|---|---|---|
| CPU1 D151803-9651 | 150 | **0** |
| CPU2 D151803-9661 | 56 | **0** |

The last 22 on CPU1 were cleared in one pass. Most were small helpers whose
behaviour was obvious once read - `sub_CB00` -> `decay_lambda_state`,
`sub_C91A` -> `calc_rpm_delta`, `sub_E843` -> `scale_by_nv_trim_o2`,
`sub_E435` -> `update_crank_cnt` (plus `unk_9F` -> `var_crank_cnt`),
`sub_E454` -> `apply_enrich_and_trims`, and so on.

Two are named but only PARTIALLY traced, and their headers say so plainly
rather than implying more than was established:
- `update_cyl_rpm_dev` (was `loc_EDCB`) - the per-cylinder crank-speed
  deviation measurement at its head is confirmed; the tail that folds that
  roughness figure into an ignition correction is not.
- `update_diag_obd` (was `loc_DD69`) - the ISC self-check at its head is
  confirmed; the rest is characterised by variable footprint only.

Note on scope: the ~1,400 remaining `loc_XXXX` labels are ordinary
in-function BRANCH targets, not callables. Even the gold-standard
`knock_mcu_update.ASM` has those, and renaming them is not a goal - the
metric that matters is call targets.

**Metric correction.** Earlier entries reported "60", then "52", then "45"
`unk_` variables on CPU1 and 13 on CPU2. Those numbers were **too high**: the
counting regex scanned the whole file, so it also matched old names quoted
inside COMMENT PROSE - e.g. `unk_1A9` appears only in text describing the
already-renamed `var_iscv_unk_1A9`. Counting only symbols that appear in
actual code (comments stripped) gives the true figures:

| | real `unk_` symbols in code |
|---|---|
| CPU1 | **18** |
| CPU2 | **6** |

Of those, a good share are deliberately left: the ramp-limiter cluster
(`unk_1C0/1C2/1C4/1C6/1C8`) has no single fixed identity by design, `unk_1CF`
is the short-lived alias, `rom_start` (was `unk_C000`) is the ROM base and the checksum self test's start address, not signature bytes, `unk_7F` is a
RAM-region boundary sentinel, `unk_1C`/`unk_1D` are reserved-range hardware
registers, and `unk_223` is factory-self-test scratch. Each says so at its
declaration. Every one carries
either a full explanation or a factual "written by X, read by Y" note; they
are unnamed because their purpose is genuinely unestablished, not because
nobody looked.

### `unk_` pass: the eight most-referenced on CPU1

| was | now | basis |
|---|---|---|
| `var_ign_blend_out` | `var_ign_blend_out` | update_ign_timing_blend's signed output; feeds PW stage 3 and an ISC gate |
| `var_ign_blend_accum` | `var_ign_blend_accum` | the signed accumulator in that blend; its sign selects table_rpm_C168/C172 |
| `var_fuelcut_recovery_cnt` | `var_fuelcut_recovery_cnt` | 0..2 counter; reset while fuel cut active, gates a +0x01F4 bump for ~2 ticks after it releases |
| `var_cnt_187` | `var_cnt_187` | 16-bit saturating counter with an accept-window of [3, 0x131); what it counts is still unknown |
| `var_asr0n_shadow_1DD` | `var_asr0n_shadow_1DD` | **CPU1's ASR0N write-shadow** - see below |
| `var_flags_4F_copy2` | `var_flags_4F_copy2` | save/restore slot for var_flags_4F, parallel to var_flags_4E_copy2 |
| `var_inj_pw_unk_1CA` | `var_inj_pw_unk_1CA` | intermediate on the injector-PW path; domain certain, quantity not |
| `var_cnt_sta_active` | `var_cnt_sta_active` | starter-engaged tick counter; >0x1F (~124ms) debounces the STA fault |

> **⚠ `~124ms` is wrong by 16x — it is ~2.0 s.** This counter is in the
> 64 ms block, not the 4 ms one. See "Counter documentation: tick rates and
> real durations" below.

**`var_asr0n_shadow_1DD` is the notable one.** CPU1 maintains an ASR0N write
shadow using the identical idiom to CPU2's `var_asr0n_shadow_126`, for the
identical reason: ASR0 write configures DMA while ASR0 read returns the
latched I/O-transition timer value, so the register cannot be
read-modify-written. Nobody had connected this CPU1 variable to that
mechanism - it was found by recognising the shadow idiom once the hardware
asymmetry was known. Worth remembering that a fact learned about one CPU is
worth re-scanning the other for.

`var_cnt_sta_active` is also a reminder of the `increment_counters` blind
spot: it appears only ever CLEARED in this file, because its increments come
from the `COUNTER_ARG(var_cnt_E1, 7)` range write.

### `unk_` pass 2: the calc_iscv flare/ramp cluster

`calc_iscv`'s header had long said its intermediate terms were "understood at
the level of 'a flare/ramp/compensation contribution combined additively into
the target' but not fully distinguished from one another". Seven of them are
now distinguished:

| was | now | what it is |
|---|---|---|
| `unk_1A5` | `var_rpm_smoothed` | first-order LP on RPM, moving 1/4 toward actual each call |
| `unk_1A3` | `var_iscv_rpm_droop` | (smoothed - actual) RPM, doubled and saturated at 0x400 - the engine bogging at idle |
| `unk_1A0` | `var_iscv_ect_term` | ECT-derived additive contribution |
| `unk_1A1` | `var_iscv_idle_base` | idle base value, default 0x08A4; only recomputed at genuine idle |
| `unk_1A7` | `var_iscv_diag_term` | diagnostic-linked term from Section 1 |
| `unk_E2` | `var_cnt_idle_dwell` | idle-settled dwell counter |
| `unk_9E` | `var_idle_trim_flags` | the idle-trim gate flags |

Two of these are worth calling out.

**`var_rpm_smoothed` + `var_iscv_rpm_droop` are a matched pair**, and the
same shape as `calc_dmatx_pim`'s filter pair: a smoothed reference, and the
gap between it and the live signal used as the control input. Here the gap
means "RPM is sagging below where it should be" - an idle bog detector,
gated to genuine idle by road speed < 2 and an RPM band.

**`var_idle_trim_flags` was invisible to every previous bit-op sweep**
because it is manipulated with whole-byte `or`/`and` masks rather than
`setb`/`clrb` - exactly like `var_flags_1DC`. Its bit 0 is set while
diagnostic mode is active and cleared once `var_cnt_idle_dwell` shows idle
settled for ~9.8s, which is the gate on idle-trim learning that
`calc_iscv`'s header had guessed at. `var_cnt_idle_dwell` is itself another
`increment_counters` case - it appears only ever CLEARED here.

### Declaration comments: measured coverage, and the high-value gap

Jon noticed many variables carry no comment at all. Measured: **~55% of the
425 variable declarations in CPU1 and ~56% of CPU2's 218** have nothing
beyond IDA's xref boilerplate.

That number needs reading carefully, though - most of the bare ones are
**self-documenting by name** (`var_cnt4ms_A3`, `var_cnt8ms_B0`, and dozens
like them; the name already says "a 4ms counter at 0xA3"). Writing prose for
those would add length without adding knowledge.

The gap that actually matters is variables where **the name does not convey
units, scaling or polarity** - precisely what made `var_pim2` a problem
earlier in this session. Those are now annotated from facts already
established in `adc_system.md` and this session's trim work, so a reader of
the disassembly no longer has to know the docs exist:

- **`var_tha` / `var_tham` are INVERTED** - the NTC gives high voltage when
  cold and the handler stores `B XOR 0xFF`, so in these variables HIGH =
  HOT. Every threshold compare against them has to be read that way. This is
  the same shape of trap as the MAP scaling.
- **`var_adc_battery` is inversely related to voltage** - 13.92V is 0x1E,
  16.40V is 0x11, so a LOWER byte means a HIGHER voltage.
- **`var_tps` is forced to 0x0000 on sensor fault**, so zero means FAULT and
  not closed throttle.
- **`var_lambda_avg` is not independent of `var_lambda_integrator`** - it
  tracks its high byte, which the matching 0x1A/0xE6 vs 0x1A00/0xE600 clamp
  pairs give away.
- **`var_rpm_delta` uses 0x80 as zero**, not 0.
- `var_temp_w` carries no meaning across calls - always find the writer in
  the same routine.

Remaining bare declarations are mostly named counters and scratch where the
name is the documentation. Worth revisiting opportunistically rather than as
a sweep.

### `unk_` pass 4: the MR2 tail is done

CPU1 was down to **18** at the time of this entry. A later pass took that to
**7** - see the revision below; the table as written then was:

| kept as `unk_` | why |
|---|---|
| `unk_1C0/1C2/1C4/1C6/1C8` | the ramp-limiter cluster - no single fixed identity by design |
| `unk_1CF` | the short-lived alias |
| `unk_C000` | ROM signature bytes |
| `unk_7F` | RAM-region boundary sentinel |
| `unk_1C`, `unk_1D` | reserved-range hardware registers |
| `unk_223` | factory-self-test scratch |
| `unk_14A` | permanently zero - a disabled rev-limiter offset |
| `unk_100`, `unk_145`, `unk_1AF`, `unk_E3`, `unk_FC`, `damrx_unk_244` | single-site, write-only or read-only; noted as such |

> **Revision - 11 of those 18 have since been resolved, and several of the
> reasons above were wrong rather than merely incomplete.**
>
> | then | now | what changed |
> |---|---|---|
> | `unk_1C2` | `var_pw_ramp_ratio` | every site agrees on the role; "no fixed identity by design" was true of only two of the five |
> | `unk_1C4` | `var_fuel_trim_slow` | carries a complete long-term-trim control law |
> | `unk_1C8` | `var_pw_ramp_ceiling` | only ever used as an upper bound |
> | `unk_C000` | `rom_start` | NOT signature bytes - it is the ROM base and the checksum loop's start address |
> | `unk_7F` | `clear_vars_end` | a genuine address: the last byte `clear_variables` zeroes |
> | `unk_1C`, `unk_1D` | `REG_1C`, `REG_1D` | hardware registers, so `unk_` put them in the wrong category entirely |
> | `unk_223` | `dmatx_selftest_code1` | not scratch - it is byte 23h of the DMA transmit block, sent every 4 ms and dropped at the far end |
> | `unk_E3` | `var_cnt_E3` | the misclassification flagged below; it is a counter, and this repo spells that `var_cnt_<addr>` |
> | `unk_100` | *label removed* | never a variable: IDA symbolised the immediate `0100h`, which is the checksum loop's word COUNT |
> | `damrx_unk_244` | `dmarx_unk_244` | typo |
>
> Still `unk_`, all deliberate: `unk_1C0`, `unk_1C6` (genuinely multi-role
> scratch), `unk_1CF` (the alias), `unk_14A` (permanently zero), and
> `unk_145`, `unk_1AF`, `unk_FC` (single-site, no named reader).
>
> One reason recurred across the last group and is worth stating once:
> "no write site found" meant *no site naming the symbol*. `clear_variables`'
> second loop zeroes `00A0h..0247h` with `st d, [y]` in 2-byte steps and
> covers all of them without naming anything, so a per-symbol search cannot
> see it - and a reader could hide the same way.

> **⚠ `unk_E3` is misclassified here** — it is a counter in an
> `increment_counters` range, so its explicit write is a reset, not its only
> access. Same blind spot as the `unk_E0` claim annotated above.

Named this pass: `var_g1g2_err_cnt`, `var_knock_retard_latch`,
`var_flags_4F_copy3`/`_copy4`, `var_iscv_idle_upd_cnt`, `var_ign_rpm_term`,
`var_ign_min_cand`, `var_knock_gate_168`, `var_o2_heater_unk_185`.

**A second permanently-zero gate found.** `var_knock_gate_168` is only ever
CLEARED - two sites, no setter - so `ld b, .. / bne` at `loc_F5F4` never
branches and control always reaches the `var_knock_retard_max` comparison.
Given three earlier wrong "dead" calls in this effort, this one was checked
properly before being claimed: 0x168 lies outside every `COUNTER_ARG` range
(all end by 0x0EE) **and** no pointer constant in the ROM bases an array
within reach of it. It reads as a knock path disabled by zeroing rather than
removed - the same shape as `unk_14A` in the rev limiter.

Also worth noting: `var_flags_4F` now has **four** save slots
(`_copy2/_copy3/_copy4` plus `var_flags_4F_saved`). The DC77/DCB5 diagnostic
phase juggles several snapshots of that one byte, which is why so many
copies of it exist and why they had looked like unrelated variables.

### Counter documentation: tick rates and real durations

Jon pointed out the counters carry generic address-based names and no
documentation. 65 of them are now annotated with their **tick source, real
rate, and every threshold they are compared against converted to real time**.

The rate is not obvious from any counter's own declaration, because
`increment_counters` advances a whole address RANGE and the rate comes from
*which dispatch slot calls it*:

| block | rate | called from |
|---|---|---|
| `var_4m_cnt_AD` +0x19, `var_cnt_C7` +6 | **4 ms** | `iv6_4ms_process` |
| `var_cnt_CD` +0x14, `var_cnt_EA` +5, `var_trim_stable_cnt` +2 | **32 ms** | `loc_D1DD`, gated on `var_schedule_flag_41.6` |
| `var_cnt_E1` +7 | **64 ms** | `bg_64ms_dispatch`, gated on bit 7 |
| `var_cnt_E9` +1 | **16.4 s** | same, but behind the 256x `var_64ms_prescale` |

**CORRECTION this produced.** Two durations published earlier in this session
were wrong by 16x, because I assumed the 0xE1-0xE7 block ticked at 4 ms when
it is in the **64 ms** slot:

- `var_cnt_idle_dwell`'s 0x99 threshold is **~9.8 s**, not ~612 ms. The
  idle-trim learn needs idle stable for ten seconds, not half a second -
  a materially different picture of how that gate behaves.
- `var_cnt_sta_active`'s 0x1F threshold is **~2.0 s**, not ~124 ms.

Both fixed in the disassembly and in `idle_control_system.md`.

Some of the resulting figures are worth knowing on their own: `var_cnt_startup`
is compared at 0x0F/0x1F/0x3D/0x5C/0x7A = 480 ms, 1.0 s, 2.0 s, 2.9 s and
3.9 s after start; `var_cnt_E9`'s 0x17/0x26/0x99 work out to 6.3, 10.4 and
41.8 minutes, which is what that two-stage prescaler exists to reach.

### Counter PURPOSE pass (follows the rate/threshold pass above)

Jon's follow-up was the right challenge: documenting a counter's *rate* is
not the same as saying what it is *for*. The rate pass left 52 counters still
purely address-named with no stated purpose. **60 of 85 now have a meaningful
name or an explicit PURPOSE note**; 25 remain.

Method: for each counter, find where it is CLEARED (which gives "counting
since what") and what its threshold comparison GATES (which gives the
consequence). Those two together are the purpose.

Renamed where the purpose is crisp:

| was | now | what it gates |
|---|---|---|
| `var_cnt_CB` | `var_cnt_knock_decay` | retard bleeds 2 counts per 256ms |
| `var_cnt_EE` | `var_cnt_lambda_stuck` | 2.9s -> `var_error_flags2.6` |
| `var_cnt_ED` | `var_cnt_o2_heater_dwell` | 320ms settle before the heater check |
| `var_cnt_D8` | `var_cnt_cyl_rough_dwell` | 2.9s before roughness is trusted |
| `var_cnt_D5` | `var_cnt_trim_settle` | 2.0s before closed-loop trim learning |
| `var_cnt_D3` | `var_cnt_closed_loop_dwell` | ~1s of open loop after a reset |
| `var_cnt_DB` | `var_cnt_iscv_table_dwell` | 2.9s switches ISC RPM table C357->C361 |
| `var_cnt_DD` | `var_cnt_idle_trim_dwell` | 2.9s, restarted by any disturbance |
| `var_4ms_cnt_B8` | `var_cnt_startup_grace` | 196ms -> `var_ignition_flags.6` |

Purpose notes added without renaming where the consequence is real but not
crisp enough to name: `var_cnt_CF`, `D2`, `D7`, `DC`, `EA`, `C7`, `C8`, `CC`,
`DE`, `E1`, `4ms_cnt_AF`, `B1`, `B5`, `B6`/`B7`, `C4`, `ne_C2`.

**One that is not a counter at all.** `var_cnt_DA` sits inside
`COUNTER_ARG(var_cnt_CD, 0x14)` so it is auto-incremented, but it is also
explicitly OVERWRITTEN with computed values beside `var_cyl_rpm_filtered`.
The increments are just a floor between those writes - it holds a value, not
an elapsed time, and its name is misleading. Flagged at its declaration.

Some purposes are worth knowing on their own: `var_cnt_knock_decay` shows
knock retard bleeds off at a fixed 2 counts per 256ms no matter how often
`knock_retard_decay` is called; `var_4ms_cnt_ne_C2` is a 252ms NE-signal
timeout driving the sync-error and IGF-reset paths; and `var_cnt_CC` paces
the knock-MCU strobe on PORTB.2 rather than measuring anything about the
engine.

### What "done" actually means here - a calibration

Several entries above say the MR2 pair is "complete". That claim is about
**naming and structure**, and it is easy to read as more than it is. Measured
on CPU1:

| metric | value |
|---|---|
| call targets with a meaningful name | **150 / 150** |
| `unk_` variables outstanding | **7**, all deliberate (was 18 - see the revision in `unk_` pass 4) |
| counters with a stated purpose | **60 / 85** |
| instruction lines with an explanatory comment nearby | **38%** |
| instructions in blocks with *no* header prose and *no* meaningful inline comments | **48%** |
| explicit "not traced / not established" admissions in the file | **58** |

So **yes, there is still untraced code** - about half the individual basic
blocks have never been walked line by line. What is *not* true is that any
large region is dark: the biggest such block is 29 instructions
(`bg_ne_process_F2D2`), and they are all small branch targets sitting inside
functions that do have headers.

The accurate summary is: **the architecture and the interfaces are
understood; roughly half the basic blocks are not.** Every subsystem's
control flow, every variable's role, and every function's boundary and
footprint are established. What remains is the interior arithmetic of
individual blocks - the kind of detail that matters when changing behaviour,
not when understanding it.

Where the remaining dark blocks cluster: `bg_ne_process_F2D2`, `loc_CE8C`,
`loc_ED91`, `loc_F933`, `loc_EA2D`, `loc_E47B`, `loc_E328`, `loc_D8D8`,
`loc_CFC9` - each 20-29 instructions. The 25 counters still lacking a stated
purpose mostly gate into exactly these blocks, which is why they resisted the
purpose pass.

### Dark-block pass: the eight largest are now documented

Following the calibration above, the largest unexplained basic blocks have
headers. Coverage moved from **48% to 46%** of instructions in
no-header/no-inline regions - a small number, because these blocks are small;
the point is that the *biggest* unexplained ones are gone and several turned
out to matter.

| block | what it turned out to be |
|---|---|
| `bg_ne_process_F2D2` | the **sequential injection dispatcher** - fires one injector per crank event in strict rotation via `var_inj_active & 3`, not by cylinder identity |
| `loc_ED91` | **misfire detection** - sums `var_cyl_rough_cnt`, divides by 4, and compares ONE cylinder (offset two firing events) against that mean |
| `loc_EA2D` | the **ignition dwell calculation** at the head of `calc_4ms_corrections` |
| `loc_CE8C` | the **overrun fuel-cut** entry-condition chain |
| `loc_CFC9` | **lambda step selection** - rich and lean read different halves of the step table |
| `loc_D8D8` | `calc_iscv`'s **final summation**, weighting terms by shifts |
| `loc_E328` | `factory_self_test`'s **sensor-select ladder** |
| `loc_F933` | `copy_dma_tx`'s marshalling body (covered by that function's header) |

**Two are worth calling out.** `loc_ED91` compares a cylinder against the
*mean* of all four rather than a fixed threshold, which makes misfire
detection self-calibrating - it finds one bad cylinder, not a generally rough
engine. And `loc_EA2D` shows dwell is compensated for **both** battery
voltage and RPM, which is the expected shape once you remember
`var_adc_battery` runs inversely to voltage.

**Tables named as a side effect:** `table_dwell_battery`, `table_dwell_rpm`,
`table_dwell_min_rpm`, `table_lambda_step`.

**A note on the metric.** The "instruction lines with an explanatory comment
nearby" figure did not move (38% before and after) because it only counts
comments within three lines of an instruction, and this pass added *header*
prose. The metric measures inline density, not understanding. The
no-header/no-inline region figure is the better one, and that is what moved.

### Dark-block pass 2

Seven more blocks documented; no-header/no-inline coverage **48% -> 46% ->
44%**. The largest remaining are now all 15-17 instructions, so the tail is
genuinely flattening.

| block | what it is |
|---|---|
| `loc_E47B` | **the fuel trim application** - annotated INLINE, not just headed, since it is the single most important block in the PW chain |
| `loc_E3D9` | **battery compensation on injector PW** - names `table_inj_battery_comp` |
| `loc_F661` | per-cylinder knock retard increment, `table_knock_retard_inc` indexed by cylinder, clamped at 0xAB |
| `loc_F1A1` | RPM-scaled cap on requested ignition advance |
| `loc_E9C8` | the blend's endpoint interpolation - values below 0x20 snap to an endpoint, above it they interpolate |
| `loc_E067` | diagnostic-code eligibility chain |
| `loc_D4F4` | commits the ISC startup flare, then a warm/stationary/steady-RPM gate on `var_flags_4E.4` |

**Two things worth knowing from this pass.**

`loc_E067`'s eligibility chain uses whole-byte **equality** tests on
`var_flags_4E_copy_2` and `var_error_flags_6D`, not bit tests - so any other
flag set in those bytes silently suppresses the diagnostic code. Useful if an
expected code never appears.

`loc_E3D9` is the injector-side counterpart of the dwell compensation found
last pass: both correct for battery voltage, and both index a table with
`var_adc_battery`, which runs INVERSELY to voltage. A weaker supply opens the
injector more slowly and charges the coil more slowly, so both get longer.

Tables named: `table_inj_battery_comp` (adds to the four named last pass).

### Dark-block pass 3

Eight more blocks; coverage **44% -> 42%**. Largest remaining is now 15
instructions, so this is well into diminishing returns as a bulk exercise -
but the findings are still substantive.

| block | what it is |
|---|---|
| `loc_F57C` | **knock retard step selection** |
| `loc_CECD` | **acceleration enrichment** |
| `loc_F1E7` | multi-pulse ignition scheduling |
| `loc_EC62` | a PIM-blended pair of lookups |
| `loc_DFD4` | the diagnostic-code blink state machine |
| `loc_DEC1` | entry gate for the lambda-stuck check |
| `loc_DA17` | rate-limited blend entry in the D931 fuel chunk |
| `loc_EB0B` | gear-dependent correction |

**Three worth knowing.**

`loc_F57C` shows knock response is **front-loaded**: the base step from
`table_knock_retard_step` is DOUBLED while `var_knock_event_cnt` is low and
used as-is once it exceeds 4. The first sign of knock gets the biggest
retard; repeated events trim progressively more finely.

`loc_CECD` shows acceleration enrichment is a **decaying pulse**, not an
offset: `table_accel_enrich_tps(var_tps) * var_overrun_fuel_mult`, with the
multiplier reduced by 0x13 every pass. It also consumes `var_flags_1DC` bit 1
under `di`/`ei` using the exact-value test (`== 0x02`) described at that
variable's declaration - a rare confirmation of that handshake in use.

`loc_F1E7` divides the NE interval into **thirds** (two `div d,#03h` with an
`xch` between the halves) to get finer angular resolution than the
24-pulse-per-revolution NE signal provides on its own.

Tables named: `table_gear_correction`, `table_accel_enrich_tps` (bringing
this cluster's total to seven).

### Table pass

Jon's point that the tables are mostly unnamed and undocumented. **39 of 79
now carry a description**, and nine got real names:

| was | now |
|---|---|
| `table_C2E2` | `table_ect_corr_160` |
| `table_ect_C376` | `table_ect_corr_194` |
| `table_knock_unk_C2D4` | `table_idle_ramp_from_knock` |
| `table_pim_unk_C154` | `table_pim_blend_seed` |
| `table_rpm_C168` / `C172` | `table_ign_rpm_pos` / `table_ign_rpm_neg` |
| `table_rpm_unk_C209` | `table_overrun_fuel_mult` |
| `table_unk_C2F7` | `table_overrun_advance` |
| `table_unk_C2F2` | `table_ign_corr_rpm` |

plus `table_dwell_battery`, `table_dwell_rpm`, `table_dwell_min_rpm`,
`table_lambda_step`, `table_inj_battery_comp`, `table_gear_correction` and
`table_accel_enrich_tps` from the dark-block passes - sixteen in total.

`table_pim_blend_seed` is the nicest of them: it is what
`update_ign_timing_blend`'s init path seeds all three delay-line stages
with, so it sets the point the blend converges from after every reset.
`table_ign_rpm_pos`/`neg` are a pair selected by the SIGN of
`var_ign_blend_accum`, which is why they had looked like two unrelated RPM
tables.

**Method, and a heuristic bug worth recording.** The mechanical facts about a
table are what indexes it and where the result lands, both derivable from
the call site. My first generated pass got 53 tables but several were WRONG,
because it picked the nearest variable load rather than the one matching the
interpolator's register convention - `table_ign_rpm_pos` came out "indexed by
var_ign_blend_accum", which is the selector, not the index. A second attempt
still mis-read `table_accel_enrich_tps` because its search window ran past
the `jsr` and caught a later load.

Fixed by (a) requiring the load register to match the interpolator family
(`table_rD_*` wants `ld d`, `rB` wants `ld b`, `rA` wants `ld a`) and
(b) bounding the search strictly between the pointer load and the `jsr`.
That yields **28 accurate** annotations rather than 53 partly-wrong ones.

That is the third heuristic of mine this session to produce confident-looking
wrong output - after the `DATA XREF:.*` comment-stripper and the
prose-matching `unk_` counter. The pattern is consistent: **generated
analysis is reliable for positive structural facts and unreliable the moment
it has to pick between candidates.** Spot-check anything of the latter kind
against a case whose answer is already known.

### Table pass complete: 91 of 91 data blocks described

Every table, map and data block in CPU1 now carries a description. The
mechanical call-site analysis only reached about a third of them; the rest
needed three other routes:

**1. The ECT family resolves by construction.** `table_ect_pair_interpolate`,
`table_ect_fixed4_interpolate` and `table_ect_fixed_32_interpolate` all load
`var_ect` *themselves*, so no index appears at any call site - which is
exactly why the call-site scan found nothing for eleven ECT tables. They are
ECT-indexed by definition.

**2. Several were already understood elsewhere.** `table_inj_pw_adj_C25B`/
`C25F` are documented in the pulse-width chain, `table_iscv_rpm_C357`/`C361`
in the counter pass, the `table_adc_*` family in `adc_system.md`, the knock
tables in `knock_sensor_system.md`. The knowledge existed; it just was not on
the declaration where a reader of the disassembly would find it.

**3. Four are not independent tables at all.** `table_rpm_unk_C242`,
`byte_C31F` and `byte_E107` have no `#reference` anywhere - they are
continuations of the block above, reached by running off its end.
`byte_E107` in particular is part of the `table_diag` records, which
`check_diag_flags` walks in 3-byte steps straight through the label. And
`word_FFDC` is loaded as an immediate value, not read as a table at all.
Naming those as separate tables was always misleading.

Ten remain honestly marked "purpose not established" - `table_unk_C284`/
`C2A6`/`C2B7`/`C2DB` and the `table_rpm_unk_C1E1`/`C231`/`C23D` group - each
with its index and structure recorded even where the meaning is not.

Useful specifics that fell out: `table_rpm_unk_C231`/`C23D` are a low-load /
high-load PAIR selected against a `var_pim2` threshold of 0x39;
`table_rpm_unk_C1E1`'s result is compared against `var_pim2`, making it an
RPM-varying boost threshold; and `table_knock_retard_step` is reached as
`table-1` plus the knock level, so level 0 is not a valid entry.

### CPU2 brought up to CPU1's standard

The table and counter passes applied to the other MCU:

| | before | after |
|---|---|---|
| data blocks described | 4 / 50 | **49 / 49** |
| counters described | 7 / 37 | **36 / 37** |

CPU2's counter names already encode their rate (`var_cnt4ms_*`,
`var_cnt8ms_*`, `var_cnt16ms_B1`, `var_cnt32ms_B2`, `var_cnt64ms_BC`), so
the work was thresholds-to-real-time plus the two blocks whose rate is not
in the name:

- **`var_cnt_C1`** advances when `var_cnt8ms_B0` hits 0x7A and is cleared -
  122 x 8ms, so a **~976ms** tier.
- **`var_cnt_C0`** advances when `var_cnt_BF` wraps to 1 - a 256x prescaler
  on the 64ms block, so **~16.4s**.

**That second one is the same two-stage arrangement CPU1 uses** with
`var_64ms_prescale` driving `var_cnt_E9`. Both MCUs reach their slowest
timebase by prescaling the 64ms slot by 256, which is a nice confirmation
that the two ROMs share design conventions and not just a protocol.

**Cross-CPU links the table pass made explicit** - each was previously
documented from one side only:

| CPU2 table | produces | consumed by CPU1 as |
|---|---|---|
| `table_C360_rpm` x `table_C370_ect` / 64 | `dmatx_unk_167` | `scale_by_dmarx_167` |
| `table_C376_rpm` | `dmatx_iscv_duty` | the ISC relay health monitor |
| `map_max_knock_retard_C546` | `var_max_retard_unk` | `dmatx_max_retard_161` |
| `table_ign_rpm1` / `2` | the two fallback timings | `update_ign_timing_blend`'s clamp path |
| `table_C393` x `dmarx_nv_trim_o2` | `var_enrichment_unk_100` | **where CPU1's O2-learned NV trim is spent** |

That last row closes a loop from several passes back: CPU1 learns that trim
very slowly under cruise, sends it across, and CPU2 spends it scaling
warm-up enrichment. Both ends now say so.

### CPU2 sensor/DMA variables: the receive side now states its own units

The `dmarx_*` variables were the sharpest remaining gap. They ARE CPU1's
sensor values arriving over the link, and CPU1's declarations had by this
point acquired full scaling and polarity notes - but CPU2's copies carried
none of it. Anyone reading CPU2 alone saw `dmarx_tha` with no hint that it is
inverted.

Those facts are now stated on the receive side too:

| variable | the trap |
|---|---|
| `dmarx_tha`, `dmarx_tham`, `dmarx_ect` | **INVERTED** - stored as `B XOR 0xFF`, so HIGH = HOT |
| `dmarx_battery` | **inverse to voltage** - 13.92V is 0x1E, 16.40V is 0x11 |
| `dmarx_pim2` | **absolute**, zero at hard vacuum, not at atmospheric |
| `dmarx_tps` | zero means **sensor fault**, not closed throttle |

**`dmarx_pim` vs `dmarx_pim2` is worth separating explicitly**, because the
names give no clue: `dmarx_pim2` is the raw measured pressure, while
`dmarx_pim` is `calc_dmatx_pim`'s **transient-compensated** output - raw plus
a lead/lag correction that anticipates manifold filling, so it *leads* the
raw value on tip-in. Using the wrong one would be a subtle fuelling error.

Variable coverage now: **CPU1 73%, CPU2 68%**. The remainder is dominated by
names that already document themselves.

---

## Pending work (next targets)

Split by which CPU/ROM each item belongs to - CPU1 (D151803-9651) and
CPU2 (D151803-9661) are physically separate chips with separate address
spaces; addresses/chunk names below are only meaningful within their own
ROM.

### CPU1 (D151803-9651)

**Functions renamed but not commented:** RESOLVED - `calc_ign_timing_min`
and `check_limiters_active`/`_2` both have header blocks as of the
Inputs/Outputs pass above, along with 143 other call targets. Note this is
header/footprint coverage, not a deep trace: `calc_ign_timing_min`'s header
records what it reads and writes, but the meaning of its `var_flags_4E.3`
entry gate is still unestablished (see that bit's declaration comment).

**Not yet started:**
- **RESOLVED: sub_E551 is `calc_dmatx_pim`** - manifold-pressure transient
  compensation, NOT the "knock/boost limiting calculation" this entry
  previously guessed. Full writeup now lives in the function's own header
  and in fuel_calculation_system.md; summary here.

  The tell is loc_E627, its single exit: `st d, dmatx_pim`. Everything
  above exists to decide what value CPU2 gets for fuel calculation. The
  `set_knock_sensor_err_flag`/`check_knock_sensor_err_flag` calls that
  drove the knock hypothesis are just the generic abs()/restore-sign
  primitive (see the correction recorded for those functions) - they carry
  no knock meaning, and the old `var_unk_knk_133`/`135` names came from
  exactly that mistake.

  **Mechanism.** A MAP sensor lags the real manifold event, so fuelling
  from `var_pim2` alone runs lean on tip-in and rich on tip-out. The ECU
  therefore builds an independent throttle-derived pressure estimate and
  filters it twice at different rates, using the divergence between the
  filters as a "how fast is load changing" signal - a lead/lag pair:

      get_tps_unk        var_tps + var_unk_tps_143*0x40
      get_tps_load_div8           the above >> 3
      var_pim_tps_est    * var_pim_trim_scale * 2   (in calc_dmatx_pim)
      var_pim_est_fast   tracks var_pim_tps_est     (update_pim_est_fast)
      var_pim_est_slow   tracks fast at 1/4 rate    (update_pim_est_slow)

  `var_pim_trim_scale` is the learned PIM/barometric NV trim
  (`var_nv_trim_unk_98`, via adc_handler_pim) normalised to a multiplier -
  that is what puts the throttle estimate into real PIM units. Both
  filters force-load their input while `var_flags_46.0` is set, so they
  start converged at cranking instead of injecting a false transient.

  calc_dmatx_pim then derives a step count (clamped to 14) from injector
  pulse width, injector trim and RPM, runs the filter that many times - so
  it converges faster the bigger the load event - takes
  (result - var_pim_est_slow), scales it against var_pim2 above a 0x61
  threshold, and adds it to var_pim2 with saturation. It bails and passes
  raw var_pim2 straight through during the factory self-test
  (var_flags_40.0), while cranking (var_flags_46.0), and notably on a hard
  throttle CLOSE (var_flags_47.7).

  **The link to fuel trim** (and to Jon's short-term/long-term note above):
  it publishes `var_pim_trans_fast` = sign(fast - slow), and
  `closed_loop_control` refuses to run trim learning while that reads more
  negative than -2 (`cmp a,#0FEh` / `blta`). That is the classic "freeze
  fuel trim through a transient" rule - trims only adapt once the two
  filters reconverge. Worth carrying into the trim-cluster session.

  **Renamed as a result:** sub_E551->calc_dmatx_pim, knock_unk_E79E->
  update_pim_est_fast, some_knock_averaging_calc->update_pim_est_slow,
  var_unk_knk_133/135->var_pim_est_fast/slow, unk_131->var_pim_tps_est,
  unk_144->var_pim_trim_scale, unk_146/147->var_pim_trans_est/fast.

  **Still open here:** calc_transient_terms's two maps (map_transient_mag, map_transient_gain) are indexed
  by var_rpm_x_5p12 but their units are not established, and
  var_unk_tps_143's own producer is untraced. **Related and still not
  deep-dived:** validate_nv_trim_pim (called from chunk C9DA alongside this function).
- **RESOLVED: `loc_E112` is a one-instruction trampoline**, and `E363` is
  the 64ms dispatch slot. This entry was larger in the imagination than in
  the ROM.

  `loc_E112` is literally `jmp bg_64ms_dispatch` - the DC77/DD38/DD59
  diagnostic phase ends by jumping here and this forwards straight on. There
  is no body to trace.

  `loc_E363` -> **`bg_64ms_dispatch`**, gated by `var_schedule_flag_41.7`'s
  `tbs` one-shot (cleared by iv6_4ms_process's 64ms sub-slot, re-locked by
  the test itself). Structure:
  - `loc_E36A` - counter maintenance: bumps the 0xE1-0xE7 block, then
    `var_64ms_prescale` (was `unk_E8`); when that wraps to 1, i.e. once per
    256 slots (~16.4s), it also advances `var_cnt_E9`. **That two-stage
    prescaler is what makes `var_cnt_E9`'s thresholds in the ISCV code
    (0x17/0x26/0x99) mean roughly 6, 10 and 42 minutes rather than
    seconds** - previously those constants had no explanation.
  - `loc_E37F` - the 64ms work list: `update_crank_cnt`, `calc_ect_unk_148`,
    `calc_ect_unk_160`, `calc_ect_iscv`, `calc_ect_unk_194`, `update_lambda_stft`,
    `update_diag_obd`, `factory_self_test`. The `var_flags_4E` restore just before
    `calc_ect_unk_194` is "the restore point around E37F" this entry referred to:
    it CLOSES the long `var_trim_state` alias opened in `calc_inj_pw_base`,
    and `update_lambda_stft` is then wrapped in its own short second alias
    instance.
  - `loc_E3A6` - the tail, run on EVERY pass regardless of the gate:
    `apply_enrich_and_trims` then `calc_dmatx_pim`. So fuelling is per-tick while the
    ECT/ISCV/trim housekeeping above it is 64ms.

  Renames: `loc_E363` -> `bg_64ms_dispatch`, `unk_E8` -> `var_64ms_prescale`.
- **RESOLVED: which trim is short-term and which is long-term.** Jon
  confirmed the ECU runs both; the code says exactly where each lives.

  The decisive site is `apply_enrich_and_trims` at `loc_E47B`, which assembles the whole
  fuel correction as a single multiplier applied to injector pulse width:

      multiplier = 0x0100 (unity)
                 + read_nv_afr_trim(load)   <- LONG-term
                 + var_lambda_integrator    <- SHORT-term

  - **STFT = `var_lambda_integrator`.** Fast O2 feedback integrator, plain
    RAM, never written to NV, forced back to its 0x8000 neutral on reset
    events (loc_D04F). Swings continuously as the sensor crosses.
  - **LTFT = the `nv_afr_trim_base` table.** 12 bytes in battery-backed NV,
    indexed by `var_pim2` (manifold pressure = load) with interpolation
    between cells via `read_nv_afr_trim`. Returns the first/idle cell
    directly when the throttle is closed (`var_flags_46.2`), and a neutral
    0x80 when `var_flags_42.0` says trims are invalid. Validated at startup
    against `nv_afr_trim_top`/`_end`; failure wipes all NV via
    `clear_nv_ram`.

  So the earlier "how many trim systems are there" confusion was really
  just STFT and LTFT summed into one correction, exactly as expected.

  **But there IS a genuine third mechanism**, and it is not part of that
  multiplier: `var_nv_trim_unk_96`, learned by `closed_loop_control`. It
  votes on O2 polarity into `var_o2_vote_accum` (+/-1 per sample from a
  0x80 neutral) across a 17-sample window counted by `var_o2_vote_cnt`
  (samples 0-6 discarded as settling), then applies a majority verdict with
  a 0x7D-0x83 deadband to nudge the stored value by ONE step. Its gating is
  far tighter than the LTFT table's: ECT 82.9-103.8C, off-idle, RPM < 3200,
  battery >= 11.4V, no transient (`var_pim_trans_fast`), no CPU2
  fuel-trim/idle-enrich request, and `var_trim_state == 4`. That reads as a
  slow cruise-only global correction.

  It is stored as a value/complement pair (the two halves stepped in
  opposite directions by `dec a`/`inc b`), the same integrity scheme
  `write_rB_nv_ram` uses, and `validate_nv_trim_o2` wipes all NV RAM if it fails
  validation against `nv_96_limits`.

  **RESOLVED - the third trim is a FUEL correction, spent on CPU2.** Its
  consumers are `scale_by_nv_trim_o2` on CPU1 and, more importantly, CPU2 via
  `copy_dma_tx`'s `dmatx_nv_trim_o2`. CPU2 receives it as
  `dmarx_nv_trim_o2` and uses it in `check_startup`'s `loc_CB6D` chunk as
  a multiplier on an ECT-indexed `table_C393` lookup; the product becomes
  `var_enrichment_unk_100`, the warm-up enrichment that
  `decay_enrichment_unk_100` then bleeds away (gated on `dmarx_ect`
  0x0F-0xC4 and `dmarx_var_flags_46.0`).

  So CPU1 learns this correction slowly from the O2 sensor but mostly
  SPENDS it through CPU2's enrichment path - which is exactly why it never
  appears in CPU1's own `apply_enrich_and_trims` STFT+LTFT multiplier.

  **CORRECTION - DMA offset direction.** Finding this exposed an error
  made earlier in this same session: the `CPU1 = CPU2 + 0xDA` formula
  applies to the CPU2->CPU1 direction only. **The CPU1->CPU2 (dmatx)
  direction uses `CPU1 = CPU2 + 0x13B`.** Using 0xDA on a dmatx address
  lands inside CPU2's `var_serbus_rx` buffer, which is what flagged the
  mistake. The correct offset is confirmed by the many name pairs that
  already matched independently across the buffer: `dmatx_pim2`/
  `dmarx_pim2`, `dmatx_tps`/`dmarx_tps`, `dmatx_ect`/`dmarx_ect`,
  `dmatx_lambda_state`/`dmarx_lambda_state`,
  `dmatx_knock_retard_info`/`dmarx_knock_info`. Both offsets are now
  stated explicitly wherever they are used.

  **Bonus resolutions from walking that mapping** - four CPU2 receive
  slots that were marked "physical meaning not confirmed" are now named
  from their CPU1 sources:
  - `dmarx_unk_D5` -> `dmarx_nv_trim_o2` (this trim)
  - `dmarx_unk_D3` -> `dmarx_cnt_startup` (= CPU1 `var_cnt_startup`).
    This explains its two readers, which had been unexplained: the
    `cmp #5Ch` in `decay_enrichment_unk_100` and the `cmp #3Dh` in the
    warning-debounce phase are both "has the engine been running long
    enough" gates.
  - `dmarx_word_CB` -> `dmarx_inj_pw_inj1` (= CPU1 `var_inj_pw_inj1`)
  - `dmarx_unk_D2` -> `dmarx_nv_trim_pim` (= CPU1's PIM/barometric NV
    trim `var_nv_trim_unk_98`). Notable: it is still referenced NOWHERE in
    CPU2 - CPU1 sends its barometric trim and CPU2 ignores it entirely.
    Either vestigial or reserved for a variant; worth knowing before
    assuming the DMA layout is fully live.
  - `dmarx_unk_D4` left named unk_ but cross-referenced: it is CPU1's
    `var_cnt_EA`, whose meaning is unestablished on that side too, so
    resolving either resolves both.

  **Follow-up on the dead `dmarx_nv_trim_pim` field - and a correction.**
  Chasing why CPU2 ignores CPU1's barometric trim turned up something more
  generally useful: **CPU2's `dmarx_*` variables are not written by the DMA
  hardware at all.** The link fills `var_serbus_rx`, and `copy_serbus_rx`
  then bulk-copies that buffer into the named variables. So a symbol-level
  search for "what writes `dmarx_X`" finds nothing for every field in the
  block - the write is always that one loop.

  That means the earlier note was overstated: `dmarx_nv_trim_pim` (0x0D2)
  *is* written, because it sits inside the 0x0C5-0x0E2 span the loop copies.
  What it lacks is a READER - nothing consumes it, and it is not among the
  addresses `table_odb` serializes onto the diagnostic stream. The
  conclusion holds (CPU1 sends its barometric trim, CPU2 does nothing with
  it) but the reason is "no reader", not "untouched memory".

  This is the third time in this effort that a search blind to one write
  mechanism produced a wrong "dead" claim - after `tbs`'s set side effect
  and `increment_counters`' range writes. The pattern is worth naming: on
  this target, **writes frequently happen through a mechanism that does not
  mention the symbol**, so "no writer found" is weak evidence and needs a
  positive explanation before it becomes a conclusion.

  **Also corrected while there:** `copy_serbus_rx`'s own comment claimed the
  loop copies "33 words". It copies **15 words (30 bytes)** - it runs while
  X < `var_spd_edge_count`, i.e. 0x0C5..0x0E2. The implied source span,
  `var_serbus_rx+0x00..+0x1D`, is exactly contiguous with the tail byte
  copies at +0x1E, which is an independent check that 15 is right.

  **RESOLVED - the dead field is vestigial, not variant-reserved.** I had
  wrongly claimed the repo held no second CPU2 to test against; Jon
  corrected that. **The ROM pairs are CPU1/CPU2 by consecutive part
  number:**

  | Vehicle | CPU1 | CPU2 |
  |---|---|---|
  | JDM Gen3 SW20 | D151803-9651 | D151803-9661 |
  | JDM ST205 | D151804-0461 | **D151804-0471** |
  | UK ST205 | D151804-0481 | **D151804-0491** |

  `roms.txt` lists all five but does not say which side each is, which is
  what misled me - worth stating there if that file is ever touched.

  Checking D151804-0471 (the ST205's CPU2) settles it. Its `sub_D754` is the
  structural twin of `copy_serbus_rx`: the same 15-word copy, the same four
  tail bytes, read from the **same source offsets**
  (+0x1E/+0x20/+0x21/+0x22). So the wire protocol is byte-for-byte
  identical across the two generations - a genuinely useful fact for the
  0461 port work. Its receive block simply sits 2 bytes higher (base 0x0C7
  vs 0x0C5), confirmed independently by `dmarx_tha`, which is *already
  named* in that ROM at 0x0D1 against 9661's 0x0CF.

  The barometric-trim slot therefore maps to **0x0D4 in 0471** - and that
  address has no label and no xref there either. It is a bare, unnamed
  `.block 1` sitting between `unk_D3` and `unk_D5`, which in an IDA export
  means nothing references it.

  So **both CPU2s in the family ignore the slot**: CPU1 populates a protocol
  field that no CPU2 reads. Vestigial, not reserved.

### Applying the protocol identity: D151804-0461's DMA block named

The layout match is worth cashing in, so the whole `dmatx_*` block on the
ST205's CPU1 is now named from 9651's. **17 fields renamed**, taking 0461
from 10 named DMA fields to 27.

**Confidence, by field.** Eleven were confirmed directly from 0461's OWN
`copy_dma_tx` code - the source variable matches 9651's, so these are not
address arithmetic: e.g. `unk_200 <- var_inj_pw_inj1` (`dmatx_inj_pw_inj1`),
`unk_207 <- nv_unk_trim_98` with the same 0x50 fallback (`dmatx_nv_trim_pim`),
`unk_20A <- nv_unk_trim_96` with the 0x00 fallback (`dmatx_nv_trim_o2`).

The other six are written outside `copy_dma_tx`, and were confirmed by xref
shape instead - same enclosing function, near-identical offset:
`unk_210` read at `sub_E996+49F` against 9651's `calc_4ms_corrections+49E`;
`unk_212` written at `iv6_ne_process+99` against 9651's `+9A`. Weaker than a
source match but still specific.

Underpinning all of it: the 10 DMA fields 0461 *already* had named land
exactly where the offset mapping predicts (delta -6), 10 for 10 across the
full +0x00..+0x22 span. That is the real evidence the mapping is sound.

**CORRECTION it forced - the protocol layout is shared, the CONTENT is not.**
The previous entry called the protocol "byte-for-byte identical". Too strong.
0461 writes `var_tps_delta` at +0x1D; 9651 leaves that byte untouched. The
9651 declaration had absorbed it into a 2-byte `dmatx_pw_loop_mode` with a
comment guessing it was "padding to match CPU2's struct layout" - wrong on
both counts. It is a real protocol field, and two independent sources say so:
0461 populates it, and the SAMC21 gateway firmware's DMA struct (written
against the 0461 layout) names `dmatx_tps_delta` in exactly that position.
9651's declaration is now split, with the byte named and marked
not-written-by-this-ROM.

So: same offsets, different occupancy. Anything decoding this link
generically must not assume every slot is live on every ROM.

  CPU1-side renames: `dmatx_trim_unk_20D` -> `dmatx_nv_trim_pim`,
  `dmatx_trim_unk_210` -> `dmatx_nv_trim_o2`.

  Renames: `unk_6B`->`var_o2_vote_cnt`,
  `var_lambda_count_unk_6C`->`var_o2_vote_accum`. `var_lambda_integrator`
  and `nv_afr_trim_base` keep their established names (they are already
  meaningful and widely cross-referenced) but their declarations now state
  the STFT/LTFT identity outright.
- **RESOLVED: `loc_DA63` is `update_lambda_stft`** - the O2 closed-loop
  controller, i.e. the thing that actually drives the short-term fuel trim.
  It was NOT "yet another distinct lambda-trim mechanism" as this entry
  guessed; it is the controller for the STFT already identified above, so
  the fuel-trim picture is now closed:

  | Piece | Role |
  |---|---|
  | `update_lambda_stft` | the O2 control law - moves `var_lambda_integrator` |
  | `nv_afr_trim` table | LTFT, learned per load cell, NV-backed |
  | `apply_enrich_and_trims` @ `loc_E47B` | sums STFT + LTFT into one multiplier |
  | `closed_loop_control` | learns the separate cruise-only NV trim spent by CPU2 |

  It implements a textbook **jump-and-ramp** (proportional + integral) law:
  - **Jump** (`loc_DABF`): `var_lambda_avg >= 0xB3` (rich) adds `0x07AE` to
    `unk_1C4`, `<= 0x4D` (lean) subtracts it. `0x4E`-`0xB2` is a deadband
    that simply exits - that is what stops the loop chattering at stoich.
  - **Ramp** (`loc_DB41`): +/-`0x0010` per tick following
    `var_adc_lambda`'s sign, each gated on the integrator not already
    being at its `0x85`/`0x76` rail.

  Alongside the jump it steps `var_lambda_integrator` by `0x0F5C` (clamped
  `0x1A00`/`0xE600`) and `var_lambda_avg` by `0x0F` (clamped `0x1A`/`0xE6`).
  Those clamp pairs are the same numbers scaled by 256, so `var_lambda_avg`
  is deliberately kept tracking the integrator's high byte rather than being
  an independent quantity - worth knowing before treating them as separate.

  **CORRECTION - `increment_counters` writes are invisible to symbol
  searches.** Tracing this function's `unk_E4` gate exposed a systematic
  flaw in the automated reference notes added earlier this session: that
  helper increments a whole ADDRESS RANGE from a packed `COUNTER_ARG`
  argument, so none of its writes appear in a per-symbol grep. Five
  variables were mis-described as a result and are now fixed:
  - `unk_E0` was called "UNREFERENCED - a genuinely unused RAM byte". Wrong:
    it is the last byte of `COUNTER_ARG(var_cnt_CD, 0x14)` and is
    incremented every tick. Renamed `var_cnt_E0`. (Still effectively dead,
    but as spare counter capacity, not untouched memory.)
  - `unk_E3` was called "write-only". Wrong for the same reason - its
    explicit write is a counter RESET.
  - `var_cnt_idle_dwell`, `var_cnt_sta_active` similarly: their explicit writes are resets and their
    reads are elapsed-time tests, not value loads.
  - `unk_E4` -> **`var_stft_dwell_cnt`**, now understood: a free-running
    counter that `update_lambda_stft` clears whenever its entry conditions
    fail, and which must reach `0x40` before the controller is allowed to
    change closed-loop mode. A hold-off that stops the loop flipping state
    on a brief disturbance.

  **Lesson for future automated passes:** any "no writer found, therefore
  dead" conclusion about an address in `0x69-0x6A`, `0xAD-0xC5`, `0xC7-0xE7`
  or `0xE9-0xEE` must be checked against the `COUNTER_ARG` call sites first.
  This is the same class of mistake as the `tbs` error - a tool or
  assumption that cannot see one particular write mechanism.
- **update_ign_timing_blend (~E865-E9E9, partially traced this session)** - an ignition
  timing blend gated on `var_schedule_flag_41.3` via `tbs`+`beq` (runs on
  ticks where that bit tests clear; otherwise returns immediately). `tbs`
  is a destructive test-and-set (this session initially got that wrong,
  treating the gate as dead/always-true - see `var_schedule_flag_41`'s own
  ASM declaration comment for the correction), so this is a genuine
  self-re-arming one-shot gate: only the first call after each periodic
  unlock (iv6_4ms_process's 32ms sub-slot) runs the blend below. Two
  confirmed parts:
  1. **Init/reset path** (`var_flags_44.5` CLEAR - see the polarity
     correction below): seeds `var_ign_blend_hist0`/
     `var_ign_blend_hist1`/`var_ign_blend_hist2` to `table_pim_unk_C154(dmatx_pim)/2` and zeroes
     `var_ign_blend_accum`/`var_ign_blend_out`/sets `var_fuelcut_recovery_cnt=0xFF` - a first-run/reset baseline.
  2. **Normal path** (`var_flags_44.5` SET, every other tick): clamps
     `var_ign_blend_hist0` between `var_ign_blend_hist2` and the PIM-table baseline
     (whichever's larger/smaller), using `var_diag_errors_5.0` purely as
     its own local "did the clamped value drop since last tick" flag - NOT
     knock-sensor-fault handling despite the flag's name (see
     `set_knock_sensor_err_flag`'s own header comment and the
     "fall-through code-reuse trick" architecture note - this was a
     genuine correction to what this entry said in an earlier session).
     That flag then selects `dmarx_ign_timing_fallback1/2` vs the primary
     `dmarx_ign_timing`/`dmarx_ign_timing_unk_166` for a
     multiply/table_ign_blend_weight blend feeding an `var_ign_blend_accum` accumulator, and later
     a `table_pair_interpolate` lookup (`var_ign_blend_pos`/`var_ign_blend_neg`-selected)
     feeding `var_ign_blend_out`, ending with a call to `decay_ign_ect_term`.
  **RESOLVED - the middle blend.** The ambiguity was the `mov`/`mult_rDrX`
  register flow, and it turns on the two `mov`s, both of which follow the
  src,dest order:
  - `mov d, x` -> **X = D**: the clamp excursion becomes the multiplier.
  - `mov x, d` -> **D = X**: takes `mult_rDrX`'s MSW output and DISCARDS its
    normal `D` result. That is a `>>16`, so with the preceding `mul a,#80h`
    the effective scale is `/512`, not the `/256` a casual read gives.

  Net: `blend term = (256 - timing) * |clamp excursion| / 512`, where the
  `neg a` inverts the timing byte (less timing -> more weight, forced
  non-zero when the timing byte is 0), and the timing source is
  `dmarx_ign_timing_unk_166` normally or `dmarx_ign_timing_fallback2` when
  the value was pulled DOWN by the clamp. A `cmp d,#0100h` deadband ignores
  excursions under 0x100 entirely.

  `var_ign_blend_accum` is a SIGNED accumulator with saturation at both rails: on
  overflow it loads `0x7FFF`, then if the sign flag is set the following
  `inc a`/`inc b` carries that to `0x8000` (-32768) - a neat way to saturate
  either direction using the flag that already carries the sign.

  **`var_ign_blend_hist0`/`var_ign_blend_hist1`/`var_ign_blend_hist2` are a 3-stage delay line**, not
  three independent values: `12F <- 12D <- 12B <- new`, shifted once per
  qualifying tick at loc_E907. The init path seeds all three to the SAME
  PIM-table baseline - exactly how you initialise a delay line so it emits no
  false derivative on the first tick, which corroborates the reading. So like
  `calc_dmatx_pim`'s filter pair, this is fundamentally a rate-of-change
  structure.

  **RESOLVED: `sub_E832` is `decay_ign_ect_term`** - and tracing it exposed
  an inverted-polarity error in this entry and in the ASM comments it came
  from.

  The function itself is trivial: subtract 12 from `var_ign_ect_term` (was
  `unk_13D`), clamp at 0, and only while `var_flags_44.5` is SET.

  **The polarity correction.** Earlier comments - and points 1 and 2 above -
  said bit5 SET selects the init path and CLEAR the normal path. That is
  backwards. `tbbs` branches if SET, and three independent gates agree:
  - `tbbs bit5 -> loc_E890` takes the NORMAL path when set;
  - `tbbs bit5 -> loc_E7FD` SKIPS seeding `var_ign_ect_term` when set;
  - `decay_ign_ect_term` only decays when set.

  So **bit5 SET = normal running, CLEAR = init/seed.** Fixed in the ASM
  (four statements) and above. I had propagated the original error into
  `var_flags_44`'s own bit table as well, so that is corrected too.

  With the polarity right, the mechanism reads cleanly: `var_ign_ect_term`
  is seeded ONCE on the init pass from `table_ect_C185` (scaled through
  `scale_by_nv_trim_o2`, which folds in the O2-learned NV trim) plus `table_ect_C17C`,
  then bleeds down at 12 per tick while running, feeding an `add` into the
  timing sum. A warm-up ignition correction that fades out - the
  ignition-side counterpart of CPU2's enrichment decay.

  **Still not traced:** `table_ign_blend_weight`'s real-world meaning (the second lookup
  at loc_E92B feeding `var_ign_blend_out`).

### `calc_transient_terms` (was `sub_E76D`) and its two maps

The last "units unknown" item, and the XDF only half-helps here - unlike the
PIM scaling, which it cracked outright. It *does* cover both maps, at 0xC00C
and 0xC0CD, exactly +6 from the ASM labels because the ASM label points at
the 6-byte map header and the XDF at the data. Both entries are titled
"Unknown", with identity scaling and blank axis labels - so the XDF's author
did not know their units either. What it does confirm is the x-axis (RPM) and
the dimensions, and those match the ASM headers exactly: 17x11 and 3x11.

Their structural role, though, is now solid. `calc_transient_terms` is
reached only from `calc_dmatx_pim`'s `var_flags_47.6` branch - i.e. only
during a large positive TPS delta - and runs two cascaded lookups:

- **`map_transient_mag`** (was `map_c006`): RPM x scaled-TPS-delta. Its
  result is returned in X and immediately multiplied by
  `var_pim_trim_scale`, so it lands in the pressure domain. It sets how FAR
  to correct. Values fall with RPM and rise with the other index, saturating
  near ~94 - consistent with "less correction needed as the manifold fills
  faster", though that reading is inference, not established units.
- **`map_transient_gain`** (was `map_c0c7`): RPM x (stage 1 / 8). Its result
  is left in `var_temp_7A`, which the caller hands to
  `signed_proportional_update` as the step size. It sets how FAST the
  estimator chases the transient.

So the pair is the **transient-response calibration for the whole
manifold-pressure estimator** - the maps to touch if tip-in response needs
changing. That is a genuinely useful answer for tuning even without absolute
units.

One caution recorded in the ASM: `var_temp_7A` is shared scratch
(`map_rD_rX_interpolate` uses it internally too), so it carries stage 2's
result only across the short window between the call and
`signed_proportional_update`.

### `loc_FC38` resolved: `validate_nv_trim_pim`

The other long-standing "not deep-dived" item on the CPU1 list, and it turns
out to be the missing half of a symmetric pair. `divide_d_by_x` calls the two
back to back, right after `calc_dmatx_pim`:

| Routine | Validates | Against |
|---|---|---|
| `validate_nv_trim_pim` (was `loc_FC38`) | `var_nv_trim_unk_98` (PIM/baro) | `nv_98_limits` = 0x64/0x37 |
| `validate_nv_trim_o2` (was `sub_D2C5`) | `var_nv_trim_unk_96` (O2-learned) | `nv_96_limits` = 0x80/0x00 |

Both wipe ALL of NV RAM through `clear_nv_ram` when their value fails its
bounds check. `byte_C3BD` renamed `nv_98_limits` to match - it is the same
limits pair used when *writing* that trim in `adc_handler_pim`, so it belongs
to the variable rather than to either call site.

`validate_nv_trim_pim` also does a second job its twin does not: it derives
`var_pim_trim_scale = ((trim or 0x50) / 2) / 0x61`, saturated - the factor
that puts `calc_dmatx_pim`'s throttle-derived pressure estimate into real PIM
units. **Correction:** `var_pim_trim_scale`'s declaration credited that
computation to `adc_handler_pim`. It is `validate_nv_trim_pim` that computes
it; the routine merely *sits inside* `adc_handler_pim`'s address range, which
is why IDA labels its internal branches `adc_handler_pim+NN`. It is not
reached by fall-through - that handler jumps over it to `loc_FC57` - and its
only entry is the `jsr` from `divide_d_by_x`.

  **Related sweep done at the same time:** CLAUDE.md flagged that the shared
  math library's `mov s, x` comments carried the reversed-notation error and
  had never been swept. Ten of them said "SP = X"; `mov s, x` is `X = S`, and
  the very next instruction (`div d, x + 00h`, `ld a, x + 01h` ...) uses X as
  a stack frame pointer, which settles it. All ten fixed, plus two explicit
  reversals (`mov d, x` commented "D = X", `mov b, a` commented "B = A").
  Remaining `mov` comments in that library are descriptive ("Y = result"
  meaning what Y holds) rather than wrong, so they were left alone.

### CPU2 (D151803-9661)

All functions are now named (verified: every jsr/bsr call target,
indirect/computed call target, and interrupt vector table entry resolves
to a meaningful name - see "loc_ sweep" above). What's left is prose
documentation and a few specific loose ends, not "find the function" work.

**Not yet started:**
- **RESOLVED: serial_debug_check's framing.** The open question asked how a
  2-byte index accumulates across 4ms ticks. It does not - that premise was
  wrong. The index is assembled entirely inside one call, and it is **nine
  bits, not sixteen**:

      ld b, SIDR_SODR   B = received byte              -> index bits 7..0
      ld a, SSD         A = SSD bit 0, the 9th/parity
      and a, #01h           bit of the frame           -> index bit 8

  `D` is never loaded directly - it simply *is* A:B, built by those two
  loads, and `cmp d, #001Fh` tests the assembled value. `shl d` doubles it
  to a byte address, giving a reach of 0x000-0x3FE, which covers all of RAM
  (0x40-0x300). **That is why there is no bounds check: the encoding cannot
  address outside RAM.**

  Sequence, with the ECU as bus master: send 0xDA (the read-16 command),
  spin up to 14 times on SSD.7 (receive ready), drop the frame if SSD.6 is
  set, else assemble the index, look the word up and send it back MSB then
  LSB. SSD.6 reads as a receive-error flag given SSD.7 is "ready" and SSD.0
  is the 9th data bit - but that is inference from position and use, not
  something the ROM states.

  The 0xDA byte matches the gateway firmware's protocol notes in CLAUDE.md
  (0xDA read-16, 0xDB/0xDC write-16, 0xDD/0xDE write-8) and its "Denso is
  master, the SAMC21 answers" description. Only read-16 is implemented in
  this routine; the write commands are not handled here.

  Two curiosities recorded inline so nobody "fixes" them: `div d, #00h` is a
  deliberate divide-by-zero used as an inter-byte delay, and the `.db 41h`
  after the rom_version load is the opcode trick that swallows the following
  `shl d`, because rom_version is already a byte address and must not be
  doubled.

- **RESOLVED: `var_asr0n_shadow_126`'s bits 6/7** - and the answer was a
  hardware fact no amount of ROM reading would have produced. From Jon:
  **ASR0 read and write are different functions at the same address.**
  Writing ASR0 configures the DMA engine; reading it returns the latched
  timer value captured on an I/O transition. The "falling edge counter"
  name in the technical reference describes only the READ side.

  That explains the whole variable. Because a read does not return what was
  written, ASR0N cannot be read-modify-written - so the code keeps a
  software shadow of what it wrote, which is precisely what
  `var_asr0n_shadow_126` is. Every site has the identical shape:

      ld a, var_asr0n_shadow_126     recover what we last wrote
      and/or a, #mask                change one bit
      st a, var_asr0n_shadow_126     keep the shadow current
      st a, ASR0N                    push it to the register

  So bits 6/7 are **DMA control bits**, not counter bits. The standing note
  that they "don't fit ASR0N's documented falling-edge-counter role" was
  comparing them against the wrong side of the register.

  Two independent corroborations from the ROM itself: the shadow pattern
  appears at *every* site without exception, and `loc_D516` performs a
  deliberate clear-then-set pulse on bit 7 - writing 0 then 1 to the
  register while the shadow records only the final value. That is a command
  to a DMA engine; it is meaningless as a counter write.

  `docs/toshiba-8x-technical-reference.md`'s ASR0 register table now carries
  this asymmetry as a note, since it applies to any D8X disassembly, not
  just this ROM.

  **Lesson worth keeping:** this sat open for several sessions labelled
  "needs hardware probing", and it did - but the probe needed was one fact
  about the silicon, not a scope trace. Where a register's behaviour refuses
  to fit its documented role, the documentation describing only one access
  direction is now a hypothesis worth testing early.

**Resolved - broad prose-documentation gap:** every real (non-math-library)
function in CPU2 now has gold-standard header prose, confirmed by a
systematic pass this session (every call-target label checked for a header
either preceding or immediately following its label - a few earlier
"missing" hits from a divider-only heuristic turned out to already be
documented with the header written right after the label instead of
before it, e.g. `generate_vf_PORTA_4`, `calc_rpm`, `drive_DOUT2_tvsv`,
`check_io_inputs`). The generic math/interpolation library
(`divide_rD_*`/`mult_*`/`table_*`/`map_*`/`clamp_rD`) remains intentionally
undocumented beyond its existing per-line comments and self-explanatory
names, per this project's established convention (see "Previously
completed" above). Zero `sub_`-prefixed labels remain in the file. What's
left for CPU2 is only the two items below - no more "sweep the whole file
for gaps" work needed.

---

## Key variable reference

| Variable | Description |
|----------|-------------|
| var_ne_sum3 | Time for 45 crank degrees (3 NE pulses) in 4us units |
| var_rpm_x_5p12 | RPM * 5.12 |
| var_rpm_div_25 | RPM / 25 |
| var_pim2 | Scaled MAP/boost pressure (0 = 1 bar) |
| var_tps | Throttle position (16-bit, 0 if error) |
| var_ect | Coolant temp (XOR-inverted 16-bit, high=hot) |
| var_tha/tham | Air temps (XOR-inverted) |
| var_inj_battery_adjust | Injector dead-time battery compensation |
| var_knock_retard | Per-cylinder knock retard integrator |
| var_ign_cold_advance | Fixed advance for cold/limp mode |
| var_ign_advance_max | Maximum allowed ignition advance |
| var_ign_timing_min | Minimum ignition advance (idle timing floor) |
| var_gearing | RPM*1.28/speed_kph (gear ratio metric) |
| var_schedule_flag_41 | Injection scheduling gate flags (bits 4-7) |
| var_lambda_integrator | Closed-loop lambda integrator (0x8000=stoich) |
| var_lambda_avg | Rolling average of last two O2 readings |
| var_overrun_advance | Decel ignition advance (0..0x2B, decays -9/4ms) |
| nv_afr_trim_base | Base NV AFR trim cell (PRAM) |
| var_flags_4E | Operating mode flags (bit1=CL, bit2=warm, bit3=overrun/idle) |
| var_flags_4F | Lambda mode flags (bit0=lean, bit1=avg valid, bit5=CL enable) |
| var_flags_46.0 | "RPM low" flag: set RPM<200, cleared RPM>=400 (cranking/near-stall, hysteresis 200-400) |
| var_flags_46.2 | Throttle-closed (IDL) debounce flag: set once IDL has been closed for an ECT-dependent settle time |
| var_limiter_flags.0 | Overrun/deceleration fuel-cut active flag |
| var_iscv_target_rpm | Target idle RPM (var_rpm_x_5p12 units), sum of flare/enrichment terms |
| var_iscv_rpm_cmp_197 | Idle RPM error: (actual - target_rpm)/16, saturated |
| var_iscv_target_base | Persistent ratcheted ISCV duty baseline, seeded from nv_idle_trim |
| var_iscv_19D | Final ISCV duty target from calc_iscv, before battery compensation |
| var_iscv_pwm | Final ISCV PWM pulse width (timer units), consumed by drive_dout1_iscv |
| var_rev_limit_rpm | Current rev-limiter RPM cut threshold (RPM*5.12 units), default 0x9400 (~7400rpm) |
| var_ignition_flags.6 | Debounced from var_io_input1 bits 2/3 + startup timing (chunk C9DA); feeds var_flags_46.6 |
| var_nv_trim_unk_96 | A second, non-zone-based closed-loop lambda trim (NV RAM), distinct purpose from nv_afr_trim_base not yet confirmed |
| var_inj_pw_base | Working base injector pulse-width (was unk_1BE), clamped 0x0000-0x0500 |

---

## Architecture notes
- CPU1 (D151803-9651): real-time I/O — ADC, ignition, injectors, idle
  control, closed-loop lambda trim (var_lambda_integrator/nv_afr_trim_base)
- CPU2 (D151803-9661): fuel/ignition maps, boost control (TVSV duty-cycle
  calculation). **Correction**: does NOT do lambda calculations itself -
  only reads dmarx_adc_lambda (relayed from CPU1) to pack a rich/lean
  status bit into an OBD diagnostic output byte (update_odb_flags). All
  closed-loop lambda trim ownership is CPU1's.
- Inter-CPU: ASR2 (DMA RX 0x81DE) / ASR3 (DMA TX 0x9200), 4ms frame rate
- **DMA buffer offsets - two separate formulas, one per direction:**
  CPU2-tx/CPU1-rx: `CPU1_addr = CPU2_addr + 0xDA` (word-sized variables
  have a 1-byte padding discrepancy in one region - see "CPU1<->CPU2 DMA
  cross-reference" below). CPU1-tx/CPU2-rx (the opposite direction):
  `CPU1_addr = CPU2_addr + 0x13B`, confirmed via four independent pairs
  (tps/ect/pim/battery) with no padding discrepancy found so far - see
  "dmarx_unk_D6 resolved" above.
- TIMER resolution: 4us per count (TIMERC/8)
- NE pulses: 24 per revolution (6 per cylinder x 4 cylinders)
- The D8X "enhanced" variant (used here) has 8 CPRs (CPR0-7), ASR2/3 = serial DMA
- **Variable-aliasing code-reuse trick:** watch for a "snapshot real var X to
  scratch, overwrite X with variable Y's value, run a block of tbbc/tbbs/
  setb/clrb-on-X code, commit X back to Y, (eventually) restore X from
  scratch" shape anywhere in the main loop. This reuses one variable's bit
  manipulation instruction encodings against a completely different
  variable to save ROM space, and it means bit-tests on the aliased
  variable inside that span do NOT have their usual documented meaning.
  Confirmed once so far: var_flags_4E aliased to var_trim_state across
  roughly 0xD931-0xE380 (see the D931 fuel pulse-width write-up above) -
  but the same shape could appear elsewhere and hasn't been searched for.
  A `.equ`-based readability alias (`var_trim_state_alias`, same address,
  zero bytes changed) was added and applied to every reference in this
  span that's been read/traced so far - use the same technique (a new
  `.equ` label at the aliased variable's address) if another instance of
  this pattern turns up elsewhere.
- **Fall-through code-reuse trick (a second ROM-space-saving idiom, distinct
  from variable-aliasing above):** `set_knock_sensor_err_flag`,
  `check_knock_sensor_err_flag`, and `negate_rD` are three separate,
  separately-named functions with no `ret` between them - each one's body
  falls straight into the next's. `set_knock_sensor_err_flag` (`setb bit0,
  var_diag_errors_5`) falls into `check_knock_sensor_err_flag`'s test of
  that same bit (now guaranteed set) which falls into `negate_rD` - so
  calling "set the knock error flag" also unconditionally negates D.
  `check_knock_sensor_err_flag` alone conditionally negates D based on
  whichever call set (or didn't set) the flag earlier in the same
  computation. Despite the name, `var_diag_errors_5.0` is reused repo-wide
  as a generic "did we take the absolute value of D" remember-bit, not
  something knock-sensor-specific outside the actual knock subsystem -
  confirmed at three unrelated sites (`ramp_limit_inj_pw`'s loc_DBB5,
  `calc_iscv`'s threshold check per idle_control_system.md, and CPU1's
  `update_ign_timing_blend`). Watch for this shape - `jsr set_knock_sensor_err_flag`/
  `jsr check_knock_sensor_err_flag` immediately before or after a
  subtract/compare on D - anywhere a stray-looking "knock" flag call
  doesn't fit the surrounding computation's subject matter.
- **`mov` operand direction is reversed from `ld`/`st`:** `mov src, dest`,
  not `dest, src` — e.g. `mov x, d` means `D = X`, not `X = D`. Confirmed
  two ways: the technical reference's instruction table states this
  explicitly (`mov x, d` = "D ← X"), and the gold-standard
  `knock_mcu_update.ASM` annotates `mov a, b` as "B = var_knock_info" where
  A held that value - both independently agree. This is very easy to
  misread (it was misread in this session's own calc_iscv comments before
  being caught and fixed - see docs/fuel_calculation_system.md's "mov
  direction" note for the full writeup and the corrected VE-map candidate
  trace it affected). **Pre-existing comments elsewhere in the ROM (from
  earlier sessions) show the same reversed-notation mistake** - e.g.
  `mov s, x` commented "SP = X" in several places in the shared math
  library, when the correct reading is "X = SP(+1)". Not corrected this
  session (would need a dedicated audit pass across the whole ROM) - but
  don't trust an existing `mov`-related comment at face value; re-derive
  from the instruction table when it matters.
