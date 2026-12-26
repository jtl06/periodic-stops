# Periodic stops in dense vector loops

On recent Intel cores, a loop with enough vector work does not just run a little slower. It runs at full speed, stops completely for a short time, and starts again, over and over. No dependency, port or cache miss explains the stops: the loops here need 8 cycles per iteration, have everything in the L1 cache, and still take up to 14.

`stops.cpp` shows this on your machine.

```
g++ -O2 stops.cpp -o stops && ./stops
```

Alder Lake P-core (i7-12650H):

```
loop        loads   adds   cycles/iteration
chain           0      0               8.00
ymm_0          16      0               8.01
ymm_2          16      8               8.03
ymm_3          16     12               9.14
ymm_4          16     16              10.41
ymm_4_fp       16     16               8.01
```

`ymm_4_fp` is `ymm_4` with one `vaddps` added per iteration. **More work, and it is back at full speed.**

The likely reason is the power license. An Intel core has a few of these levels. Heavier instructions make it ask for a higher one, which prepares the core for a higher peak current, sometimes at a lower clock. The counters show that `ymm_4` runs at license 1 and `ymm_4_fp` at license 3. So the integer loop stays at a low license with a low limit and gets stopped, while the floating-point instruction brings a higher license with [more room](#the-limit-at-each-license).

## What it looks like

Sapphire and Emerald Rapids run at or close to full speed for about 1,000 cycles, then stop completely:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="servers-dark.png">
  <img src="servers-light.png" alt="Vector loads per cycle over 2,000 cycles on Sapphire and Emerald Rapids: level near 2, with an empty gap of about 128 cycles about every 1,140 cycles">
</picture>

Alder Lake and Ice Lake do the same on a shorter scale:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="hosts-dark.png">
  <img src="hosts-light.png" alt="Vector loads per cycle over 240 cycles on Alder Lake and Ice Lake: full speed with empty gaps, and no gaps once a floating-point add is in the loop">
</picture>

## Results

Cycles per iteration, 8.00 is full speed:

| Core | `ymm_4` | `ymm_4_fp` | `zmm_0` | `zmm_3` | `zmm_3_fp` |
|---|---:|---:|---:|---:|---:|
| Alder Lake P-core (i7-12650H) | **10.41** | 8.01 | | | |
| Ice Lake server (Xeon Gold 6314U, Platinum 8375C) | 8.00 | 8.00 | **14.18** | **14.18** | **14.18** |
| Sapphire Rapids (Xeon Platinum 8488C) | **9.16** | 8.01 to **9.24** | 8.00 | **9.17 to 9.30** | 8.02 |
| Emerald Rapids (Xeon Platinum 8559C) | **9.15** | 8.06 | 8.00 | **9.19** | 8.03 |
| Zen 3 (Ryzen 7 7735U, EPYC 7R13) | 8.00 | 8.00 | | | |
| Zen 4 (EPYC 9R14) | 8.5 | 8.5 | 16 | 16 | 16 |
| Zen 5 (EPYC 9R45) | 8.00 | 8.00 | 8.00 | 8.00 | 8.00 |

Zen 4 has no stops: it does one 512-bit load per cycle, so every `zmm` loop takes 16, and its `ymm` loops all take the same 8.4 to 8.5, light or heavy.

| Core | Pattern |
|---|---|
| Ice Lake server | A fixed window of 128 cycles with a fixed budget. With 512-bit loads only, the budget is 144 loads; the rest of the window is empty. The windows follow a clock of their own, whenever the loop starts. |
| Alder Lake P-core | Well over the limit: about 64 to 72 cycles running, then 8 to 32 stopped, almost always a multiple of 4. No fixed window. |
| Sapphire and Emerald Rapids | Long stops of 64 cycles (`ymm_4`) or 128 (`zmm_3`). From the end of one to the start of the next: about 1,010 to 1,055 cycles on average. Shorter stops, mostly 8 to 23 cycles, come in between. In loops well over the limit the short stops take over: about 65 to 70 cycles running, then about 14 stopped. |

## The limit at each license

**Alder Lake: license 3 allows about 1.45 times as much as license 1.** About 800 loops with different mixes of loads and operations fit one rule: each instruction has a weight, and the core starts to stop when the sum goes over the limit of its license.

| License | Limit per cycle, in 256-bit loads | Per iteration of 8 cycles |
|---|---:|---:|
| 1 | 2.85 | 22.8 |
| 2 | not reached | |
| 3 | 4.1 | 33.0 |

| Instruction | Weight |
|---|---:|
| 256-bit load | 1 |
| 256-bit integer add | 0.77 |
| 256-bit floating-point add | 0.63 |
| 256-bit floating-point multiply, multiply-add | 0.84, 0.82 |
| 128-bit load | 0.63 |
| 128-bit integer add | 0.46 |

For the loops above, that gives:

| Loop | Weight | Limit | |
|---|---:|---:|---|
| `ymm_2` | 22.2 | 22.8 | full speed |
| `ymm_3` | 25.2 | 22.8 | stops |
| `ymm_4` | 28.3 | 22.8 | stops |
| `ymm_4_fp` | 28.9 | 33.0 | full speed |

With the weights and limits fixed, the rule was right about 221 of 240 new random loops. The 19 others were all within 1.0 of the limit. The limits include the scalar instructions of the loop, so they are not exact for other loops. License 2 only appeared in loops far too light to stop.

**Ice Lake: the license makes no difference.** The budget there is the same 144 512-bit loads per 128 cycles at both licenses that 512-bit code uses, and adding integer or floating-point operations does not change it. Loops with 128-bit and 256-bit instructions never stopped.

The programs for this sweep are not in this repository.

## Seeing the stops with perf

`./stops spin LOOP` runs one loop for two seconds. Count the cycles in which nothing executes, and how many separate stretches they form. On Alder Lake:

```
E=event=0xb1,umask=0x1,cmask=1,inv=1
taskset -c 4 perf stat -e cpu_core/cycles/u,cpu_core/$E/u,cpu_core/$E,edge=1/u ./stops spin ymm_4
```

On a server, use `cpu` in place of `cpu_core`. Results:

| | cycles | empty cycles | empty stretches | cycles per stretch |
|---|---:|---:|---:|---:|
| Alder Lake, `ymm_4` | 9.36 G | 2.10 G (22 %) | 136.7 M | 68, of which 15 empty |
| Alder Lake, `ymm_4_fp` | 9.17 G | 0.002 G (0 %) | 0.2 M | |
| Ice Lake server, `zmm_0` | 4.73 G | 2.00 G (42 %) | 39.3 M | 120, of which 51 empty |
| Sapphire Rapids, `ymm_4` | | (12 %) | | 195, of which 24 empty |
| Sapphire Rapids, `ymm_4_fp` | | (0 %) | | |
| Emerald Rapids, `zmm_3` | | (12 %) | | 95, of which 11 empty |

These are averages. Other short gaps count as stretches too, so the true period can be a little longer.

`./stops time LOOP` needs no counters. It times runs of 1, 2, 3 and so on up to 400 iterations, each after a quiet stretch, and prints when each iteration ends.

The graphs come from the processor's branch records, which hold the exact cycles between the last 32 branches:

```
perf record -e cpu/cycles/u -c 1000003 -j any,u ./stops spin zmm_3
perf script -F brstack
```

With one branch per iteration, 32 records cover only about 250 cycles. For the server graph the loop body was repeated eight times per branch, so each record covers 64 cycles of work and a gap is placed to within 64 cycles. The smaller AWS instances do not offer branch records, so this was done on bare metal ones.

## How it measures

Each iteration has a chain of eight `not` instructions, which takes 8 cycles, and 16 vector loads. In `ymm_0` to `ymm_4` and `zmm_0` to `zmm_3`, more and more of the loads also add. There is no cycle counter involved: every short run is compared with a run of the bare chain right after it, at the same clock frequency. Then comes a loop of ordinary instructions; if that is slow, another program is on the core and the measurement is dropped.

## What this probably is

Intel has patented a mechanism that fits, called Power Virus Protection: count heavy operations and stall the core when there are too many, to limit its peak power.

* [US 9,292,362](https://patents.google.com/patent/US9292362B2/en) counts heavy operations, including loads and stores, over an interval and can stall until the interval ends. This matches Ice Lake.
* [US 12,099,597](https://patents.google.com/patent/US12099597B2/en) adds weights by type and width of operation, and a limit for each power license.

The patents name no products, so the link is an inference. A web search found no earlier public measurement of these stops; if you know one, please open an issue.

It is not the [throttling during license changes](https://arxiv.org/abs/2106.05050) described before. That happens for a short time when a core starts heavier work. These stops go on for as long as the loop runs.

## Limits

* Few machines: one or two of each kind.
* On Sapphire and Emerald Rapids the time between long stops is close to 1,024 cycles, but that number is not proven.
* Sapphire Rapids ran `ymm_4_fp` at 8.01 on some machines and at 9.24 on others. On one that gave 9.24, the same loop took 8.00 when it ran without a break, so the short runs of the table seem to cause it. The reason is unknown.
* Close to the limit, some loops stop and slightly heavier ones do not. The reason is unknown.
* The events are for Intel cores of these generations. Linux on x86-64 only.
