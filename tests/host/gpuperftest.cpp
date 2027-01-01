// SPDX-License-Identifier: GPL-3.0-or-later

#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../../gpu/host/gpu_perf.hpp"

static int failures;

static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

namespace {

std::string joined(const std::vector<int>& cpus) {
  std::string out;
  char one[16];
  for (int c : cpus) {
    snprintf(one, sizeof one, out.empty() ? "%d" : ",%d", c);
    out += one;
  }
  return out;
}

struct Fake {
  std::vector<GpuPolicy> policies;
  std::vector<int> allowed;
  std::vector<GpuPerf::Thread> threads;
  bool refuse_nice = false, refuse_cpus = false;
  std::chrono::steady_clock::time_point now{};
  int scans = 0;
  std::vector<std::pair<int32_t, int>> nices;
  std::vector<std::pair<int32_t, std::vector<int>>> pins;
  std::unordered_map<int32_t, std::vector<int>> affinities;
  std::vector<std::string> log;
};

Fake* g;

std::vector<GpuPolicy> seam_policies() { return g->policies; }
std::vector<int> seam_allowed() { return g->allowed; }
std::vector<GpuPerf::Thread> seam_threads() {
  ++g->scans;
  return g->threads;
}
int seam_set_nice(int32_t tid, int nice_val) {
  g->nices.push_back({tid, nice_val});
  if (g->refuse_nice) {
    errno = EPERM;
    return -1;
  }
  return 0;
}
int seam_set_cpus(int32_t tid, const std::vector<int>& cpus) {
  g->pins.push_back({tid, cpus});
  if (g->refuse_cpus) {
    errno = EINVAL;
    return -1;
  }
  g->affinities[tid] = cpus;
  return 0;
}
int seam_get_cpus(int32_t tid, std::vector<int>* cpus) {
  auto it = g->affinities.find(tid);
  if (it == g->affinities.end()) return -1;
  *cpus = it->second;
  return 0;
}
std::chrono::steady_clock::time_point seam_now() { return g->now; }

void seam_say(const char* fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  g->log.push_back(line);
}

GpuPerf::Seams test_seams() {
  GpuPerf::Seams seams;
  seams.policies = seam_policies;
  seams.allowed = seam_allowed;
  seams.threads = seam_threads;
  seams.set_nice = seam_set_nice;
  seams.set_cpus = seam_set_cpus;
  seams.get_cpus = seam_get_cpus;
  seams.now = seam_now;
  return seams;
}

size_t logged(const char* text) {
  size_t n = 0;
  for (const std::string& line : g->log)
    if (line.find(text) != std::string::npos) ++n;
  return n;
}

std::vector<GpuPolicy> sm8735() {
  return {{2035000, {6, 7}}, {2800000, {4, 5}}, {3000000, {1, 2, 3}}, {3210000, {0}}};
}

void test_parse_cpulist() {
  check(joined(gpu_parse_cpulist("0-3,5,7")) == "0,1,2,3,5,7", "a cpulist's ranges and singles");
  check(joined(gpu_parse_cpulist("0-3\n")) == "0,1,2,3", "a cpulist's trailing newline");
  check(joined(gpu_parse_cpulist("5")) == "5", "a one-CPU list");
  check(gpu_parse_cpulist("").empty(), "an empty list names no CPU");
  check(gpu_parse_cpulist("0-2,,").size() == 3, "an empty element between commas is skipped");
}

void test_plan_of_the_phone() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  GpuPlan plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores, "the 8s Gen 4's four clusters are a heterogeneous CPU");
  check(joined(plan.cpus) == "0,1,2,3,4,5", "its P set is the six CPUs above 2.02 GHz");
  check(plan.min_khz == 2035000 && plan.max_khz == 3210000, "the plan keeps the speed range");
  check(plan.why == "the P set is 6 of the 8 CPUs that may run (2035 to 3210 MHz)", "and says so");
}

void test_no_plan() {
  Fake fake;
  g = &fake;
  check(gpu_plan({{2035000, {0, 1, 2, 3}}}, {0, 1, 2, 3}).why ==
            "none (one cluster that may run now: 4 CPUs at 2035000 kHz)",
        "one cluster is no big.LITTLE");
  check(gpu_plan({}, {}).why ==
            "none (no cpufreq policy to read: a virtual CPU, or a kernel without cpufreq)",
        "no policy at all is no placement, and says which");
  check(gpu_plan({{2035000, {0, 1, 2, 3}}}, {4, 5}).why ==
            "none (no cluster of the policies may run in this process's cpuset)",
        "policies this process may not run on are no placement either");
  check(gpu_plan({{2000000, {0, 1, 2, 3}}, {2100000, {4, 5, 6, 7}}}, {0, 1, 2, 3, 4, 5, 6, 7}).why ==
            "none (a symmetric CPU: 8 CPUs at 2000000 kHz)",
        "clusters within a tenth are one speed");
  check(gpu_plan({{1000000, {2, 3, 4, 5, 6, 7}}, {3000000, {0, 1}}}, {0, 1, 2, 3, 4, 5, 6, 7}).why ==
            "none (the P set is 2 of 8 CPUs: fewer than four)",
        "a P set of two is no placement");
}

void test_online_cpus() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5};
  GpuPlan plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "0,1,2,3,4,5",
        "with the 2.02 GHz cluster excluded, full-topology classification keeps all six P cores");
  check(plan.why == "the P set is 6 of the 6 CPUs that may run (2035 to 3210 MHz)",
        "and reports the hardware frequency span");
  fake.allowed = {0, 1, 2, 3, 4, 5, 6};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "0,1,2,3,4,5",
        "one slow CPU left keeps the same six");
  check(plan.why == "the P set is 6 of the 7 CPUs that may run (2035 to 3210 MHz)",
        "over the seven that may run");
}

void test_cpuset_and_online() {
  check(joined(gpu_online({0, 1, 2, 3}, {0, 1, 2, 3})) == "0,1,2,3", "a cpuset that is all online");
  check(joined(gpu_online({0, 1, 2, 3}, {0, 1})) == "0,1", "a cpuset with two CPUs offline");
  check(joined(gpu_online({4, 5, 6, 7}, {0, 1, 2, 3, 4, 5, 6, 7})) == "4,5,6,7",
        "a cpuset narrower than the CPU");
  check(gpu_online({4, 5}, {0, 1, 2, 3}).empty(), "a cpuset of only offline CPUs is empty");
  check(joined(gpu_online({}, {0, 1, 2})) == "0,1,2", "no cpuset read: the online set");
  check(joined(gpu_online({0, 2}, {})) == "0,2", "no online list: the cpuset");
  GpuPlan plan = gpu_plan(sm8735(), gpu_online({6, 7}, {0, 1, 2, 3, 4, 5, 6, 7}));
  check(!plan.has_p_cores, "a cpuset of the E cluster alone has no P set");
  check(plan.why == "none (one cluster that may run now: 2 CPUs at 2035000 kHz)",
        "and says so");
}

void test_log_once() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  perf.init();
  check(logged("the CPU placement: the P set is 6 of the 8 CPUs that may run") == 1,
        "the plan is logged once");
  check(logged("nice -8 on cpu 0-5") == 1, "with the CPUs the frame threads are pinned to");
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "0,1,2,3,4,5", "and kept");

  Fake symmetric;
  g = &symmetric;
  symmetric.policies = {{2000000, {0, 1, 2, 3}}, {2100000, {4, 5, 6, 7}}};
  symmetric.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  GpuPerf other(seam_say, test_seams());
  other.init();
  check(logged("none (a symmetric CPU: 8 CPUs at 2000000 kHz)") == 1, "no placement says why");
  check(!other.has_p_cores(), "and has none");
}

void test_boost_tid() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  check(perf.boost_tid(101, -8, true), "a thread takes the placement");
  check(fake.nices == std::vector<std::pair<int32_t, int>>({{101, -8}}), "its render priority");
  check(fake.pins.size() == 1 && joined(fake.pins[0].second) == "0,1,2,3,4,5",
        "and the six performance CPUs");
  check(perf.boost_tid(102, -8, false), "no pin is asked for on a thread that runs anywhere");
  check(fake.pins.size() == 1, "and none is set");
  fake.refuse_cpus = true;
  check(!perf.boost_tid(103, -8, true), "a refused affinity is no placement");
  check(fake.nices.size() == 3, "though the render priority was taken");
}

