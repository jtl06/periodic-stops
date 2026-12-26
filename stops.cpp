// stops.cpp: shows the periodic stops of recent Intel cores in dense vector loops.
//
//   g++ -O2 stops.cpp -o stops && ./stops            table: cycles per iteration of each loop
//   ./stops time ymm_4                               how long 1, 2, 3, ... iterations take, from a quiet start
//   ./stops spin ymm_4                               runs one loop for 2 seconds, for perf
//
// -DCOPIES=8 repeats the body of each loop eight times per branch, so that branch records reach further.
// With Google Benchmark: g++ -O2 -DUSE_GOOGLE_BENCHMARK stops.cpp -lbenchmark -lpthread
//
// Every loop has eight beats. A beat is one NOT in a dependency chain, so an iteration needs
// at least 8 cycles, plus two vector loads from the L1 cache. The loops differ only in how many
// of the 16 loads also add. All of it fits in 8 cycles, so a loop that takes longer was held back.
//
// Needs x86-64 Linux with AVX2, and GCC or Clang without -masm=intel. The zmm loops run only with AVX-512.

#if !defined(__x86_64__) || !defined(__linux__)
#error "stops.cpp needs x86-64 Linux"
#endif

#include <algorithm>
#include <chrono>
#include <cpuid.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sched.h>
#include <vector>
#include <x86intrin.h>

// One beat: a NOT and two loads. A load is plain (0) or adds to a register as well (1).
#define LOADS                                                                                      \
  ".macro LD w mov add reg off\n"                                                                  \
  ".if \\add\n vpaddq \\w\\reg, \\w\\()14, [rdi + \\off]\n"                                        \
  ".else\n \\mov \\w\\reg, [rdi + \\off]\n .endif\n.endm\n"                                        \
  ".macro PAIR w mov step a b c d base\n"                                                          \
  " not rax\n LD \\w \\mov \\a 0 (\\base+0)*\\step\n LD \\w \\mov \\b 1 (\\base+1)*\\step\n"       \
  " not rax\n LD \\w \\mov \\c 2 (\\base+2)*\\step\n LD \\w \\mov \\d 3 (\\base+3)*\\step\n.endm\n" \
  ".macro BODY w mov step a b c d fp\n"                                                            \
  ".irp n, 0, 4, 8, 12\n PAIR \\w \\mov \\step \\a \\b \\c \\d \\n\n.endr\n"                       \
  ".if \\fp\n vaddps \\w\\()5, \\w\\()14, \\w\\()14\n.endif\n.endm\n"

#ifndef COPIES
#define COPIES 1
#endif
#if COPIES < 1
#error "COPIES must be at least 1"
#endif
#define STR2(x) #x
#define STR(x) STR2(x)

#define LOOP(name, body)                                                                           \
  /* void name(data, iterations) */                                                                \
  ".globl " name "\n.p2align 6\n" name ":\n vpxor xmm14, xmm14, xmm14\n.p2align 6\n"               \
  "1:\n.rept " STR(COPIES) "\n" body "\n.endr\n dec rsi\n jnz 1b\n vzeroupper\n ret\n"

asm(".intel_syntax noprefix\n.text\n" LOADS
    LOOP("chain", ".rept 8\n not rax\n.endr")
    LOOP("scalar", ".rept 8\n not rax\n nop\n nop\n.endr")
    LOOP("ymm_0", "BODY ymm vmovdqa 96 0 0 0 0 0")
    LOOP("ymm_1", "BODY ymm vmovdqa 96 1 0 0 0 0")
    LOOP("ymm_2", "BODY ymm vmovdqa 96 1 0 1 0 0")
    LOOP("ymm_3", "BODY ymm vmovdqa 96 1 1 1 0 0")
    LOOP("ymm_4", "BODY ymm vmovdqa 96 1 1 1 1 0")
    LOOP("ymm_4_fp", "BODY ymm vmovdqa 96 1 1 1 1 1")
    LOOP("zmm_0", "BODY zmm vmovdqa64 128 0 0 0 0 0")
    LOOP("zmm_1", "BODY zmm vmovdqa64 128 1 0 0 0 0")
    LOOP("zmm_2", "BODY zmm vmovdqa64 128 1 0 1 0 0")
    LOOP("zmm_3", "BODY zmm vmovdqa64 128 1 1 1 0 0")
    LOOP("zmm_3_fp", "BODY zmm vmovdqa64 128 1 1 1 0 1")
    ".att_syntax prefix\n");

