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

`ymm_4_fp` is `ymm_4` with one `vaddps` added per iteration. **More work, and it is back at full speed.** On this core the license counters show why: the floating-point instruction moves the core to a higher power license, which has a higher limit.

## Results

Cycles per iteration, 8.00 is full speed:

| Core | `ymm_4` | `ymm_4_fp` | `zmm_0` | `zmm_3` | `zmm_3_fp` |
|---|---:|---:|---:|---:|---:|
| Zen 3 (Ryzen 7 7735U, EPYC 7R13) | 8.00 | 8.00 | | | |
| Ice Lake server (Xeon Gold 6314U, Platinum 8375C) | 8.00 | 8.00 | **14.18** | **14.18** | **14.18** |
| Alder Lake P-core (i7-12650H) | **10.41** | 8.01 | | | |
| Sapphire Rapids (Xeon Platinum 8488C) | **9.17** | 8.01 | 8.01 | **9.17** | 8.02 |

What the stops look like, from cycle counters and branch records on a larger set of loops:

| Core | Pattern |
|---|---|
| Ice Lake server | A fixed window of 128 cycles with a fixed budget. With 512-bit loads only, the budget is 144 loads; the rest of the window is empty. |
| Alder Lake P-core | Well over the limit: about 64 to 72 cycles running, then 8 to 32 stopped, almost always a multiple of 4. No fixed window. |
| Sapphire, Emerald and Granite Rapids | Just over the limit: one stop of about 57 cycles roughly every 1,000. Well over it: about 65 to 70 cycles running, then about 14 stopped. |
| Zen 3, Zen 4, Zen 5 | No such stops seen. |

## In Compiler Explorer

It works on [godbolt.org](https://godbolt.org), because the program needs only time stamps.

* **Execution:** paste `stops.cpp` as C++, use GCC with `-O2`, and open an execution pane. Runs land on different machines, so look at the processor name in the first line: Ice Lake and Sapphire Rapids show the stops, the AMD machines do not. Run it again to get another machine. A `-` means another program was using the core.
* **Benchmark:** add the Google Benchmark library and `-O2 -DUSE_GOOGLE_BENCHMARK`. When tested, these ran on Granite Rapids (Xeon 6975P-C). Read the `cycles_per_iteration` counter, not the time, which also depends on the clock frequency. It is approximate there: timing gives higher numbers than the cycle counter gave for similar loops, probably because the clock changes quickly.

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

These are averages. Other short gaps count as stretches too, so the true period can be a little longer.

`./stops trace LOOP` prints the time of consecutive 64-cycle pieces. The time stamps themselves cost 10 to 20 cycles and change the loop, so use it for a look, not for exact numbers.

## How it measures

Each iteration has a chain of eight `not` instructions, which takes 8 cycles, and 16 vector loads. In `ymm_0` to `ymm_4` and `zmm_0` to `zmm_3`, more and more of the loads also add. There is no cycle counter involved: every short run is compared with a run of the bare chain right after it, at the same clock frequency. Then comes a loop of ordinary instructions; if that is slow, another program is on the core and the measurement is dropped.

## What this probably is

Intel has patented a mechanism that fits, called Power Virus Protection: count heavy operations and stall the core when there are too many, to limit its peak power.

* [US 9,292,362](https://patents.google.com/patent/US9292362B2/en) counts heavy operations, including loads and stores, over an interval and can stall until the interval ends. This matches Ice Lake.
* [US 12,099,597](https://patents.google.com/patent/US12099597B2/en) adds weights by type and width of operation, and a limit for each power license.

The patents name no products, so the link is an inference. A web search found no earlier public measurement of these stops; if you know one, please open an issue.

It is not the [throttling during license changes](https://arxiv.org/abs/2106.05050) described before. That happens for a short time when a core starts heavier work. These stops go on for as long as the loop runs.

## Limits

* Few machines: one or two of each kind. Emerald Rapids, Zen 4 and Zen 5 were measured with other loops, not with this program.
* Whether the long period on the newer servers is exactly 1,024 cycles is open.
* Close to the limit, some loops stop and slightly heavier ones do not. The reason is unknown.
* The events are for Intel cores of these generations. Linux on x86-64 only.