void test_placement_scan() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{100, "gpu-host"}, {101, "reims-vgpu.wind"}, {102, "m2v-submit"},
                  {103, "reims-vgpu.grap"}, {104, "display-link"}, {105, "m2v-complete"},
                  {106, "gpu-service"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(100));
  perf.apply_placement();
  check(fake.scans == 1, "the first call scans");
  std::vector<int32_t> placed;
  for (const auto& n : fake.nices) placed.push_back(n.first);
  check(placed == std::vector<int32_t>({101, 102, 104, 105, 106}),
        "the frame threads are the five of the seven");
  check(fake.nices.size() == 5,
        "ambiguous reims-vgpu.grap stays untouched; only frame threads are placed");
  check(placed.size() == 5 && placed.front() == 101 && placed.back() == 106,
        "in the order they are listed");
  int niced = 0;
  for (const auto& n : fake.nices)
    if (n.second == -8) ++niced;
  check(niced == 5, "each gets the render priority");
  check(fake.pins.size() == 5, "each is pinned to the P set");

  fake.now += std::chrono::milliseconds(499);
  perf.apply_placement();
  check(fake.scans == 1 && fake.nices.size() == 5, "a call within 500 ms does not scan");
  fake.now += std::chrono::milliseconds(1);
  perf.apply_placement();
  check(fake.scans == 2, "500 ms after the last scan, another one");
  check(fake.nices.size() == 5, "and no thread is placed twice");

  fake.threads[1].comm = "m2v-submit";
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.nices.size() == 6 && fake.nices[5].first == 101, "a renamed tid is placed again");

  fake.threads.erase(fake.threads.begin() + 1);
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  fake.threads.insert(fake.threads.begin() + 1, {101, "reims-vgpu.wind"});
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.nices.size() == 7 && fake.nices.back().first == 101,
        "a tid that left and came back is placed again");
}

void test_late_frame_workers() {
  using namespace std::chrono;
  Fake fake;
  g = &fake;
  fake.now += seconds(1);
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "m2v-submit"}};
  GpuPerf perf(seam_say, test_seams());
  perf.apply_placement();
  fake.threads.push_back({102, "rvg-ring0-1"});
  fake.threads.push_back({103, "rvg-lane-0x1000"});
  fake.threads.push_back({104, "rvg-compile-1"});

  int requests = 0;
  for (int i = 0; i < 30; ++i) {
    fake.now += milliseconds(100);
    if (perf.refresh_due(3000000)) ++requests;
  }
  check(requests == 0, "cheap 10 Hz pictures leave placement asleep");
  fake.now += milliseconds(100);
  check(!perf.refresh_due(50000000), "half the interval still counts as a sparse update");
  fake.now += milliseconds(100);
  check(!perf.refresh_due(0), "a slow picture with no measured work does not request a scan");
  fake.now += milliseconds(100);
  check(!perf.refresh_due(1000000000), "a stalled guest does not request a scan");
  fake.now += milliseconds(16);
  check(perf.refresh_due(0), "fast pictures request a scan even without swap timing");
  check(fake.scans == 1, "the present thread does not scan");
  perf.apply_placement();
  check(fake.scans == 2 && fake.nices.size() == 4 && fake.pins.size() == 3 &&
            fake.nices[1] == std::make_pair(102, -8) && fake.nices[2] == std::make_pair(103, -8) &&
            fake.nices[3] == std::make_pair(104, GpuPerf::kCompileNice),
        "late ring and lane workers get render priority, the compiler gets background priority unpinned");

  fake.threads[1] = {105, "rvg-ring0-0"};
  requests = 0;
  for (int i = 0; i < 60; ++i) {
    fake.now += milliseconds(8);
    if (perf.refresh_due(4000000)) ++requests;
  }
  check(requests == 0, "a burst of draws coalesces into one request");
  fake.now += milliseconds(20);
  check(perf.refresh_due(4000000), "a sustained animation checks again after half a second");
  perf.apply_placement();
  check(fake.nices.size() == 5 && fake.nices.back().first == 105,
        "the replacement worker is placed once");
}

void test_slow_frame_workers() {
  using namespace std::chrono;
  Fake fake;
  g = &fake;
  fake.now += seconds(1);
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "rvg-lane-0"}};
  GpuPerf perf(seam_say, test_seams());
  perf.apply_placement();
  check(!perf.refresh_due(60000000), "a single expensive picture does not start a scan");
  for (int fps : {10, 15}) {
    fake.threads[0].tid++;
    const auto start = fake.now;
    int requests = 0;
    for (int i = 1; i <= 2 * fps; ++i) {
      fake.now = start + nanoseconds(1000000000LL * i / fps);
      if (perf.refresh_due(60000000)) {
        ++requests;
        check(i == 2 * fps, "slow rendering waits two seconds between scans");
      }
    }
    check(requests == 1, "a sustained slow animation requests a background scan");
    if (requests) perf.apply_placement();
    check(!fake.nices.empty() && !fake.pins.empty() &&
              fake.nices.back() == std::make_pair(fake.threads[0].tid, -8) &&
              fake.pins.back().first == fake.threads[0].tid,
          "the listener places the replacement lane during slow rendering");
  }
  fake.now += milliseconds(450);
  check(!perf.refresh_due(3000000), "a sparse update does not wake the listener");
  fake.now += milliseconds(50);
  check(perf.refresh_due(3000000), "fast rendering resumes the 500 ms scan cadence immediately");
}

void test_service_thread_placement_after_rename() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{100, "gpu-host"}, {101, "gpu-host"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(100));
  perf.apply_placement();
  check(fake.scans == 1 && fake.nices.empty(),
        "a scan before the service thread is named skips it");
  fake.threads[1].comm = "gpu-service";
  check(perf.place_thread(101, "gpu-service"),
        "the service thread places itself directly after the rename");
  check(fake.scans == 1, "without waiting for another full scan");
  check(fake.nices == std::vector<std::pair<int32_t, int>>({{101, -8}}),
        "with the render priority");
  check(fake.pins.size() == 1 && fake.pins[0].first == 101 &&
            joined(fake.pins[0].second) == "0,1,2,3,4,5",
        "and the performance CPUs");
  check(perf.place_thread(101, "gpu-service") && fake.nices.size() == 1 &&
            fake.pins.size() == 1,
        "placing the recorded service thread again is a no-op");
  fake.now += std::chrono::milliseconds(499);
  perf.apply_placement();
  check(fake.scans == 1, "the full scan remains throttled");
  fake.now += std::chrono::milliseconds(1);
  perf.apply_placement();
  check(fake.scans == 2 && fake.nices.size() == 1,
        "a later full scan reuses the recorded service-thread placement");
}

void test_refusal_log() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "reims-vgpu.wind"}};
  fake.refuse_cpus = true;
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  for (int i = 0; i < 6; ++i) {
    fake.now += std::chrono::milliseconds(500);
    perf.apply_placement();
  }
  check(fake.nices.size() == 6, "a refused thread is tried again at each scan");
  check(logged("was refused") == 3, "but logged three times, not every 500 ms");
  check(logged("the CPU placement: the affinity for reims-vgpu.wind (22) on tid 101 was refused; "
               "the next scan tries it again") == 3,
        "with the call, the errno and the thread");
  fake.refuse_cpus = false;
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.nices.size() == 7, "a thread that takes the placement is not asked again");
}

