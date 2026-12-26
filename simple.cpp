// Shows how an Ice Lake server core holds back code with many 512-bit loads.
//
//   g++ -O3 -march=native simple.cpp -o simple
//   ./simple
//
// Each test does 16 multiply-adds per iteration. Some of them read their input from memory (always
// in the L1 cache), the others from a register. The core can start 2 multiply-adds and 2 loads per
// cycle, so every test should take 16 / 2 = 8 cycles per iteration.
//
// It does not: past about 1.12 loads per cycle (144 in 128 cycles) the core stops now and then, and
// the last column shows how much of the time it does nothing.

#include <cstdint>
#include <cstdio>
#include <immintrin.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

const long iterations = 10'000'000;
alignas(64) float memory[16 * 16]; // 16 vectors of 16 floats
volatile float result;

// The test: 16 running sums, each gets one multiply-add per iteration.
template <int loads>
void multiply_add() {
  __m512 one = _mm512_set1_ps(1), sum[16];
  for (int i = 0; i < 16; i++) sum[i] = _mm512_set1_ps(i);

  const float *data = memory;
  for (long n = 0; n < iterations; n++) {
    asm("" : "+r"(data)); // "data may have changed": the compiler has to load again each time
#pragma GCC unroll 16
    for (int i = 0; i < 16; i++) {
      __m512 input = i < loads ? _mm512_load_ps(data + 16 * i) : one;
      sum[i] = _mm512_fmadd_ps(input, one, sum[i]); // sum = input * 1 + sum
    }
  }

  // Use the sums, or the compiler would remove the loop.
  __m512 total = sum[0];
  for (int i = 1; i < 16; i++) total = _mm512_add_ps(total, sum[i]);
  result = _mm512_reduce_add_ps(total);
}

// Opens one of the CPU's hardware counters for this program.
int open_counter(uint32_t type, uint64_t event) {
  perf_event_attr a = {};
  a.size = sizeof a;
  a.type = type;
  a.config = event;
  a.exclude_kernel = 1;
  return syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}

long read_counter(int counter) {
  long value = 0;
  if (read(counter, &value, sizeof value) != sizeof value) perror("cannot read the counter");
  return value;
}

int all_cycles, empty_cycles;

void measure(int loads, void (*test)()) {
  test(); // warm up
  long all = read_counter(all_cycles), empty = read_counter(empty_cycles);
  test();
  all = read_counter(all_cycles) - all;
  empty = read_counter(empty_cycles) - empty;

  double cycles = double(all) / iterations;
  printf("%5d %10.2f %17.2f %16.2f %13.0f%%\n", loads, cycles, 16 / cycles, loads / cycles, 100.0 * empty / all);
}

int main() {
  all_cycles = open_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES);
  empty_cycles = open_counter(PERF_TYPE_RAW, 0x18001b1); // cycles in which no instruction starts (Intel)
  if (all_cycles < 0 || empty_cycles < 0) return perror("cannot open the counters"), 1;

  printf("loads     cycles   multiply-adds             loads         empty\n");
  printf("                       per cycle         per cycle        cycles\n");
  measure(0, multiply_add<0>);
  measure(4, multiply_add<4>);
  measure(8, multiply_add<8>);
  measure(10, multiply_add<10>);
  measure(12, multiply_add<12>);
  measure(16, multiply_add<16>);
}