#define LOOPS(X) X(chain) X(ymm_0) X(ymm_1) X(ymm_2) X(ymm_3) X(ymm_4) X(ymm_4_fp) \
                 X(zmm_0) X(zmm_1) X(zmm_2) X(zmm_3) X(zmm_3_fp)

extern "C" {
#define X(n) void n(const void *, long);
LOOPS(X)
#undef X
void scalar(const void *, long);
}

struct Loop {
  const char *name;
  void (*run)(const void *, long);
};
static const Loop loops[] = {
#define X(n) {#n, n},
    LOOPS(X)
#undef X
};

alignas(4096) static char data[4096];

static bool supported(const Loop &l) {
  if (!strncmp(l.name, "zmm", 3)) return __builtin_cpu_supports("avx512f");
  return __builtin_cpu_supports("avx2");
}

// Everything before it has finished, and nothing after it has started.
static uint64_t now() {
  unsigned x;
  uint64_t t = __rdtscp(&x);
  _mm_lfence();
  return t;
}

static bool has_rdtscp() {
  unsigned a, b, c, d;
  return __get_cpuid(0x80000001, &a, &b, &c, &d) && (d >> 27 & 1);
}

// Stays on the CPU it started on (choose one with taskset).
static int pin() {
  int cpu = sched_getcpu();
  cpu_set_t set;
  CPU_ZERO(&set);
  if (cpu < 0 || cpu >= CPU_SETSIZE) return -1;
  CPU_SET(cpu, &set);
  return sched_setaffinity(0, sizeof set, &set) ? -1 : cpu;
}