void test_refusal_budgets() {
  {
    Fake fake;
    g = &fake;
    fake.policies = sm8735();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    fake.threads = {{101, "reims-vgpu.wind"}};
    fake.refuse_nice = true;
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    for (int i = 0; i < 6; ++i) {
      fake.now += std::chrono::milliseconds(500);
      perf.apply_placement();
    }
    check(logged("the render priority for reims-vgpu.wind (1) on tid 101 was refused") == 3,
          "a refused render priority is logged three times");
    check(logged("the affinity for") == 0, "and the affinity is not blamed for it");
  }
  {
    Fake fake;
    g = &fake;
    fake.policies = sm8735();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    fake.threads = {{101, "reims-vgpu.wind"}};
    fake.refuse_nice = true;
    fake.refuse_cpus = true;
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    fake.now += std::chrono::milliseconds(500);
    perf.apply_placement();
    check(logged("the affinity for reims-vgpu.wind (22) on tid 101 was refused") == 1,
          "both refused names the affinity");
  }
  {
    Fake fake;
    g = &fake;
    fake.policies = sm8735();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    fake.threads = {{101, "reims-vgpu.wind"}};
    fake.refuse_nice = true;
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    for (int i = 0; i < 4; ++i) {
      fake.now += std::chrono::milliseconds(500);
      perf.apply_placement();
    }
    fake.refuse_nice = false;
    fake.refuse_cpus = true;
    for (int i = 0; i < 4; ++i) {
      fake.now += std::chrono::milliseconds(500);
      perf.apply_placement();
    }
    check(logged("the render priority for") == 3, "three lines for the priority");
    check(logged("the affinity for") == 3, "and three more for the affinity");
  }
}

void test_scan_without_init() {
  Fake fake;
  g = &fake;
  fake.policies = sm8735();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "gpu-service"}};
  GpuPerf perf(seam_say, test_seams());
  perf.apply_placement();
  check(logged("the CPU placement: the P set is 6 of the 8 CPUs that may run") == 1,
        "a scan with no init logs the plan");
  check(perf.has_p_cores(), "and keeps it");
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(logged("the CPU placement: the P set is 6 of the 8 CPUs that may run") == 1,
        "once, however many scans");
}

void test_no_plan_no_scan() {
  Fake fake;
  g = &fake;
  fake.policies = {{2000000, {0, 1, 2, 3}}, {2100000, {4, 5, 6, 7}}};
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "reims-vgpu.wind"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(1));
  perf.apply_placement();
  check(fake.nices.size() == 1 && fake.nices[0].second == -8,
        "a symmetric CPU still gets its frame threads the render priority");
  check(fake.pins.empty(), "and no affinity, a pin to every CPU being none");
}

void test_frame_thread_names() {
  check(GpuPerf::is_frame_thread("reims-vgpu.wind"), "the window thread");
  check(GpuPerf::is_frame_thread("reims-vgpu.windows"), "Linux's 15-byte truncation of it");
  check(!GpuPerf::is_frame_thread("reims-vgpu.grap"), "not the shader compile pool");
  check(GpuPerf::is_frame_thread("m2v-submit") && GpuPerf::is_frame_thread("m2v-complete"),
        "the submissions and their completions");
  check(GpuPerf::is_frame_thread("gpu-service") && GpuPerf::is_frame_thread("display-link") &&
            GpuPerf::is_frame_thread("display-panvk"),
        "the host's service thread, the display relay's, and PanVK's AHB fence thread");
  for (const char* comm : {"rvg-control", "rvg-refresh", "rvg-ring0-0", "rvg-surfaces-0",
                           "rvg-views-0", "rvg-views-12\n", "rvg-into-pages-", "rvg-into-pages-\n",
                           "reims-vgpu.rt-h", "reims-vgpu.rt-h\n", "reims-vgpu.page",
                           "reims-vgpu.page\n", "rvg-lane-0", "rvg-queue-0", "rvg-lane",
                           "rvg-queue\n", "rvg-helper", "rvg-helper\n", "ImageReader-117",
                           "mali-event-hand"}) {
    check(FrameHint::classify_comm(comm) == FrameHint::ThreadKind::kVgpu, comm);
    check(GpuPerf::is_frame_thread(comm), comm);
  }
  for (const char* comm : {"rvg-compile-0", "rvg-views-", "rvg-views-age", "rvg-views-let-g",
                           "rvg-views-0x", "rvg-into-pages", "rvg-shape-age", "rvg-event-waits",
                           "rvg-queuer", "rvg-helpers", "reims-vgpu.rt-", "reims-vgpu.pag",
                           "reims-vgpu.pres"}) {
    check(FrameHint::classify_comm(comm) == FrameHint::ThreadKind::kLibrary, comm);
    check(!GpuPerf::is_frame_thread(comm), comm);
  }
  for (const char* comm : {"mali-utility-wo", "mali-mem-purge", "mali-cmar-backe", "ImageReader"}) {
    check(FrameHint::classify_comm(comm) == FrameHint::ThreadKind::kHost, comm);
    check(!GpuPerf::is_frame_thread(comm), comm);
  }
  check(GpuPerf::is_frame_thread("gpu-client-0"), "guest requests are placed");
  check(!GpuPerf::is_frame_thread("gpu-host") && !GpuPerf::is_frame_thread(""), "and nothing else");
}

std::vector<GpuPolicy> exynos2400() {
  return {{1959000, {0, 1, 2, 3}}, {2592000, {4, 5, 6}}, {2900000, {7, 8}}, {3207000, {9}}};
}

std::vector<GpuPolicy> exynos2400e() {
  return {{1959000, {0, 1, 2, 3}}, {2592000, {4, 5, 6}}, {2900000, {7, 8}}, {3110000, {9}}};
}

std::vector<GpuPolicy> exynos2500() {
  return {{1800000, {0, 1}}, {2360000, {2, 3, 4, 5, 6}}, {2740000, {7, 8}}, {3300000, {9}}};
}

void test_exynos2400_plan() {
  Fake fake;
  g = &fake;
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  fake.policies = exynos2400();
  GpuPlan plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && plan.max_khz == 3207000,
        "Exynos 2400's four clusters are a heterogeneous CPU with a 3.207 GHz prime");
  check(joined(plan.cpus) == "4,5,6,7,8,9", "Exynos 2400 P set is the six CPUs above 1.959 GHz");
  fake.policies = exynos2400e();
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && plan.max_khz == 3110000,
        "Exynos 2400e's four clusters are a heterogeneous CPU with a 3.110 GHz prime");
  check(joined(plan.cpus) == "4,5,6,7,8,9", "Exynos 2400e P set is the same six CPUs");

  fake.allowed = {4, 5, 6, 7, 8, 9};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "4,5,6,7,8,9",
        "Exynos 2400e keeps its six P cores when Android excludes efficiency cores 0-3");
  check(plan.why == "the P set is 6 of the 6 CPUs that may run (1959 to 3110 MHz)",
        "and preserves the full hardware frequency range");

  fake.allowed = {7, 8, 9};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "7,8,9",
        "Exynos 2400e keeps pinning when narrowed to three live P cores");

  fake.allowed = {8, 9};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(!plan.has_p_cores, "fewer than three allowed P cores disables pinning");
  check(plan.why == "none (the live P set is 2 of 2 CPUs: fewer than three)",
        "and reports the live floor");

  fake.policies = exynos2500();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "2,3,4,5,6,7,8,9",
        "Exynos 2500 P set is the eight CPUs above 1.800 GHz");
  fake.allowed = {2, 3, 4, 5, 6, 7, 8, 9};
  plan = gpu_plan(fake.policies, fake.allowed);
  check(plan.has_p_cores && joined(plan.cpus) == "2,3,4,5,6,7,8,9",
        "Exynos 2500 keeps all eight P cores when E cores 0-1 are excluded");
}

void test_dynamic_replan_and_cpuset_reset() {
  Fake fake;
  g = &fake;
  fake.policies = exynos2400e();
  fake.allowed = {0, 1, 2, 3};
  fake.threads = {{101, "reims-vgpu.wind"}, {102, "gpu-client-0"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  check(!perf.has_p_cores(), "background cpuset at startup has no P cores");
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(10));
  perf.apply_placement();
  check(fake.nices.size() == 2 && fake.pins.empty(),
        "frame threads still get render priority without pinning in background cpuset");

  fake.allowed = {4, 5, 6, 7, 8, 9};
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7,8,9",
        "dynamic replan enables P-core placement on foreground resume");
  check(fake.pins.size() == 2 && joined(fake.pins[0].second) == "4,5,6,7,8,9" &&
            joined(fake.pins[1].second) == "4,5,6,7,8,9",
        "cleared boosted_ state re-pins all frame threads onto 4-9");

  fake.affinities[101] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.pins.size() == 3 && fake.pins.back().first == 101 &&
            joined(fake.pins.back().second) == "4,5,6,7,8,9",
        "affinity drift after a cpuset reset re-pins the drifted thread without touching intact ones");
}

