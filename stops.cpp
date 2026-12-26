// stops.cpp: shows the periodic stops of recent Intel cores in dense vector loops.
//
//   g++ -O2 stops.cpp -o stops && ./stops            table: cycles per iteration of each loop
//   ./stops trace ymm_4                              times of consecutive 64-cycle pieces
//   ./stops spin ymm_4                               runs one loop for 2 seconds, for perf stat
//
// With Google Benchmark: g++ -O2 -DUSE_GOOGLE_BENCHMARK stops.cpp -lbenchmark -lpthread
//
// Every loop has eight beats. A beat is one NOT in a dependency chain, so an iteration needs
// at least 8 cycles, plus two vector loads from the L1 cache. The loops differ only in how many
// of the 16 loads also add. All of it fits in 8 cycles, so a loop that takes longer was held back.
//
// Needs x86-64 Linux with AVX2; the zmm loops run only with AVX-512.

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

#define LOOP(name, body)                                                                           \
  /* void name(data, iterations) */                                                                \
  ".globl " name "\n.p2align 6\n" name ":\n vpxor xmm14, xmm14, xmm14\n.p2align 6\n"               \
  "1:\n" body "\n dec rsi\n jnz 1b\n vzeroupper\n ret\n"                                           \
  /* void name_t(data, pieces, stamps): a time stamp after every 8 iterations */                   \
  ".globl " name "_t\n.p2align 6\n" name "_t:\n mov r8, rdx\n vpxor xmm14, xmm14, xmm14\n"         \
  ".p2align 6\n1:\n.rept 8\n" body "\n.endr\n"                                                     \
  " rdtsc\n mov [r8], eax\n add r8, 4\n dec rsi\n jnz 1b\n vzeroupper\n ret\n"

asm(".intel_syntax noprefix\n.text\n" LOADS
    LOOP("chain", ".rept 8\n not rax\n.endr")
    LOOP("scalar", ".rept 8\n not rax\n nop\n nop\n nop\n.endr")
    LOOP("ymm_0", "BODY ymm vmovdqa 96 0 0 0 0 0")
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

#define LOOPS(X) X(chain) X(ymm_0) X(ymm_2) X(ymm_3) X(ymm_4) X(ymm_4_fp) \
                 X(zmm_0) X(zmm_1) X(zmm_2) X(zmm_3) X(zmm_3_fp)

extern "C" {
#define X(n) void n(const void *, long); void n##_t(const void *, long, uint32_t *);
LOOPS(X)
#undef X
void scalar(const void *, long);
}

struct Loop {
  const char *name;
  void (*run)(const void *, long);
  void (*trace)(const void *, long, uint32_t *);
};
static const Loop loops[] = {
#define X(n) {#n, n, n##_t},
    LOOPS(X)
#undef X
};

alignas(4096) static char data[4096];

static bool supported(const Loop &l) {
  if (!strncmp(l.name, "zmm", 3)) return __builtin_cpu_supports("avx512f");
  return __builtin_cpu_supports("avx2");
}

static uint64_t now() { unsigned x; return __rdtscp(&x); }

static double median(std::vector<double> v) {
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

// Cycles per iteration without a cycle counter: each short run of the loop is compared with a run
// of the bare chain (8 cycles per iteration) right after it, at the same clock frequency. Then
// comes a loop of four instructions a cycle without vectors: if it takes more than 8 cycles, another
// program is using the core and the measurement is dropped. Returns 0 if almost nothing is left.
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
  for (const Loop &l : loops)
    if (supported(l))
      benchmark::RegisterBenchmark(l.name, [&l](benchmark::State &s) {
        for (auto _ : s) l.run(data, 4096);
        s.counters["cycles_per_iteration"] = cycles(l); // the time also depends on the clock frequency
      });
  benchmark::Initialize(&argc, argv);
  benchmark::RunSpecifiedBenchmarks();
}
#else

static void cpu_name() {
  unsigned r[13] = {}, a = 0, b = 0, c = 0, d = 0;
  for (unsigned i = 0; i < 3; i++)
    __get_cpuid(0x80000002 + i, r + 4 * i, r + 4 * i + 1, r + 4 * i + 2, r + 4 * i + 3);
  __get_cpuid(1, &a, &b, &c, &d);
  printf("%s (family %u, model %u)\n", (char *)r, ((a >> 8) & 15) + ((a >> 20) & 255),
         ((a >> 4) & 15) + ((a >> 12) & 0xf0));
}

int main(int argc, char **argv) {
  int cpu = sched_getcpu();
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  sched_setaffinity(0, sizeof set, &set);
  memset(data, 0, sizeof data);
  cpu_name();

  if (argc == 3) {
    for (const Loop &l : loops) {
      if (strcmp(l.name, argv[2]) || !supported(l)) continue;
      if (!strcmp(argv[1], "spin")) {
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (std::chrono::steady_clock::now() < end) l.run(data, 100000);
        return 0;
      }
      const int n = 4096;
      static uint32_t t[n], u[n];
      for (int i = 0; i < 200; i++) l.trace(data, n, t);
      chain_t(data, n, u);
      std::vector<double> v;
      for (int i = 1; i < n; i++) v.push_back(u[i] - u[i - 1]);
      double tick = 64 / median(v);
      printf("%s: cycles for each 8 iterations (64 at full speed)\n", l.name);
      for (int i = n - 160; i < n; i++)
        printf("%4.0f%s", (t[i] - t[i - 1]) * tick, (i - n) % 20 == -1 ? "\n" : "");
      return 0;
    }
    fprintf(stderr, "no such loop, or not supported here\n");
    return 1;
  }

  printf("%-10s %6s %6s %18s\n", "loop", "loads", "adds", "cycles/iteration");
  const int adds[] = {0, 0, 8, 12, 16, 16, 0, 4, 8, 12, 12};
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
  if (dropped) puts("- : no result, another program is using this core. Try again.");
  if (narrow) puts("ymm_0 is slow: this core cannot do two 256-bit loads a cycle (Zen 1), or is shared.");
}
#endif
