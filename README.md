# Periodic stops in dense vector loops

On recent Intel cores, a loop with enough vector work does not just run a little slower. It runs at full speed, stops for a short time, and starts again, over and over. The loops here need 8 cycles per iteration and have all their data in the L1 cache, and still take up to 14.

A stop here is a stretch of cycles in which the core sends nothing at all to its execution units.

`stops.cpp` shows this on your machine. It needs x86-64 Linux with AVX2, and GCC or Clang:

```
g++ -O2 stops.cpp -o stops && ./stops
```

On a processor with P-cores and E-cores, choose a P-core: `taskset -c 4 ./stops`.

Alder Lake P-core (i7-12650H):

```
loop        loads   adds   cycles/iteration
chain           0      0               8.00
ymm_0          16      0               8.02
ymm_1          16      4               8.04
ymm_2          16      8               8.04
ymm_3          16     12               9.16
ymm_4          16     16              10.41
ymm_4_fp       16     17               8.02
```

`ymm_4_fp` is `ymm_4` with one `vaddps` added per iteration. **More work, and it is back at full speed.**

The likely reason is the power license. An Intel core has a few of these levels. Heavier instructions make it ask for a higher one, which prepares the core for a higher peak current, sometimes at a lower clock. The counters show that `ymm_4` runs at license 1 and `ymm_4_fp` at license 3. So the integer loop stays at a low license with a low limit and gets stopped, while the floating-point instruction brings a higher license with [more room](#the-limit-at-each-license).

## What it looks like

Sapphire and Emerald Rapids run at or close to full speed for about 1,000 cycles, then stop:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="servers-dark.png">
  <img src="servers-light.png" alt="Vector loads per cycle over 2,000 cycles on Sapphire and Emerald Rapids: level near 2, with an empty gap of about 128 cycles about every 1,140 cycles">
</picture>

Alder Lake and Ice Lake do the same on a shorter scale:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="hosts-dark.png">
  <img src="hosts-light.png" alt="Vector loads per cycle over 240 cycles on Alder Lake and Ice Lake: full speed with empty gaps, and no gaps once a floating-point add is in the loop">
</picture>

Both are drawn from [branch records](#recording-the-stops), which say how long each piece of work took. The time beyond what the work needs is drawn as a gap.

## Results

Cycles per iteration, median of two or three runs. 8.00 is full speed:

| Core | `ymm_4` | `ymm_4_fp` | `zmm_0` | `zmm_3` | `zmm_3_fp` |
|---|---:|---:|---:|---:|---:|
| Alder Lake P-core (i7-12650H) | **10.41** | 8.02 | | | |
| Ice Lake server (Xeon Gold 6314U) | 8.01 | 8.01 | **14.17** | **14.17** | **14.17** |
| Ice Lake server (Xeon Platinum 8375C, AWS) | 8.00 | 8.00 | **14.18** | **14.19** | **14.18** |
| Sapphire Rapids (Xeon Platinum 8488C, AWS) | **9.16** | **9.25** | 8.00 | **9.29** | 8.02 |
| Emerald Rapids (Xeon Platinum 8559C, AWS) | **9.14** | 8.00 | 8.00 | **9.18** | 8.02 |
| Zen 3 (EPYC 7R13, AWS), Zen 3+ (Ryzen 7 7735U) | 8.00 | 8.00 to 8.02 | | | |
| Zen 4 (EPYC 9R14, AWS) | 8.45 | 8.45 | 16.4 | 16.0 | 16.0 |
| Zen 5 (EPYC 9R45, AWS) | 8.00 | 8.00 | 8.00 | 8.00 | 8.00 |

The `ymm_4_fp` result on Sapphire Rapids belongs to the short runs of this program. In one long run on the same machine, the loop took 8.00. The reason is unknown.

No stops were found on Zen 4. Its `ymm` loops all take 8.4 to 8.5, light or heavy, and its `zmm` loops fit one 512-bit load per cycle.

| Core | Pattern |
|---|---|
| Ice Lake server | A window of 128 cycles with a budget of 144 512-bit loads. In `zmm_0` the core runs for about 72 cycles and stops for about 56. The windows follow a clock of their own, whenever the loop starts. |
| Alder Lake P-core | Well over the limit: mostly about 60 to 72 cycles running, then 8 to 32 stopped, almost always a multiple of 4. No fixed window found. |
| Sapphire and Emerald Rapids | Long stops of about 64 or 128 cycles, roughly every 1,100. From the end of one to the start of the next it is about 1,010 to 1,055 cycles on average. Shorter stops, mostly under 24 cycles, come in between. In loops well over the limit the short ones take over: about 65 to 70 cycles running, then about 14 stopped. |

## In real code

Real loops hit the limit too, but not many. On the Alder Lake P-core, 719 hot loops from open-source libraries were run with the counters below, each alone and with its data in the L1 cache. In 21 of them (3 %), at least 10 % of the cycles are empty, in stretches that come every 60 to 96 cycles and last at least 7. No other loop with that many empty cycles comes close to this rhythm. All 21 run at license 1. Some examples:

| Loop | Library | Instructions | Empty cycles |
|---|---|---|---:|
| PNG "up" filter | image-png | 256-bit integer | 34 % |
| zigzag decoding | OpenZL | 256-bit integer | 22 % |
| `dlartv`, plane rotations | CLAPACK | 128-bit floating point | 20 % |
| Galois-field multiply and add | oblas | 256-bit integer | 19 % |
| batch normalization | CMSIS-NN | scalar floating point | 19 % |
| sum of 64-bit integers | QuestDB | 256-bit integer | 14 % |

So wide vectors are not needed: enough scalar or 128-bit floating-point work in each cycle does it as well. The counters do not prove the cause for every loop, only that it shows the same pattern. Whole programs were not tested. Cache misses and other code thin out the work there, so the effect should be smaller. `data/real-loops-alderlake.csv` has all 719.

## The limit at each license

One rule fits the loops on Alder Lake, Sapphire Rapids and Emerald Rapids: each instruction has a weight, and the core starts to stop when the sum goes over the limit of its license. Limits per iteration of 8 cycles, where a 256-bit load counts as 1:

| License | Alder Lake | Sapphire and Emerald Rapids | Seen with |
|---|---:|---:|---|
| 1 | 23.1 | 26.3 | 256-bit integer work, 512-bit loads alone |
| 2 | not reached | not reached | light loops |
| 3 | 33.5 | 34.0 | 256-bit floating point, heavier 512-bit integer work |
| 4 | | at least 43 | 512-bit floating point |

| Instruction | Alder Lake | Sapphire and Emerald Rapids |
|---|---:|---:|
| 256-bit load | 1 | 1 |
| 256-bit integer add | 0.80 | 0.82 |
| 256-bit floating-point add | 0.66 | 0.72 |
| 256-bit floating-point multiply, multiply-add | 0.88, 0.85 | 1.08, 1.10 |
| 512-bit load, integer add | | 1.28, 1.49 |

For the loops above, that gives:

| Loop | Alder Lake: weight, limit | | Sapphire and Emerald Rapids: weight, limit | |
|---|---:|---|---:|---|
| `ymm_2` | 22.4, 23.1 | full speed | 22.6, 26.3 | full speed |
| `ymm_3` | 25.6, 23.1 | **stops** | 25.8, 26.3 | full speed |
| `ymm_4` | 28.8, 23.1 | **stops** | 29.1, 26.3 | **stops** |
| `ymm_4_fp` | 29.5, 33.5 | full speed | 29.8, 34.0 | full speed |
| `zmm_0` | | | 20.5, 26.3 | full speed |
| `zmm_2` | | | 32.4, 34.0 | full speed |
| `zmm_3` | | | 38.4, 34.0 | **stops** |

`zmm_3_fp` runs at full speed because its floating-point add brings license 4.

How far to trust this:

* The numbers were fitted on 726 loops (Alder Lake) and 585 (the servers), then checked on random mixes that are not among them. The rule was right for 340 of 365 on Alder Lake, 324 of 344 on Sapphire Rapids and 302 of 323 on Emerald Rapids. All misses were within 2 of the limit.
* The rule takes the license from the counters. It does not predict which license a loop gets.
* For the servers, only loops in which both machines agree were used for the fit. A few much lighter loops had single stops that the rule does not explain, such as `zmm_1` on Sapphire Rapids (8.7).
* The limits include the scalar instructions of these loops, so they are not exact for others.
* At license 4, loops with 512-bit integer adds never got heavy enough to stop regularly, so 43 is only a lower bound. Loops with 14 or 16 multiplies or multiply-adds did stop.
* The licenses were read with event `0x28` and unit masks `0x02`, `0x04`, `0x08` and `0x10`. That the last one means license 4 is an inference; `perf` does not name it on Alder Lake.

**Ice Lake: the license makes no difference.** The data fit the same budget of 144 512-bit loads per 128 cycles at both licenses that 512-bit code uses, with or without integer and floating-point operations. Loops with only 128-bit and 256-bit instructions never stopped.

`data/limits-*.csv` has every loop, and `data/fit.py` prints the numbers above.

## Seeing the stops with perf

`./stops spin LOOP` runs one loop for two seconds. Count the cycles in which nothing is dispatched, how many separate stretches they form, and the cycles at license 1 and 3. On Alder Lake:

```
E=event=0xb1,umask=0x1,cmask=1,inv=1
taskset -c 4 perf stat -e cpu_core/cycles/u,cpu_core/$E/u,cpu_core/$E,edge=1/u,cpu_core/event=0x28,umask=0x2/u,cpu_core/event=0x28,umask=0x8/u ./stops spin ymm_4
```

On a server, use `cpu` in place of `cpu_core`. Results:

| | empty cycles | cycles per empty stretch |
|---|---:|---:|
| Alder Lake, `ymm_4` | 22 % | 68, of which 15 empty |
| Alder Lake, `ymm_4_fp` | 0 % | |
| Ice Lake server, `zmm_0` | 43 % | 127, of which 54 empty |
| Sapphire Rapids, `ymm_4` | 12 % | 195, of which 24 empty |
| Sapphire Rapids, `ymm_4_fp` | 0 % | |
| Emerald Rapids, `zmm_3` | 12 % | 95, of which 11 empty |

These are averages over all stretches. On Sapphire and Emerald Rapids they mix many short stops with a few long ones, so they do not show the long period.

## Recording the stops

The processor's branch records hold the cycles between the last 32 branches. With one branch per iteration they cover only about 250 cycles. `-DCOPIES=8` repeats the loop body eight times per branch, for about 2,000 cycles:

```
g++ -O2 -DCOPIES=8 stops.cpp -o stops8
perf record -e cpu/cycles/u -c 1000003 -j any,u ./stops8 spin zmm_3
perf script -F brstack | ./plot.py read
```

This prints one line per sample: the cycles of each piece of work, 64 at full speed. The server graph uses eight copies, the other one a single copy. `./plot.py` draws both from `data/records.json`.

A gap can lie anywhere within its piece of work. That the long ones are single stops shows in recordings with one copy: there, one iteration of 8 cycles sometimes takes 72 or 136. The number of copies also changes the pattern a little: `zmm_3` stops for about 128 cycles with eight copies, and mostly for about 64 with one.

The smaller AWS instances do not offer branch records, so the servers were recorded on bare metal ones.

## How it measures

Each iteration has a chain of eight `not` instructions, which takes 8 cycles, and 16 vector loads. In `ymm_0` to `ymm_4` and `zmm_0` to `zmm_3`, more and more of the loads also add.

The table needs no cycle counter, so it is an estimate: every short run is compared with a run of the bare chain right after it, on the assumption that the clock frequency is the same. Then comes a loop of ordinary instructions; if that is slow, another program is on the core and the run is dropped. `./stops time LOOP` prints how long runs of 1 to 400 iterations take, each after a quiet stretch.

The server rows, and those of the other AWS machines, come from an earlier version of the program. On Alder Lake, Ice Lake and Zen 3+ the two versions agree within 0.07 cycles.

## What this probably is

Intel has patented a mechanism that fits, called Power Virus Protection: count heavy operations and stall the core when there are too many, to limit its peak power.

* [US 9,292,362](https://patents.google.com/patent/US9292362B2/en) counts heavy operations, including loads and stores, over an interval and can stall until the interval ends. This matches Ice Lake.
* [US 12,099,597](https://patents.google.com/patent/US12099597B2/en) adds weights by type and width of operation, and a limit for each power license.

The patents name no products, so the link is an inference. A web search found no earlier public measurement of these stops; if you know one, please open an issue.

It is not the [throttling during license changes](https://arxiv.org/abs/2106.05050) described before. That happens for a short time when a core starts heavier work. These stops go on for as long as the loop runs.

## Limits

* Few machines: one or two of each kind.
* On Sapphire and Emerald Rapids the time between long stops is close to 1,024 cycles, but that number is not proven.
* Close to the limit, some loops stop and slightly heavier ones do not. The reason is unknown.
* Real loops were measured on Alder Lake only.
* The events are for Intel cores of these generations.