void test_deferred_scan_after_throttle() {
  Fake fake;
  g = &fake;
  fake.policies = exynos2400e();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  fake.threads = {{101, "reims-vgpu.wind"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(20));
  perf.apply_placement();
  check(fake.scans == 1 && !perf.has_pending_scan(),
        "initial scan completes with no pending scan");

  fake.threads.push_back({102, "gpu-client-0"});
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(fake.scans == 1 && perf.has_pending_scan(),
        "throttled apply_placement records a pending scan");
  fake.now += std::chrono::milliseconds(399);
  perf.apply_placement();
  check(fake.scans == 1 && perf.has_pending_scan(),
        "pending scan stays set until 500 ms cooldown elapses");

  check(!perf.refresh_due(0), "an idle present before the deadline leaves the scan pending");
  fake.now += std::chrono::milliseconds(100);
  check(perf.refresh_due(0), "even a sparse present picks up a deferred scan after cooldown");
  perf.apply_placement();
  check(fake.scans == 2 && !perf.has_pending_scan(),
        "deferred scan completes after 500 ms and clears pending flag");
  check(fake.pins.size() == 2 && fake.pins.back().first == 102 &&
            joined(fake.pins.back().second) == "4,5,6,7,8,9",
        "burst thread is pinned once the deferred scan runs");
}

std::vector<GpuPolicy> mt6991() {
  return {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}, {3626000, {7}}};
}

void test_mt6991_cpuset_and_hotplug() {
  {
    GpuPlan full = gpu_plan(mt6991(), {0, 1, 2, 3, 4, 5, 6, 7});
    check(full.has_p_cores && joined(full.cpus) == "4,5,6,7",
          "MT6991 full topology pins to all four P cores (4-7)");
    GpuPlan cpuset = gpu_plan(mt6991(), {0, 1, 2, 3, 4, 5, 6});
    check(cpuset.has_p_cores && joined(cpuset.cpus) == "4,5,6",
          "MT6991 with cpuset 0-6 keeps pinning onto the three X4 cores (4-6)");
    check(cpuset.why == "the P set is 3 of the 7 CPUs that may run (2400 to 3626 MHz)",
          "and keeps the full hardware frequency span");
    GpuPlan narrow = gpu_plan(mt6991(), {0, 1, 2, 3, 4, 5});
    check(!narrow.has_p_cores, "MT6991 narrowed to 0-5 (two live P cores) disables pinning");
    check(narrow.why == "none (the live P set is 2 of 6 CPUs: fewer than three)",
          "and names the live P-core floor");
  }

  {
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    fake.threads = {{101, "reims-vgpu.wind"}, {102, "gpu-client-0"}};
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(30));
    perf.apply_placement();
    check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
          "MT6991 starts pinned to 4-7 with all cores online");
    check(joined(fake.affinities[101]) == "4,5,6,7" && joined(fake.affinities[102]) == "4,5,6,7",
          "initial scan pins both frame threads to 4-7");

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
          "hotplugging cpu7 offline retains policy7 in observed topology and pins to 4-6");
    check(joined(fake.affinities[101]) == "4,5,6" && joined(fake.affinities[102]) == "4,5,6",
          "frame threads are re-pinned to 4-6 across single-core hotplug");

    fake.allowed = {0, 1, 2, 3, 4, 5};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(!perf.has_p_cores(), "narrowing to 0-5 disables P-core pinning");
    check(joined(fake.affinities[101]) == "0,1,2,3,4,5" &&
              joined(fake.affinities[102]) == "0,1,2,3,4,5",
          "previously pinned frame threads are unpinned onto 0-5");

    const size_t pins_before = fake.pins.size();
    fake.threads.push_back({103, "m2v-submit"});
    fake.now += std::chrono::milliseconds(500);
    perf.apply_placement();
    check(fake.pins.size() == pins_before,
          "new frame thread while unpinned is not handed an affinity mask");

    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
          "restoring 0-7 re-enables full 4-7 P-core pinning");
    check(joined(fake.affinities[101]) == "4,5,6,7" &&
              joined(fake.affinities[102]) == "4,5,6,7" &&
              joined(fake.affinities[103]) == "4,5,6,7",
          "all frame threads are pinned onto 4-7 once restored");
  }

  {
    Fake fake;
    g = &fake;
    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    check(!perf.has_p_cores(),
          "policy7 already offline before startup cannot be observed from sysfs");

    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
    perf.apply_placement();
    check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
          "once cpu7 comes online, policy7 is observed and pinning enables on 4-7");

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    perf.apply_placement();
    check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
          "a later hotplug offline of cpu7 now remembers policy7 and stays pinned on 4-6");
  }
}

void test_small_pcore_topologies_stay_unpinned() {
  const std::vector<GpuPolicy> three_p_two_cluster = {{1800000, {0, 1, 2, 3, 4}},
                                                      {2600000, {5, 6, 7}}};
  const std::vector<GpuPolicy> three_p_tri_cluster = {
      {1800000, {0, 1, 2, 3, 4}}, {2500000, {5, 6}}, {3000000, {7}}};
  for (const auto& topo : {three_p_two_cluster, three_p_tri_cluster}) {
    GpuPlan full = gpu_plan(topo, {0, 1, 2, 3, 4, 5, 6, 7});
    check(!full.has_p_cores && full.why == "none (the P set is 3 of 8 CPUs: fewer than four)",
          "genuine 3P+5E topology stays unpinned with all cores allowed");
    GpuPlan p_only = gpu_plan(topo, {5, 6, 7});
    check(!p_only.has_p_cores && p_only.why == "none (the P set is 3 of 8 CPUs: fewer than four)",
          "genuine 3P+5E topology stays unpinned even with E cores excluded");
  }

  const std::vector<GpuPolicy> two_p = {{1800000, {0, 1, 2, 3, 4, 5}}, {2600000, {6, 7}}};
  GpuPlan two_p_full = gpu_plan(two_p, {0, 1, 2, 3, 4, 5, 6, 7});
  check(!two_p_full.has_p_cores &&
            two_p_full.why == "none (the P set is 2 of 8 CPUs: fewer than four)",
        "genuine 2P+6E topology stays unpinned with all cores allowed");
  GpuPlan two_p_only = gpu_plan(two_p, {6, 7});
  check(!two_p_only.has_p_cores &&
            two_p_only.why == "none (the P set is 2 of 8 CPUs: fewer than four)",
        "genuine 2P+6E topology stays unpinned even with E cores excluded");

  Fake fake;
  g = &fake;
  fake.policies = three_p_tri_cluster;
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{101, "reims-vgpu.wind"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  perf.apply_placement();
  check(!perf.has_p_cores() && fake.nices.size() == 1 && fake.pins.empty(),
        "3P+5E gets render priority with zero affinity pins");
}

void test_staged_cpu_recovery_while_unpinned() {
  Fake fake;
  g = &fake;
  fake.policies = mt6991();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6};
  fake.threads = {{100, "gpu-host"}, {101, "reims-vgpu.wind"}, {102, "gpu-client-0"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(40));
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
        "MT6991 at 0-6 starts pinned to 4-6");
  check(fake.pins.size() == 2 && joined(fake.affinities[101]) == "4,5,6" &&
            joined(fake.affinities[102]) == "4,5,6" && fake.affinities.count(100) == 0,
        "initial 0-6 scan pins only the two frame threads to 4-6");

  fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
  fake.allowed = {0, 1, 2, 3, 4};
  fake.threads.push_back({103, "m2v-submit"});
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(!perf.has_p_cores(), "shrinking 0-6 to 0-4 disables P-core placement");
  check(fake.pins.size() == 4 && joined(fake.affinities[101]) == "0,1,2,3,4" &&
            joined(fake.affinities[102]) == "0,1,2,3,4",
        "previously pinned workers restore affinity to 0-4");
  check(fake.affinities.count(103) == 0 && fake.affinities.count(100) == 0,
        "never-pinned threads receive zero set_cpus calls at 0-4");

  fake.allowed = {0, 1, 2, 3, 4, 5};
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(!perf.has_p_cores(), "staged expansion 0-4 to 0-5 keeps P-core placement disabled");
  check(fake.pins.size() == 6 && joined(fake.affinities[101]) == "0,1,2,3,4,5" &&
            joined(fake.affinities[102]) == "0,1,2,3,4,5",
        "staged expansion 0-4 to 0-5 refreshes restored masks to 0-5");
  check(fake.affinities.count(103) == 0 && fake.affinities.count(100) == 0,
        "never-pinned threads still receive zero set_cpus calls on 0-4 to 0-5");

  const size_t pins_at_0_5 = fake.pins.size();
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(perf.place_thread(101, "reims-vgpu.wind"), "steady place_thread at 0-5 succeeds");
  check(perf.boost_tid(102, -8, true), "steady boost_tid at 0-5 succeeds");
  check(fake.pins.size() == pins_at_0_5,
        "steady 0-5 makes zero extra set_cpus calls across scan, place_thread, and boost_tid");

  fake.affinities[101] = {0, 1, 2, 3};
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.pins.size() == pins_at_0_5 + 1 && fake.pins.back().first == 101 &&
            joined(fake.affinities[101]) == "0,1,2,3,4,5",
        "drifted restored mask at 0-5 is repaired without touching intact or never-pinned threads");

  fake.threads.erase(fake.threads.begin() + 2);
  fake.affinities.erase(102);
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  fake.threads.insert(fake.threads.begin() + 2, {102, "m2v-complete"});
  fake.allowed = {0, 1, 2, 3, 4};
  fake.now += std::chrono::milliseconds(100);
  const size_t pins_before_shrink = fake.pins.size();
  perf.apply_placement();
  check(fake.pins.size() == pins_before_shrink + 1 && fake.pins.back().first == 101 &&
            joined(fake.affinities[101]) == "0,1,2,3,4" && fake.affinities.count(102) == 0 &&
            fake.affinities.count(103) == 0,
        "dead tid is pruned so a recycled tid spawned while unpinned is never touched by set_cpus");

  fake.policies = mt6991();
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7" &&
            joined(fake.affinities[101]) == "4,5,6,7" &&
            joined(fake.affinities[102]) == "4,5,6,7" &&
            joined(fake.affinities[103]) == "4,5,6,7",
        "returning to 0-7 pins all frame threads back onto 4-7");
}

