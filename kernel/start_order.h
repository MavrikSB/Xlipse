// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string_view>

#include "cpu_topo.h"

namespace idroid::start_order {

constexpr int64_t kStartMs = 60000;
constexpr int64_t kLateMs = 180000;
constexpr int64_t kLookMs = 5000;
constexpr int64_t kLongestMs = 600000;

inline bool quiet(int64_t cpu_ms, int64_t wall_ms) { return cpu_ms * 50 < wall_ms; }

inline std::atomic<int64_t>* began;

inline int64_t coarse_ms() {
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
  return int64_t{ts.tv_sec} * 1000 + ts.tv_nsec / 1000000;
}

inline int64_t left_ms(int64_t start, int64_t now, int64_t length = kStartMs) {
  const int64_t left = start + length - now;
  return left > 0 && left <= length ? left : 0;
}
inline int64_t left_ms(int64_t length = kStartMs) {
  return began ? left_ms(began->load(std::memory_order_relaxed), coarse_ms(), length) : 0;
}

enum class Part : uint8_t { kUsual = 0, kFirst, kLater, kLast };

inline Part part_of(std::string_view path) {
  static constexpr std::string_view kFirst[] = {
      "notifyd", "runningboardd", "cfprefsd", "backboardd", "lsd", "launchd",
      "biomed", "localizationswitcherd",
      "chronod",
  };
  static constexpr std::string_view kLater[] = {
      "CallHistorySyncHelper", "IMDPersistenceAgent", "SafariBookmarksSyncAgent",
      "ScreenTimeAgent", "TrustedPeersHelper", "accountsd", "akd", "amsaccountsd",
      "appleaccountd", "appstored", "asd", "assistantd", "calaccessd", "cdpd", "cloudd",
      "cloudphotod", "contactsd", "contextstored", "coreduetd", "coreidvd", "corespeechd",
      "dataaccessd", "dmd", "duetexpertd", "eligibilityd", "facetimemessagestored",
      "fileproviderd", "financed", "findmydeviced", "findmylocated", "generativeexperiencesd",
      "healthd", "homed", "identityservicesd", "imagent", "itunesstored",
      "jetpackassetd", "linkd", "localspeechrecognition", "locationd", "mapssyncd",
      "mediaanalysisd", "mobileassetd", "mstreamd", "nsurlsessiond", "passd", "photoanalysisd",
      "rapportd", "remindd", "searchd", "searchpartyd", "sharingd", "siriactionsd", "sirittsd",
      "spaceattributiond", "storekitd", "syncdefaultsd",
  };
  if (path.empty() || path[0] != '/') return Part::kUsual;
  const std::string_view name = path.substr(path.rfind('/') + 1);
  for (std::string_view n : kFirst)
    if (name == n) return Part::kFirst;
  for (std::string_view n : kLater)
    if (name == n) return Part::kLater;
  return Part::kUsual;
}

inline bool few_cpus(const cpu_topo::Info& topo, const cpu_set_t& allowed, cpu_set_t* few) {
  CPU_ZERO(few);
  if (!topo.heterogeneous) return false;
  for (int c = 0; c < topo.total && CPU_COUNT(few) < 2; ++c)
    if (CPU_ISSET(c, &topo.e_mask) && CPU_ISSET(c, &allowed)) CPU_SET(c, few);
  return CPU_COUNT(few) == 2;
}

struct Affinity {
  int (*get)(pid_t, size_t, cpu_set_t*) = sched_getaffinity;
  int (*set)(pid_t, size_t, const cpu_set_t*) = sched_setaffinity;
};

inline bool confine(const cpu_topo::Info& topo, cpu_set_t* few, const Affinity& sys = {}) {
  cpu_set_t was, all, now;
  if (sys.get(0, sizeof was, &was) || !few_cpus(topo, was, few) ||
      sys.set(0, sizeof topo.all_mask, &topo.all_mask))
    return false;
  if (sys.get(0, sizeof all, &all) || !CPU_EQUAL(&all, &was)) {
    sys.set(0, sizeof was, &was);
    return false;
  }
  if (sys.set(0, sizeof *few, few)) return false;
  if (!sys.get(0, sizeof now, &now) && CPU_EQUAL(&now, few)) return true;
  sys.set(0, sizeof topo.all_mask, &topo.all_mask);
  return false;
}

inline bool move_thread(const cpu_set_t& few, const cpu_set_t& to, pid_t tid, const Affinity& sys = {}) {
  cpu_set_t now, both;
  if (sys.get(tid, sizeof now, &now)) return false;
  CPU_AND(&both, &now, &few);
  if (!CPU_EQUAL(&both, &now)) return false;
  return sys.set(tid, sizeof to, &to) == 0;
}
inline bool release_thread(const cpu_topo::Info& topo, const cpu_set_t& few, pid_t tid, const Affinity& sys = {}) {
  return move_thread(few, topo.all_mask, tid, sys);
}

inline void move_all(const cpu_set_t& few, const cpu_set_t& to) {
  if (CPU_EQUAL(&few, &to)) return;
  for (int pass = 0, found = 1; found && pass < 16; ++pass) {
    found = 0;
    DIR* tasks = opendir("/proc/self/task");
    if (!tasks) return;
    while (dirent* e = readdir(tasks)) {
      const int tid = atoi(e->d_name);
      if (tid > 0 && move_thread(few, to, tid)) ++found;
    }
    closedir(tasks);
  }
}

void begin(const char* path);
void end();
void after_fork();
bool goes_first();
bool goes_last();

}
