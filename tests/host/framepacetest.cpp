// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdint>
#include <cstdio>

#include "../../kernel/frame_pace.h"
#include "../../kernel/frame_phase.h"
#include "../../kernel/gpu_link.h"

namespace {

int failures;

void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

using idroid::FramePace;

constexpr uint64_t kMs = 1000000;
constexpr uint64_t k60 = 1000000000ull / 60, k120 = 1000000000ull / 120;
constexpr uint64_t kLead = 10 * kMs;

struct Stream {
  FramePace pace;
  uint64_t period, beat = 1000000000ull;
  uint32_t swap = 0;
  explicit Stream(uint64_t p) : period(p) {}

  uint64_t issue() {
    beat += period;
    return pace.not_before(++swap, beat + period + kLead, beat, kLead, period);
  }
  void frame(uint64_t before, uint64_t copy, unsigned late = 0, bool feedback = true) {
    const auto target = issue() + period / 4;
    const auto sent = beat + period - before;
    const auto glass = target + late * period;
    pace.returned(swap, sent + copy);
    pace.shown(swap, glass, feedback ? glass - sent : 0, feedback ? copy : 0);
  }
};

}

int main() {
  {
    using namespace idroid::gpulink;
    Shown out[kShownMax]{};
    for (unsigned flags : {0u, kTimeline, kTransit, kTimeline | kTransit}) {
      const unsigned stride = shown_stride(flags);
      const unsigned count = (kScalars - 1) / stride;
      Reply rp{};
      rp.out[0] = count;
      rp.scalars_out = 1 + count * stride;
      for (unsigned i = 1; i < rp.scalars_out; ++i) rp.out[i] = i;
      const auto& last = out[count - 1];
      const unsigned start = 1 + (count - 1) * stride;
      check(read_shown(rp, out, kShownMax) == int(count) && last.swap == start &&
                last.glass_ns == start + 1 && last.lead_ns == start + 2 &&
                last.budget == (flags ? start + 3 : 0) &&
                last.delivery == ((flags & kTransit) ? start + 4 : 0),
            "decode a full batch of presentation feedback");
      --rp.scalars_out;
      check(read_shown(rp, out, kShownMax) == -1, "reject a truncated batch");
    }
    Reply rp{};
    rp.out[0] = kShownMax + 1;
    rp.scalars_out = kScalars;
    check(read_shown(rp, out, kShownMax) == -1, "reject an oversized count");
  }
  check(FramePace::most(k60) == 1, "at 60 Hz a picture is kept one refresh at most");
  check(FramePace::most(1000000000ull / 90) == 2, "at 90 Hz two");
  check(FramePace::most(k120) == 3, "at 120 Hz three: the same two sixtieths from the beat");
  check(FramePace::most(k120 + 20000) == 3, "a period a little over its nominal one is the same rate's");
  check(FramePace::most(1000000000ull / 240) == FramePace::kDeepest, "and no more than kDeepest");
  check(FramePace::most(1000000000ull / 50) == 0, "at 50 Hz none: a second refresh ends past the two sixtieths");
  check(FramePace::most(1000000000ull / 30) == 0, "nor at 30 Hz, where the refresh asked for is all of them");
  check(FramePace::most(1000000000ull / 24) == 0, "nor on a slower screen");
  check(FramePace::most(0) == 0, "no period, no pace");

  {
    FramePace pace;
    check(!pace.not_before(1, 50 * kMs, 40 * kMs, kLead, 0), "no period, no timing");
    check(!pace.not_before(2, 50 * kMs, 40 * kMs, 0, k60), "no latch lead, no timing");
    check(!pace.not_before(3, 0, 40 * kMs, kLead, k60), "untimed swap stays untimed");
    check(!pace.budget_ns(), "no device constant before the first sample");
  }
  for (const auto p : {k60, k120}) {
    Stream s(p);
    const auto first = s.issue();
    check(first == s.beat + p + kLead - p / 4, "quarter-period tolerance");
    for (int i = 0; i < 40; ++i) s.frame(p / 2, p / 16);
    check(!s.pace.later() && s.pace.budget_ns() == p / 16, "light delivery learns real transit");
    s.frame(p / 2, p, 1);
    check(!s.pace.later() && s.pace.budget_ns() == p / 16, "one stall cannot raise budget or depth");
    for (int i = 0; i < 8; ++i) s.frame(p / 2, p / 16);
    s.frame(p / 2, p / 16, 1);
    s.frame(p / 2, p / 16, 1);
    check(!s.pace.later(), "two misses are not enough");
    s.frame(p / 2, p / 16, 1);
    check(s.pace.later() == 1, "three late presentations add one refresh");
    for (int i = 0; i < 32; ++i) s.frame(p / 16, p / 16);
    check(s.pace.later() == 1, "borderline earlier deadlines retain the step");
    for (int i = 0; i < 15; ++i) s.frame(p / 2, p / 16);
    check(s.pace.later() == 1, "do not drop a step prematurely");
    s.frame(p / 2, p / 16);
    check(s.pace.later() == 1, "back-to-back beats wait for a non-colliding gap to step down");
    s.beat += p;
    s.frame(p / 2, p / 16);
    check(!s.pace.later(), "16 safe frames recover cleanly on the next 2-refresh beat gap");
    for (int i = 0; i < 40; ++i) s.frame(p / 4, p / 3);
    check(s.pace.budget_ns() == p / 3 && !s.pace.later(),
          "latch-unsignaled on-time GPU work after latch does not phantom step-up");
    for (int i = 0; i < 6; ++i) s.frame(p / 2, p / 2 + kLead - p / 16);
    check(s.pace.budget_ns() == p / 2 + kLead - p / 16 && !s.pace.later(),
          "high on-time transit populates budget without false misses");
    for (int i = 0; i < 6; ++i) s.frame(p / 8, p / 16);
    check(s.pace.later() == 1, "later send with high transit budget predicts miss past target");
    for (int i = 0; i < 6; ++i) s.frame(3 * p / 4, p / 4);
    s.beat += 4 * p;
    s.issue();
    check(!s.pace.later(), "ample headroom permits recovery at a pause");
    for (int i = 0; i < 40; ++i) s.frame(p / 2, p / 16, 0, false);
    check(!s.pace.budget_ns(), "old host replies never masquerade as transit");
    for (int i = 0; i < 3; ++i) s.frame(p / 2, p / 16, 1, false);
    check(s.pace.later() == 1, "old host still reports late presentations");
    for (int i = 0; i < 18; ++i) s.frame(p / 2, p / 16, 0, false);
    s.beat += p;
    s.frame(p / 2, p / 16, 0, false);
    check(!s.pace.later(), "old host can recover with repeated early replies");
    for (int i = 0; i < 40; ++i) s.frame(p / 4, p / 8, 1);
    check(s.pace.later() == FramePace::most(p), "a sustained overload respects the cap");
    s.beat += 150 * p;
    s.issue();
    check(!s.pace.later() && !s.pace.budget_ns(), "a long idle expires the estimate and tier");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 12; ++i) s.frame(k120 / 4, k120 / 8, 1);
    check(s.pace.later() == 3, "120 Hz reaches three steps under persistent misses");
    s.frame(k120 / 2, k120 / 8);
    for (int i = 0; i < 15; ++i) s.frame(k120 / 2, k120 / 8);
    s.beat += k120;
    s.frame(k120 / 2, k120 / 8);
    check(s.pace.later() == 3, "a repeated glass timestamp cannot count toward recovery");
    s.beat += k120;
    s.frame(k120 / 2, k120 / 8);
    check(s.pace.later() == 2, "recover one step per window without colliding desiredPresentTime");
    s.period = k60;
    s.issue();
    check(!s.pace.budget_ns() && !s.pace.later(), "rate switch discards old samples");
    s.pace.shown(s.swap - 1, s.beat + k60, kLead, kMs);
    check(!s.pace.budget_ns(), "stale rate feedback cannot retrain");
  }
  {
    Stream s(k60);
    const uint64_t glass = s.issue() + k60 / 4;
    s.pace.shown(s.swap + 1, glass, kLead, kMs);
    check(!s.pace.budget_ns(), "unknown swap ignored");
    s.pace.shown(s.swap, glass, kLead, kMs);
    s.pace.shown(s.swap, glass + k60, kLead, 2 * kMs);
    check(s.pace.budget_ns() == kMs, "duplicate feedback ignored");
    s.issue();
    s.pace.shown(s.swap, glass + k60, kMs, kLead);
    check(s.pace.budget_ns() == kMs, "invalid timing order ignored");
    for (int i = 0; i < 3; ++i) {
      const auto target = s.issue() + k60 / 4;
      s.pace.shown(s.swap, target, kLead + 3 * kMs, kMs, true, -int64_t(kMs) - 1);
    }
    check(s.pace.later() == 1, "timeline deadlines also report sustained pressure");
  }
  {
    Stream s(k120);
    uint64_t targets[6];
    for (auto& t : targets) t = s.issue() + k120 / 4;
    for (unsigned i = 0; i < 6; ++i)
      s.pace.shown(i + 1, targets[i], kLead + k120 / 2, k120 / 8, true, -int64_t(k120 / 8) - 1);
    check(s.pace.later() == 1, "in-flight feedback cannot force a second step");
    s.beat += 4 * k120;
    s.issue();
    check(s.pace.later() == 1, "a pause alone does not prove there is headroom");
  }
  {
    Stream s(k60);
    for (int i = 0; i < 9; ++i) {
      const auto glass = s.issue() + k60 / 4;
      s.pace.shown(s.swap, glass, kLead + k60 / 2, k60 / 8, true,
                   i % 4 ? int64_t(kMs) : -int64_t(k60 / 8) - 1);
    }
    check(!s.pace.later(), "misses outside the last six frames expire");
    const auto glass = s.issue() + k60 / 4;
    s.pace.shown(s.swap, glass, kLead + k60 / 2, k60 / 8, true, -int64_t(k60 / 8) - 1);
    check(s.pace.later() == 1, "three nonconsecutive misses in six frames raise depth");
  }
  {
    Stream s(1000000000ull / 30);
    for (int i = 0; i < 50; ++i) s.frame(kMs, 2 * kMs, 1);
    check(s.pace.later() == 0, "a slow screen never adds delay");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    check(!s.pace.later() && !s.pace.gpu_lead_ns(), "on-time frames keep gpu_lead at zero");
    s.frame(k120 / 2, 7 * kMs, 1);
    check(!s.pace.later() && !s.pace.gpu_lead_ns(), "single late frame does not raise gpu_lead");
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    for (int i = 0; i < 3; ++i) s.frame(k120 / 2, 7 * kMs, 1);
    check(s.pace.later() == 1 && s.pace.gpu_lead_ns() >= 7 * kMs,
          "sustained GPU-window misses learn gpu_lead at step-up");
    for (int i = 0; i < 32; ++i) s.frame(k120 / 2, 7 * kMs);
    check(s.pace.later() == 1, "learned gpu_lead prevents CLIENT-composition oscillation");
    s.frame(k120 / 8, 16 * kMs);
    check(s.pace.gpu_lead_ns() <= 4 * kMs, "on-time close-to-glass frame lowers gpu_lead");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    const uint64_t near_glass = k120 / 2 + kLead - kMs;
    for (int i = 0; i < 3; ++i) s.frame(k120 / 2, near_glass, 1);
    check(s.pace.later() == 1 && s.pace.gpu_lead_ns() > kMs,
          "near-glass CLIENT misses step up and record initial lower bound");
    for (int i = 0; i < 3; ++i) s.frame(k120 / 2, near_glass, 1);
    check(s.pace.later() == 2 && s.pace.gpu_lead_ns() == kLead,
          "subsequent CLIENT misses raise gpu_lead to kLead via max");
    for (int i = 0; i < 32; ++i) s.frame(k120 / 2, near_glass);
    s.beat += k120;
    s.frame(k120 / 2, near_glass);
    check(s.pace.later() == 2, "learned kLead prevents CLIENT oscillation even across a beat gap");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 3; ++i) s.frame(k120 / 2, 7 * kMs, 1);
    check(s.pace.later() == 1 && s.pace.gpu_lead_ns() >= 7 * kMs,
          "cold-start CLIENT misses learn gpu_lead before P90 warms up");
    for (int i = 0; i < 32; ++i) s.frame(k120 / 2, 7 * kMs);
    s.beat += k120;
    s.frame(k120 / 2, 7 * kMs);
    check(s.pace.later() == 1, "cold-start learned gpu_lead holds depth across a beat gap");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 7 * kMs, 1);
    s.beat += k120;
    s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 2 * kMs, 1);
    s.beat += k120;
    s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 2 * kMs, 1);
    s.frame(k120 / 2, 2 * kMs, 1);
    check(s.pace.later() == 1 && !s.pace.gpu_lead_ns(),
          "expired GPU-window miss does not inflate gpu_lead on later step-up");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    s.frame(k120 / 2, 18 * kMs, 1);
    s.issue();
    s.pace.shown(s.swap, 0, 0, 0);
    s.frame(k120 / 2, 7 * kMs, 1);
    s.frame(k120 / 2, 2 * kMs, 1);
    check(s.pace.later() == 1 && !s.pace.gpu_lead_ns(),
          "unreported swap before a cascaded miss does not inflate gpu_lead");
  }
  {
    Stream s(k120);
    for (int i = 0; i < 8; ++i) s.frame(k120 / 2, 2 * kMs);
    for (int i = 0; i < 3; ++i) s.frame(kMs, 5 * kMs, 1);
    check(s.pace.later() == 1 && !s.pace.gpu_lead_ns(),
          "near-latch CPU/IPC miss does not inflate gpu_lead");
  }
  {
    FramePace pace;
    uint64_t beat = 1000000000ull;
    uint32_t swap = 0;
    auto push = [&](uint64_t transit, unsigned late) {
      beat += k120;
      const uint64_t asked = beat + 14500000ull;
      const uint64_t target = pace.not_before(++swap, asked, beat, kLead, k120) + k120 / 4;
      const uint64_t sent = beat + 2500000ull;
      const uint64_t glass = target + late * k120;
      pace.returned(swap, sent + 200000ull);
      pace.shown(swap, glass, glass - sent, transit);
    };
    for (int i = 0; i < 6; ++i) push(11 * kMs, 0);
    check(pace.budget_ns() == 11 * kMs && !pace.later(),
          "120 Hz latch-unsignaled 11 ms GPU transit stays sampled without phantom step-up");
    for (int i = 0; i < 6; ++i) push(20 * kMs, 1);
    check(pace.later() == 2 && pace.budget_ns() == 20 * kMs,
          "heavy 20 ms 120 Hz GPU burst enters budget and raises depth");
    for (int i = 0; i < 48; ++i) push(11 * kMs, 0);
    check(pace.budget_ns() == 11 * kMs && pace.later() == 2,
          "back-to-back 120 Hz beats hold depth until a non-colliding gap");
    beat += k120;
    push(11 * kMs, 0);
    check(pace.later() == 1, "120 Hz latch-unsignaled stream recovers back to kept=1");
  }
  {
    FramePace pace;
    uint64_t beat = 1000000000ull;
    uint32_t swap = 0;
    constexpr uint64_t kDueLead = 12 * kMs;
    auto push = [&](uint64_t send_delay, uint64_t transit, unsigned late) {
      beat += k120;
      const uint64_t asked = beat + 15 * kMs;
      const uint64_t target = pace.not_before(++swap, asked, beat, kLead, k120) + k120 / 4;
      const uint64_t sent = beat + send_delay;
      const uint64_t glass = target + late * k120;
      const uint64_t ready = sent + transit;
      const int64_t due = int64_t(target - kDueLead);
      int64_t slack = due - int64_t(ready);
      if (late && slack > 0) slack = 0;
      pace.returned(swap, sent + 200000ull);
      pace.shown(swap, glass, glass - sent, transit, true, slack);
    };
    for (int i = 0; i < 8; ++i) push(2 * kMs, 11 * kMs, 0);
    check(!pace.later(), "adaptive-phase latch-unsignaled GPU after deadline does not phantom step-up");
    for (int i = 0; i < 6; ++i) push(2 * kMs, 20 * kMs, 1);
    check(pace.later() == 2, "adaptive-phase heavy GPU burst still steps up");
    for (int i = 0; i < 48; ++i) push(2 * kMs, 11 * kMs, 0);
    beat += k120;
    push(2 * kMs, 11 * kMs, 0);
    check(pace.later() == 1, "adaptive-phase latch-unsignaled stream recovers despite low raw slack");
  }
  {
    FramePace pace;
    uint64_t beat = 1000000000ull;
    uint32_t swap = 0;
    constexpr uint64_t kDueLead = 12 * kMs;
    auto push = [&](uint64_t send_delay, uint64_t transit) {
      beat += k120;
      const uint64_t asked = beat + 15 * kMs;
      const uint64_t target = pace.not_before(++swap, asked, beat, kLead, k120) + k120 / 4;
      const uint64_t sent = beat + send_delay;
      const int64_t slack = int64_t(target - kDueLead) - int64_t(sent + transit);
      pace.returned(swap, sent + 200000ull);
      pace.shown(swap, target, transit ? target - sent : 0, transit, true, slack);
    };
    for (int i = 0; i < 8; ++i) push(2 * kMs, 2 * kMs);
    check(!pace.later(), "light adaptive-phase stream stays at kept=0");
    for (int i = 0; i < 3; ++i) push(3500000ull, 2 * kMs);
    check(pace.later() == 1, "adaptive-phase CPU send missing Android deadline steps up in isolation");
    for (int i = 0; i < 3; ++i) push(13 * kMs, 0);
    check(pace.later() == 2, "adaptive-phase unsampled raw slack fallback still steps up");
  }
  {
    Stream s(k120);
    constexpr uint64_t kDueLead = 12 * kMs;
    auto push = [&](uint64_t transit, unsigned late) {
      const uint64_t target = s.issue() + k120 / 4;
      const uint64_t sent = s.beat + k120 / 2;
      const uint64_t glass = target + late * k120;
      int64_t slack = int64_t(target - kDueLead) - int64_t(sent + transit);
      if (late && slack > 0) slack = 0;
      s.pace.returned(s.swap, sent + transit);
      s.pace.shown(s.swap, glass, glass - sent, transit, true, slack);
    };
    for (int i = 0; i < 8; ++i) push(2 * kMs, 0);
    for (int i = 0; i < 3; ++i) push(7 * kMs, 1);
    check(s.pace.later() == 1 && s.pace.gpu_lead_ns() >= 7 * kMs,
          "adaptive-phase CLIENT stream learns gpu_lead from late frames");
    for (int i = 0; i < 32; ++i) push(7 * kMs, 0);
    s.beat += k120;
    push(7 * kMs, 0);
    check(s.pace.later() == 1, "adaptive-phase CLIENT stream holds depth across a beat gap");
  }

  for (uint64_t period : {k60, k120}) {
    idroid::FramePhase phase;
    const uint64_t measured = period * 9 / 10;
    uint64_t now = 1000000000;
    auto frame = [&](int64_t needed, bool valid = true) {
      now += period;
      const int64_t slack = int64_t(phase.lead(measured)) - needed;
      phase.observe(now, period, measured, slack, valid);
    };
    for (int i = 0; i < 31; ++i) frame(period / 5);
    check(phase.lead(measured) == measured, "phase waits for a full window");
    frame(period / 5);
    check(phase.lead(measured) == measured - period / 12, "first phase step is bounded");
    for (int i = 0; i < 80; ++i) frame(period / 5);
    const uint64_t steady = phase.lead(measured);
    check(steady >= period / 4 && steady <= period / 2, "slack moves the beat later with a margin");
    for (uint64_t stamp : {now, now - period}) {
      auto copy = phase;
      copy.observe(stamp, period, measured, 0, true);
      check(copy.lead(measured) == steady, "duplicate or stale feedback keeps the learned phase");
    }
    frame(period);
    for (int i = 0; i < 40; ++i) frame(period / 5);
    check(phase.lead(measured) == steady, "one spike cannot hold the phase back");
    now += period * 10;
    frame(period / 5);
    check(phase.lead(measured) == steady, "a short idle retains the learned phase");
    for (int i = 0; i < 64; ++i) frame(i % 2 ? period / 3 : period / 12);
    check(phase.lead(measured) > steady, "jitter adds headroom");
    for (int i = 0; i < 64; ++i) frame(period * 4 / 5);
    check(phase.lead(measured) >= period * 4 / 5 && phase.lead(measured) <= measured,
          "a sustained heavier load increases lead up to the measured ceiling");
    for (int i = 0; i < 80; ++i) frame(period / 5);
    for (int i = 0; i < 32; ++i) frame(0, false);
    check(phase.lead(measured) == measured, "missing or mismatched timelines restore the measured lead");
    for (int i = 0; i < 80; ++i) frame(period / 5);
    phase.observe(now + period, period / 2, measured / 2, 0, true);
    check(phase.lead(measured / 2) == measured / 2, "refresh change discards the old phase");
  }

  printf("%s\n", failures ? "FAILED" : "done");
  return failures ? 1 : 0;
}