void test_boost_tid_serialized_with_scan() {
  {
    static GpuPerf* active_perf = nullptr;
    static bool raced_scan_attempted = false;
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.threads = {{101, "reims-vgpu.wind"}, {104, "display-link-rx"}};
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(50));
    auto seams = test_seams();
    seams.set_cpus = [](int32_t tid, const std::vector<int>& cpus) {
      const int rc = seam_set_cpus(tid, cpus);
      if (tid == 104 && active_perf && !raced_scan_attempted) {
        raced_scan_attempted = true;
        g->allowed = {0, 1, 2, 3, 4};
        std::thread([] { active_perf->apply_placement(); }).join();
      }
      return rc;
    };
    GpuPerf perf(seam_say, seams);
    perf.init();
    perf.apply_placement();
    active_perf = &perf;
    raced_scan_attempted = false;
    check(perf.boost_tid(104, -8, true), "direct boost_tid pins display-link-rx under lock");
    active_perf = nullptr;
    check(raced_scan_attempted && fake.scans == 1 && perf.has_pending_scan(),
          "apply_placement racing with boost_tid defers cleanly instead of interleaving");

    perf.apply_placement();
    check(!perf.has_p_cores() && joined(fake.affinities[101]) == "0,1,2,3,4" &&
              joined(fake.affinities[104]) == "0,1,2,3,4",
          "deferred scan after boost_tid restores both scanned and boost_tid threads to 0-4");
    fake.allowed = {0, 1, 2, 3, 4, 5};
    perf.apply_placement();
    check(joined(fake.affinities[101]) == "0,1,2,3,4,5" &&
              joined(fake.affinities[104]) == "0,1,2,3,4,5",
          "subsequent 0-4 to 0-5 expansion refreshes boost_tid thread alongside scanned workers");
  }

  {
    static std::mutex seam_mu;
    static Fake shared;
    shared = Fake{};
    shared.policies = mt6991();
    shared.allowed = {0, 1, 2, 3, 4, 5, 6};
    shared.threads = {{100, "gpu-host"}, {101, "reims-vgpu.wind"}, {104, "display-link-rx"}};
    shared.now = std::chrono::steady_clock::time_point(std::chrono::seconds(60));

    GpuPerf::Seams seams;
    seams.policies = []() {
      std::lock_guard<std::mutex> hold(seam_mu);
      return shared.policies;
    };
    seams.allowed = []() {
      std::lock_guard<std::mutex> hold(seam_mu);
      return shared.allowed;
    };
    seams.threads = []() {
      std::lock_guard<std::mutex> hold(seam_mu);
      ++shared.scans;
      return shared.threads;
    };
    seams.set_nice = [](int32_t tid, int nice_val) {
      std::lock_guard<std::mutex> hold(seam_mu);
      shared.nices.push_back({tid, nice_val});
      return 0;
    };
    seams.set_cpus = [](int32_t tid, const std::vector<int>& cpus) {
      std::lock_guard<std::mutex> hold(seam_mu);
      shared.pins.push_back({tid, cpus});
      shared.affinities[tid] = cpus;
      return 0;
    };
    seams.get_cpus = [](int32_t tid, std::vector<int>* cpus) {
      std::lock_guard<std::mutex> hold(seam_mu);
      auto it = shared.affinities.find(tid);
      if (it == shared.affinities.end()) return -1;
      *cpus = it->second;
      return 0;
    };
    seams.now = []() {
      std::lock_guard<std::mutex> hold(seam_mu);
      return shared.now;
    };
    struct SayLocked {
      static void say(const char* fmt, ...) {
        char line[512];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
        std::lock_guard<std::mutex> hold(seam_mu);
        shared.log.push_back(line);
      }
    };

    GpuPerf perf(&SayLocked::say, seams);
    perf.init();
    perf.apply_placement();
    check(joined(shared.affinities[101]) == "4,5,6" &&
              joined(shared.affinities[104]) == "4,5,6",
          "initial scan pins both frame workers before concurrent churn");
    const std::vector<int> stages[] = {
        {0, 1, 2, 3, 4, 5, 6},
        {0, 1, 2, 3, 4},
        {0, 1, 2, 3, 4, 5},
        {0, 1, 2, 3, 4, 5, 6, 7},
    };
    std::thread booster([&]() {
      for (int i = 0; i < 200; ++i) {
        perf.boost_tid(104, -8, true);
      }
    });
    std::thread scanner([&]() {
      for (int i = 0; i < 200; ++i) {
        {
          std::lock_guard<std::mutex> hold(seam_mu);
          shared.allowed = stages[i % 4];
          shared.now += std::chrono::milliseconds(500);
        }
        perf.apply_placement();
      }
    });
    booster.join();
    scanner.join();

    {
      std::lock_guard<std::mutex> hold(seam_mu);
      shared.allowed = {0, 1, 2, 3, 4};
      shared.now += std::chrono::milliseconds(500);
    }
    perf.apply_placement();
    {
      std::lock_guard<std::mutex> hold(seam_mu);
      shared.allowed = {0, 1, 2, 3, 4, 5};
      shared.now += std::chrono::milliseconds(500);
    }
    perf.apply_placement();
    check(joined(shared.affinities[101]) == "0,1,2,3,4,5" &&
              joined(shared.affinities[104]) == "0,1,2,3,4,5" &&
              shared.affinities.count(100) == 0,
          "concurrent boost_tid and apply_placement settle cleanly onto 0-5 after staged recovery");
  }
}