static double median(std::vector<double> v) {
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

// Cycles per copy of the loop body (per iteration with one copy), estimated without a cycle counter: each short run of the loop is compared
// with a run of the bare chain (8 cycles per iteration) right after it, so the clock frequency should
// be the same. Then comes a loop of three instructions a cycle without vectors: if it takes more than
// 8 cycles, another program is using the core and the run is dropped. Returns 0 if almost none is left.
static double cycles(const Loop &l) {
  const long n = 2048;
  const int runs = 4000;
  std::vector<double> r;
  l.run(data, 200000);
  for (int i = 0; i < runs; i++) {
    uint64_t a = now();
    l.run(data, n);
    uint64_t b = now();
    chain(data, n);
    uint64_t c = now();
    scalar(data, n);
    uint64_t d = now();
    double bare = double(c - b), check = double(d - c);
    if (check < 1.02 * bare && check > 0.98 * bare) r.push_back(8 * double(b - a) / bare);
  }
  return r.size() < runs / 20 ? 0 : median(r);
}

#ifdef USE_GOOGLE_BENCHMARK
#include <benchmark/benchmark.h>

int main(int argc, char **argv) {
  if (!has_rdtscp() || pin() < 0) return 1;
  for (const Loop &l : loops)
    if (supported(l))
      benchmark::RegisterBenchmark(l.name, [&l](benchmark::State &s) {
        for (auto _ : s) l.run(data, 4096);
        double c = cycles(l);
        if (c > 0) s.counters["cycles_per_iteration"] = c; // the time also depends on the clock frequency
        else s.SkipWithError("another program is using this core");
      });
  benchmark::Initialize(&argc, argv);
  benchmark::RunSpecifiedBenchmarks();
}
#else

// How long do 1, 2, 3, ... iterations take? Every run is a separate call after a quiet stretch of 4,096
// cycles or a little more. Prints estimated cycles, with the call itself: median, 10 % and 90 % of 640 runs.
static void timeline(const Loop &l) {
  const int most = 400, runs = 640;
  static std::vector<double> t[most + 1];
  l.run(data, 200000);
  for (int i = 0; i < runs; i++)
    for (int n = 1; n <= most; n++) {
      chain(data, 512 + i % 128);
      uint64_t a = now();
      l.run(data, n);
      uint64_t b = now();
      chain(data, 512);
      uint64_t c = now();
      t[n].push_back(4096.0 * COPIES * double(b - a) / double(c - b));
    }
  printf("%s, estimated cycles of a whole call\n", l.name);
  if (COPIES > 1) printf("one iteration is %d copies of the body\n", COPIES);
  puts("iterations median p10 p90");
  for (int n = 1; n <= most; n++) {
    std::sort(t[n].begin(), t[n].end());
    printf("%d %.1f %.1f %.1f\n", n, t[n][runs / 2], t[n][runs / 10], t[n][runs * 9 / 10]);
  }
}

static void cpu_name() {
  unsigned r[13] = {}, a = 0, b = 0, c = 0, d = 0;
  for (unsigned i = 0; i < 3; i++)
    __get_cpuid(0x80000002 + i, r + 4 * i, r + 4 * i + 1, r + 4 * i + 2, r + 4 * i + 3);
  __get_cpuid(1, &a, &b, &c, &d);
  printf("%s (family %u, model %u)\n", (char *)r, ((a >> 8) & 15) + ((a >> 20) & 255),
         ((a >> 4) & 15) + ((a >> 12) & 0xf0));
}

// Hybrid processors: the E-cores report core type 0x20.
static bool e_core() {
  unsigned a, b, c, d;
  return __get_cpuid_count(0x1a, 0, &a, &b, &c, &d) && a >> 24 == 0x20;
}

int main(int argc, char **argv) {
  bool spin = argc == 3 && !strcmp(argv[1], "spin"), time = argc == 3 && !strcmp(argv[1], "time");
  if (argc != 1 && !spin && !time) {
    fprintf(stderr, "usage: %s [time LOOP | spin LOOP]\n", argv[0]);
    return 2;
  }
  int cpu = pin();
  if (cpu < 0) {
    perror("cannot stay on one CPU");
    return 1;
  }
  if (!__builtin_cpu_supports("avx2") || (!spin && !has_rdtscp())) {
    fprintf(stderr, "this CPU has no AVX2 or no RDTSCP\n");
    return 1;
  }
  cpu_name();
  printf("CPU %d%s\n", cpu, e_core() ? ", an E-core: choose a P-core with taskset" : "");
  fflush(stdout);

  if (spin || time) {
    for (const Loop &l : loops) {
      if (strcmp(l.name, argv[2]) || !supported(l)) continue;
      if (time) {
        timeline(l);
        return 0;
      }
      auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (std::chrono::steady_clock::now() < end) l.run(data, 100000);
      return 0;
    }
    fprintf(stderr, "no such loop, or not supported here\n");
    return 1;
  }

  if (COPIES > 1) printf("%d copies of the body per iteration; the numbers are for one copy\n", COPIES);
  printf("%-10s %6s %6s %18s\n", "loop", "loads", "adds", COPIES > 1 ? "cycles/copy" : "cycles/iteration");
  const int adds[] = {0, 0, 4, 8, 12, 16, 17, 0, 4, 8, 12, 13}; // the fp loops: one of them floating point
  bool dropped = false, narrow = false;
  for (size_t i = 0; i < sizeof loops / sizeof *loops; i++) {
    if (!supported(loops[i])) continue;
    double c = cycles(loops[i]);
    printf("%-10s %6d %6d ", loops[i].name, i ? 16 : 0, adds[i]);
    if (c > 0) printf("%18.2f\n", c);
    else printf("%18s\n", "-");
    dropped |= !(c > 0);
    narrow |= i == 1 && c > 8.2;
  }
  if (dropped) puts("- : no result, probably because another program is using this core. Try again.");
  if (narrow) puts("ymm_0 is already slower than 8 cycles here, so these numbers cannot tell whether the heavier loops stop.");
  return 0;
}
#endif
