// clock.cpp: do the stops depend on the clock speed? Changes no settings: the clock is often low after a
// short sleep and goes up with work.
//
//   g++ -O2 clock.cpp -o clock && ./clock ymm_4
//
// Runs of 4,096 iterations, sorted by the clock speed during the run. Needs perf_event_open for the cycle counter, whose
// two reads are part of the result (less than 0.1 cycles per iteration in most runs).
#define main stops_main
#include "stops.cpp"
#undef main

#include <linux/perf_event.h>
#include <map>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv) {
  const long n = 4096;
  const Loop *loop = nullptr;
  for (const Loop &l : loops)
    if (argc == 2 && !strcmp(l.name, argv[1]) && supported(l)) loop = &l;
  if (!loop || !has_rdtscp() || pin() < 0) {
    fprintf(stderr, "usage: %s LOOP (one that this CPU supports)\n", argv[0]);
    return 2;
  }
  perf_event_attr attr{};
  attr.size = sizeof attr;
  attr.type = PERF_TYPE_RAW;
  attr.config = 0x3c; // core cycles on Intel
  attr.exclude_kernel = attr.exclude_hv = 1;
  int fd = syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
  if (fd < 0) {
    perror("perf_event_open");
    return 1;
  }
  auto count = [fd] {
    uint64_t v = 0;
    if (read(fd, &v, sizeof v) != sizeof v) exit(1);
    return v;
  };

  auto start = std::chrono::steady_clock::now();
  uint64_t first = now();
  usleep(100000);
  double tsc = double(now() - first) / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();

  std::map<int, std::vector<double>> found; // clock speed in steps of 0.2 GHz
  for (int r = 0; r < 300; r++) {
    usleep(r % 2 ? 20000 : 3000);
    if (r % 3 == 0) // these rounds start with work, so that the clock goes up
      for (uint64_t t = now(); now() - t < 40e6 * tsc;) chain(data, n);
    for (int k = 0; k < 40; k++) {
      uint64_t c0 = count(), t0 = now();
      loop->run(data, n);
      uint64_t t1 = now(), c1 = count();
      if (k) found[int(double(c1 - c0) * tsc / double(t1 - t0) * 5 + .5)].push_back(double(c1 - c0) / n);
    }
  }
  cpu_name();
  printf("%s\n  GHz  cycles/iteration   runs\n", loop->name);
  for (auto &f : found)
    if (f.second.size() >= 20) printf("%5.1f %17.2f %6zu\n", f.first / 5., median(f.second), f.second.size());
}