void test_managed_affinity_recycled_tids_and_client_rename() {
  {
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.threads = {{101, "reims-vgpu.wind"}};
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(70));
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    perf.apply_placement();
    check(perf.boost_tid(105, -8, true), "direct boost_tid pins tid 105 at 0-6");

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4};
    fake.threads = {{101, "rvg-compile-0"}, {105, "rvg-compile-1"}};
    fake.affinities.clear();
    fake.now += std::chrono::milliseconds(100);
    const size_t pins_before_nonframe = fake.pins.size();
    perf.apply_placement();
    check(fake.pins.size() == pins_before_nonframe,
          "non-frame threads on recycled tids receive zero set_cpus calls");

    fake.allowed = {0, 1, 2, 3, 4, 5};
    fake.threads = {{101, "m2v-submit"}, {105, "display-link-rx"}};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(fake.pins.size() == pins_before_nonframe && fake.affinities.empty(),
          "managed_affinity_ pruned non-frame recycled tids across allowed change and boost_tid");
  }

  {
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.threads = {{101, "reims-vgpu.wind"}, {102, "gpu-client-0"}};
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(80));
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    perf.apply_placement();

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    fake.allowed = {0, 1, 2, 3, 4, 5};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(joined(fake.affinities[101]) == "0,1,2,3,4,5" &&
              joined(fake.affinities[102]) == "0,1,2,3,4,5",
          "both frame threads refresh to 0-5 before tid 102 exits");

    fake.threads[1] = {102, "m2v-complete"};
    fake.affinities.erase(102);
    fake.allowed = {0, 1, 2, 3, 4};
    fake.now += std::chrono::milliseconds(100);
    const size_t pins_before = fake.pins.size();
    perf.apply_placement();
    check(fake.pins.size() == pins_before + 1 && fake.pins.back().first == 101 &&
              joined(fake.affinities[101]) == "0,1,2,3,4" && fake.affinities.count(102) == 0,
          "tid recycled as a different frame thread before allowed change gets zero set_cpus calls");
  }

  {
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.threads = {{104, "gpu-client-0"}};
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(90));
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    check(perf.place_thread(104, "gpu-client-0") && joined(fake.affinities[104]) == "4,5,6",
          "gpu-client-0 starts pinned on 4-6");

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(joined(fake.affinities[104]) == "0,1,2,3,4", "gpu-client-0 restores to 0-4");
    fake.threads[0].comm = "display-link-rx";
    check(perf.boost_tid(104, -8, true), "in-place rename to display-link-rx calls boost_tid at 0-4");
    fake.allowed = {0, 1, 2, 3, 4, 5};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(joined(fake.affinities[104]) == "0,1,2,3,4,5",
          "display-link-rx renamed at 0-4 keeps managed_affinity_ and refreshes to 0-5");
  }
  {
    Fake fake;
    g = &fake;
    fake.policies = mt6991();
    fake.allowed = {0, 1, 2, 3, 4, 5, 6};
    fake.threads = {{104, "gpu-client-0"}};
    fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(100));
    GpuPerf perf(seam_say, test_seams());
    perf.init();
    check(perf.place_thread(104, "gpu-client-0"), "gpu-client-0 placed at 0-6");
    fake.threads[0].comm = "display-link-rx";
    check(perf.boost_tid(104, -8, true) && joined(fake.affinities[104]) == "4,5,6",
          "in-place rename to display-link-rx at 0-6 stays pinned to 4-6");

    fake.policies = {{2400000, {0, 1, 2, 3}}, {3300000, {4, 5, 6}}};
    fake.allowed = {0, 1, 2, 3, 4};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(joined(fake.affinities[104]) == "0,1,2,3,4",
          "display-link-rx renamed at 0-6 is not stranded on 4-6 when shrinking to 0-4");
    fake.allowed = {0, 1, 2, 3, 4, 5};
    fake.now += std::chrono::milliseconds(100);
    perf.apply_placement();
    check(joined(fake.affinities[104]) == "0,1,2,3,4,5",
          "display-link-rx renamed at 0-6 refreshes cleanly on 0-4 to 0-5");
  }
}

void test_compile_thread_deprioritized() {
  Fake fake;
  g = &fake;
  fake.policies = {{3532800, {0, 1, 2, 3, 4, 5}}, {4473600, {6, 7}}};
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{201, "m2v-submit"}, {202, "rvg-compile-0"}, {203, "rvg-compile-5"},
                  {204, "reims-vgpu.grap"}, {205, "rvg-views-age"}};
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  check(!perf.has_p_cores(), "2-of-8 prime cluster disables P-core pinning");
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(30));
  perf.apply_placement();
  check(fake.pins.empty(), "neither frame nor compile threads are pinned on 2-prime SoC");
  check(GpuPerf::kCompileNice == 0, "on-demand compile workers stay at normal nice 0");
  check(fake.nices == std::vector<std::pair<int32_t, int>>({
                          {201, -8},
                          {202, GpuPerf::kCompileNice},
                          {203, GpuPerf::kCompileNice},
                      }),
        "rvg-compile-* get normal priority (0), frame threads get nice -8, ambiguous reims-vgpu.grap and age timers stay untouched");
  fake.threads[3].comm = "rvg-lane-0";
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.nices.size() == 4 && fake.nices.back() == std::make_pair(204, -8),
        "renamed rvg-lane-0 gets render priority and unchanged compile threads are not re-niced");
}

void test_compile_thread_refusal() {
  Fake fake;
  g = &fake;
  fake.policies = {{3532800, {0, 1, 2, 3, 4, 5}}, {4473600, {6, 7}}};
  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.threads = {{301, "rvg-compile-0"}};
  fake.refuse_nice = true;
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(40));
  for (int i = 0; i < 4; ++i) {
    fake.now += std::chrono::milliseconds(500);
    perf.apply_placement();
  }
  check(fake.nices.size() == 4, "refused background nice is retried on each scan");
  check(logged("the CPU placement: the background priority for rvg-compile-0 (1) on tid 301 "
               "was refused; the next scan tries it again") == 1,
        "refused background nice is logged once per tid/comm with errno");
  fake.refuse_nice = false;
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.nices.size() == 5 && fake.nices.back() == std::make_pair(301, GpuPerf::kCompileNice),
        "once background nice succeeds it is recorded and not retried again");
}

void test_process_allowed_union() {
  const std::vector<int> all8 = {0, 1, 2, 3, 4, 5, 6, 7};
  check(joined(gpu_process_allowed({{7}, {4, 5, 6, 7}, all8}, all8)) == "0,1,2,3,4,5,6,7",
        "union across process threads ignores a 1-CPU main-thread pin");
  check(joined(gpu_process_allowed({{4, 5, 6, 7}, all8}, all8)) == "0,1,2,3,4,5,6,7",
        "union across process threads ignores a 4-CPU pin on the thread-group leader");
  check(joined(gpu_process_allowed({{7}, all8}, {0, 1, 2, 3, 4, 5, 6})) == "0,1,2,3,4,5,6",
        "offline prime core is still removed by online intersection");
  check(joined(gpu_process_allowed({{0, 1}, {0, 1, 2, 3}, {2, 3}}, all8)) == "0,1,2,3",
        "process-wide background cpuset narrowing is preserved");
  check(joined(gpu_process_allowed({}, {0, 1, 2})) == "0,1,2",
        "empty thread mask list falls back to online CPUs");
  check(joined(gpu_process_allowed({{3, 1}, {1, 0}}, {})) == "0,1,3",
        "empty online list returns sorted deduplicated thread union");

  Fake fake;
  g = &fake;
  fake.policies = {{2200000, {0, 1, 2, 3}}, {3250000, {4, 5, 6}}, {3400000, {7}}};
  fake.threads = {{100, "libgpuhost.so"}, {101, "gpu-service"}, {102, "m2v-submit"},
                  {103, "rvg-compile-0"}};
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(50));

  std::vector<int> main_mask = all8;
  std::vector<int> worker_mask = all8;
  fake.allowed = gpu_process_allowed({main_mask, {4, 5, 6, 7}, worker_mask}, all8);
  GpuPerf perf(seam_say, test_seams());
  perf.init();
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
        "MT6899 starts pinned to 4-7");
  check(joined(fake.affinities[101]) == "4,5,6,7" && joined(fake.affinities[102]) == "4,5,6,7",
        "frame threads pinned to 4-7");
  const size_t pins_after_init = fake.pins.size();

  for (const std::vector<int>& leader_pin :
       std::vector<std::vector<int>>{{7}, {4, 5, 6, 7}, {7}, all8, {7}}) {
    main_mask = leader_pin;
    fake.allowed = gpu_process_allowed({main_mask, fake.affinities[101], worker_mask}, all8);
    fake.now += std::chrono::milliseconds(500);
    perf.apply_placement();
  }
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
        "thread-group leader single-core pins keep MT6899 P-core placement stable");
  check(logged("1 of 1 CPUs") == 0, "no false 1-CPU placement drop logged");
  check(fake.pins.size() == pins_after_init,
        "frame threads are neither squeezed onto 1 core nor repinned during leader pins");

  main_mask = {0, 1, 2, 3};
  worker_mask = {0, 1, 2, 3};
  fake.affinities[101] = {0, 1, 2, 3};
  fake.affinities[102] = {0, 1, 2, 3};
  fake.allowed = gpu_process_allowed({main_mask, fake.affinities[101], worker_mask}, all8);
  fake.now += std::chrono::milliseconds(100);
  perf.apply_placement();
  check(!perf.has_p_cores(), "process-wide background cpuset still disables P-core pinning");
}

void test_self_allowed_ignores_main_thread_pin() {
  cpu_set_t orig_mask;
  CPU_ZERO(&orig_mask);
  if (sched_getaffinity(0, sizeof orig_mask, &orig_mask) != 0) return;

  const std::vector<int> initial = GpuPerf::self_allowed();
  if (initial.size() < 2) return;

  std::mutex m;
  std::condition_variable cv;
  bool ready = false, stop = false;
  std::thread sibling([&] {
    std::unique_lock<std::mutex> lk(m);
    ready = true;
    cv.notify_one();
    cv.wait(lk, [&] { return stop; });
  });
  {
    std::unique_lock<std::mutex> lk(m);
    cv.wait(lk, [&] { return ready; });
  }

  cpu_set_t one;
  CPU_ZERO(&one);
  CPU_SET(initial[0], &one);
  const bool pinned = sched_setaffinity(0, sizeof one, &one) == 0;
  std::vector<int> status_cpus;
  std::vector<int> process_cpus;
  if (pinned) {
    if (FILE* f = fopen("/proc/self/status", "r")) {
      char line[512];
      while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "Cpus_allowed_list:", 18) != 0) continue;
        status_cpus = gpu_parse_cpulist(line + 18);
        break;
      }
      fclose(f);
    }
    process_cpus = GpuPerf::self_allowed();
    sched_setaffinity(0, sizeof orig_mask, &orig_mask);
  }
  {
    std::lock_guard<std::mutex> lk(m);
    stop = true;
  }
  cv.notify_one();
  sibling.join();

  if (pinned) {
    check(status_cpus.size() == 1 && status_cpus[0] == initial[0],
          "/proc/self/status narrows to 1 CPU when only the main thread is pinned");
    check(process_cpus == initial,
          "GpuPerf::self_allowed() retains full process CPUs while main thread is pinned to 1 CPU");
  }
}

void test_restricted_cpuset_burst_caches_allowed() {
  struct ProbeFake {
    std::vector<GpuPolicy> policies;
    std::vector<int> online;
    std::vector<int32_t> tids;
    std::vector<int> status_cpus;
    std::vector<GpuPerf::Thread> threads;
    std::unordered_map<int32_t, std::vector<int>> affinities;
    std::chrono::steady_clock::time_point now{};
    int task_scans = 0;
    int tids_visited = 0;
    int get_cpu_calls = 0;
    int thread_scans = 0;
    std::vector<std::string> log;
  };
  static ProbeFake* pf = nullptr;

  ProbeFake fake;
  pf = &fake;
  fake.policies = {{2200000, {0, 1, 2, 3}}, {3000000, {4, 5, 6}}, {3250000, {7}}};
  fake.online = {0, 1, 2, 3, 4, 5, 6, 7};
  const std::vector<int> fg = {0, 1, 2, 3, 4, 5, 6};
  fake.threads = {{100, "reims-vgpu.wind"}, {101, "gpu-service"}};
  fake.tids.push_back(100);
  fake.tids.push_back(101);
  fake.affinities[100] = fg;
  fake.affinities[101] = fg;
  for (int32_t tid = 200; tid < 262; ++tid) {
    fake.tids.push_back(tid);
    fake.affinities[tid] = fg;
  }

  GpuPerf::Seams seams;
  seams.policies = []() { return pf->policies; };
  seams.online_cpus = []() { return pf->online; };
  seams.for_each_task_tid = [](bool (*visit)(int32_t tid, void* ctx), void* ctx) {
    ++pf->task_scans;
    for (int32_t tid : pf->tids) {
      ++pf->tids_visited;
      if (!visit(tid, ctx)) break;
    }
  };
  seams.status_cpus = []() { return pf->status_cpus; };
  seams.threads = []() {
    ++pf->thread_scans;
    return pf->threads;
  };
  seams.set_nice = [](int32_t, int) { return 0; };
  seams.set_cpus = [](int32_t tid, const std::vector<int>& cpus) {
    pf->affinities[tid] = cpus;
    return 0;
  };
  seams.get_cpus = [](int32_t tid, std::vector<int>* cpus) {
    ++pf->get_cpu_calls;
    auto it = pf->affinities.find(tid);
    if (it == pf->affinities.end()) return -1;
    *cpus = it->second;
    return 0;
  };
  seams.now = []() { return pf->now; };
  struct LogSink {
    static void say(const char* fmt, ...) {
      char line[512];
      va_list ap;
      va_start(ap, fmt);
      vsnprintf(line, sizeof line, fmt, ap);
      va_end(ap);
      pf->log.push_back(line);
    }
  };

  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(10));
  GpuPerf perf(&LogSink::say, seams);
  perf.init();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
        "MT6899 restricted 0-6 cpuset plans P cores 4-6 via task_tids/get_cpus");
  check(fake.task_scans == 1, "init() performs one full task_tids scan");

  perf.apply_placement();
  check(fake.task_scans == 2 && fake.thread_scans == 1,
        "initial apply_placement() refreshes allowed CPUs and pins frame threads");
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();

  const int scans_before_burst = fake.task_scans;
  const int get_cpus_before_burst = fake.get_cpu_calls;
  const int thread_scans_before_burst = fake.thread_scans;

  for (int i = 0; i < 20; ++i) {
    fake.now += std::chrono::milliseconds(10);
    perf.apply_placement();
  }
  for (int32_t i = 0; i < 10; ++i) {
    const int32_t tid = 300 + i;
    fake.tids.push_back(tid);
    fake.affinities[tid] = fg;
    fake.now += std::chrono::milliseconds(10);
    check(perf.place_thread(tid, "gpu-client-" + std::to_string(i)),
          "place_thread() succeeds during restricted-cpuset burst");
  }
  check(fake.task_scans == scans_before_burst,
        "QueueCreate and place_thread bursts do not re-enumerate /proc/self/task on stable 0-6 cpuset");
  check(fake.thread_scans == thread_scans_before_burst,
        "apply_placement() cooldown still suppresses full thread scans during burst");
  check(fake.get_cpu_calls - get_cpus_before_burst == 30,
        "30-call restricted-cpuset burst performs only O(1) witness affinity checks");

  fake.affinities[200] = {6};
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(fake.task_scans == scans_before_burst + 1,
        "single-thread pin on witness falls back to one full scan");
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
        "single-thread pin on witness keeps P-core placement intact");
  const int scans_after_pin = fake.task_scans;
  for (int i = 0; i < 5; ++i) {
    fake.now += std::chrono::milliseconds(10);
    perf.apply_placement();
  }
  check(fake.task_scans == scans_after_pin,
        "subsequent burst calls stay cached on the replacement unpinned witness");

  fake.affinities.erase(201);
  fake.tids.erase(std::remove(fake.tids.begin(), fake.tids.end(), 201), fake.tids.end());
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(fake.task_scans == scans_after_pin + 1 && perf.has_p_cores(),
        "exited witness falls back to one full scan and keeps placement stable");

  const std::vector<int> bg = {0, 1, 2, 3};
  for (auto& kv : fake.affinities) kv.second = bg;
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(!perf.has_p_cores(),
        "process-wide background cpuset 0-3 is detected immediately inside cooldown");

  for (auto& kv : fake.affinities) kv.second = fg;
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
        "foreground cpuset resume 0-6 is detected immediately inside cooldown");

  const int scans_before_online = fake.task_scans;
  fake.online = {0, 1, 2, 3, 4, 5, 6};
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(fake.task_scans == scans_before_online + 1,
        "online CPU mask change invalidates cached allowed CPUs inside cooldown");

  fake.online = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  const int scans_before_expiry = fake.task_scans;
  fake.affinities[260] = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.task_scans == scans_before_expiry + 1,
        "eligible scan after 500 ms cooldown refreshes the full allowed union");
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
        "cooldown-expiry refresh picks up widened 0-7 cpuset");

  fake.tids.clear();
  fake.affinities.clear();
  fake.status_cpus = {0, 1, 2, 3, 4, 5, 6};
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6",
        "empty task enumeration falls back to status_cpus");
  fake.status_cpus = {0, 1, 2, 3};
  fake.now += std::chrono::milliseconds(10);
  perf.apply_placement();
  check(!perf.has_p_cores(),
        "status_cpus fallback does not cache stale allowed CPUs without live witnesses");

  fake.tids.clear();
  fake.affinities.clear();
  fake.online = {0, 1, 2, 3, 4, 5, 6, 7};
  for (int32_t tid = 400; tid < 464; ++tid) {
    fake.tids.push_back(tid);
    fake.affinities[tid] = fake.online;
  }
  const int visited_before_unrestricted = fake.tids_visited;
  fake.now += std::chrono::milliseconds(500);
  perf.apply_placement();
  check(fake.tids_visited - visited_before_unrestricted == 1,
        "unrestricted first thread stops incremental task enumeration immediately");
  check(perf.has_p_cores() && joined(perf.p_cpus()) == "4,5,6,7",
        "unrestricted early exit still plans all four MT6899 P cores");
}

void test_live_default_seams_placement() {
  cpu_set_t orig_mask;
  CPU_ZERO(&orig_mask);
  if (sched_getaffinity(0, sizeof orig_mask, &orig_mask) != 0) return;

  const std::vector<int> initial = GpuPerf::self_allowed();
  if (initial.size() < 2) return;

  std::mutex m;
  std::condition_variable cv;
  bool ready = false, stop = false;
  std::thread sibling([&] {
    std::unique_lock<std::mutex> lk(m);
    ready = true;
    cv.notify_one();
    cv.wait(lk, [&] { return stop; });
  });
  {
    std::unique_lock<std::mutex> lk(m);
    cv.wait(lk, [&] { return ready; });
  }

  cpu_set_t one;
  CPU_ZERO(&one);
  CPU_SET(initial[0], &one);
  const bool pinned = sched_setaffinity(0, sizeof one, &one) == 0;

  struct QuietSink {
    static void say(const char*, ...) {}
  };
  GpuPerf perf(&QuietSink::say);
  perf.init();
  const std::vector<int> after_init = perf.allowed_cpus();
  perf.apply_placement();
  for (int i = 0; i < 5; ++i) perf.apply_placement();
  const std::vector<int> after_burst = perf.allowed_cpus();

  if (pinned) sched_setaffinity(0, sizeof orig_mask, &orig_mask);
  {
    std::lock_guard<std::mutex> lk(m);
    stop = true;
  }
  cv.notify_one();
  sibling.join();

  if (pinned) {
    check(after_init == initial,
          "live GpuPerf default seams retain full process CPUs while main thread is pinned to 1 CPU");
    check(after_burst == initial,
          "live GpuPerf witness cache keeps full process CPUs across cooldown burst under leader pin");
  } else {
    check(!after_burst.empty(), "live GpuPerf default seams complete init and cooldown burst cleanly");
  }
}

void test_mt6899_no_import_worker_placement() {
  Fake fake;
  g = &fake;
  fake.policies = {{2200000, {0, 1, 2, 3}}, {3000000, {4, 5, 6}}, {3250000, {7}}};
  fake.allowed = {0, 1, 2, 3, 4, 5, 6};
  fake.threads = {
      {101, "reims-vgpu.rt-h"},
      {102, "rvg-into-pages-"},
      {103, "reims-vgpu.page"},
      {104, "rvg-views-0"},
      {105, "rvg-views-age"},
      {106, "rvg-views-let-g"},
      {107, "reims-vgpu.pres"},
      {108, "rvg-compile-0"},
  };
  for (const auto& t : fake.threads) fake.affinities[t.tid] = fake.allowed;

  GpuPerf perf(seam_say, test_seams());
  perf.init();
  fake.now = std::chrono::steady_clock::time_point(std::chrono::seconds(1));
  perf.apply_placement();

  auto nice_of = [&](int32_t tid) -> int {
    int last = 0;
    for (const auto& [id, val] : fake.nices)
      if (id == tid) last = val;
    return last;
  };
  for (int32_t tid : {101, 102, 103, 104}) {
    check(nice_of(tid) == -8 && joined(fake.affinities[tid]) == "4,5,6",
          "MT6899 restricted 0-6 cpuset boosts and pins completion-handoff, staged-copy, and views workers onto 4-6");
  }
  for (int32_t tid : {105, 106, 107}) {
    check(nice_of(tid) == 0 && joined(fake.affinities[tid]) == "0,1,2,3,4,5,6",
          "background views-age, views-let-go, and reims-vgpu.pres stay unboosted and unpinned");
  }
  check(nice_of(108) == GpuPerf::kCompileNice && joined(fake.affinities[108]) == "0,1,2,3,4,5,6",
        "rvg-compile-0 stays at nice +4 without P-core pin");

  fake.allowed = {0, 1, 2, 3, 4, 5, 6, 7};
  fake.now += std::chrono::seconds(1);
  perf.apply_placement();
  for (int32_t tid : {101, 102, 103, 104}) {
    check(joined(fake.affinities[tid]) == "4,5,6,7",
          "MT6899 full 0-7 cpuset repairs completion-handoff, staged-copy, and views workers onto 4-7");
  }
}

}

int main() {
  test_parse_cpulist();
  test_plan_of_the_phone();
  test_no_plan();
  test_online_cpus();
  test_cpuset_and_online();
  test_log_once();
  test_boost_tid();
  test_placement_scan();
  test_late_frame_workers();
  test_slow_frame_workers();
  test_service_thread_placement_after_rename();
  test_refusal_log();
  test_refusal_budgets();
  test_scan_without_init();
  test_no_plan_no_scan();
  test_frame_thread_names();
  test_exynos2400_plan();
  test_dynamic_replan_and_cpuset_reset();
  test_deferred_scan_after_throttle();
  test_mt6991_cpuset_and_hotplug();
  test_small_pcore_topologies_stay_unpinned();
  test_staged_cpu_recovery_while_unpinned();
  test_boost_tid_serialized_with_scan();
  test_managed_affinity_recycled_tids_and_client_rename();
  test_compile_thread_deprioritized();
  test_compile_thread_refusal();
  test_process_allowed_union();
  test_self_allowed_ignores_main_thread_pin();
  test_restricted_cpuset_burst_caches_allowed();
  test_live_default_seams_placement();
  test_mt6899_no_import_worker_placement();
  printf("%s: %d failure(s)\n", failures ? "FAIL" : "ok", failures);
  return failures != 0;
}
