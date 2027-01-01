// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#define IDROID_DISPLAY_LINK_NAME "idroid-display"
#define IDROID_COMPANION_DISPLAY_NAME "idroid-display-watch"
#define IDROID_COMPANION_DISPLAY_ENV "IDROID_COMPANION_DISPLAY"

static inline size_t idroid_display_socket_name_for(char* out, size_t size, const char* base) {
  if (!out || size == 0 || !base) return 0;
  int n = snprintf(out, size, "%s-%u", base, (unsigned)getuid());
  if (n <= 0 || (size_t)n >= size) return 0;
  return (size_t)n;
}

#define idroid_display_socket_name(out, size, companion) \
  idroid_display_socket_name_for((out), (size), (companion) ? IDROID_COMPANION_DISPLAY_NAME : IDROID_DISPLAY_LINK_NAME)

enum {
  kDisplayBuffer = 0x46424449,
  kDisplayFrame = 0x52464449,
  kDisplayReleased = 0x4c524449,
  kDisplayShowing = 0x48534449,
  kDisplayRefresh = 0x52524449,
  kDisplaySlack = 0x4c534449,
  kDisplayOnGlass = 0x54504449,
  kDisplayFrameTime = 0x4d544449,
  kDisplayFrameColor = 0x43464449,
};

enum {
  kDisplayAcquireFence = 1u << 0,
  kDisplayReleaseFences = 1u << 1,
  kDisplayGlassTime = 1u << 2,
  kDisplayTimeline = 1u << 3,
  kDisplayMeasure = 1u << 4,
  kDisplayColorApplied = 1u << 5,
  kDisplayReleaseFence = 1u << 0,
  kDisplayShowingHidden = 1u << 0,
  kDisplayTellsGlassTimes = 1u << 1,
  kDisplayPacesFrames = 1u << 2,
  kDisplayDefersColor = 1u << 3,
};

enum { kDisplayVersion = 1 };

enum {
  kDisplayRefreshMinHz = 30,
  kDisplayRefreshMaxHz = 480,
  kDisplayRefreshPeriodMinNs = 1000000000 / kDisplayRefreshMaxHz,
  kDisplayRefreshPeriodMaxNs = 1000000000 / kDisplayRefreshMinHz,
  kDisplayFlowFrames = 6,
  kDisplayFlowRecencyNs = 50000000,
  kDisplayFlowSpanMaxNs = 125000000,
};

struct DisplayPacket {
  uint32_t magic;
  uint32_t a, b, c, d;
};

struct DisplayColorPacket {
  uint32_t magic;
  float m[9];
};

static inline int64_t display_refresh_period_ns(float hz) {
  if (!(hz >= (float)kDisplayRefreshMinHz && hz <= (float)kDisplayRefreshMaxHz)) return 0;
  return (int64_t)(1000000000.0 / (double)hz);
}

static inline int display_frames_flowing(int64_t oldest_ns, int64_t newest_ns, int64_t now_ns) {
  return oldest_ns > 0 && newest_ns >= oldest_ns && now_ns >= newest_ns &&
         (now_ns - newest_ns) <= (int64_t)kDisplayFlowRecencyNs &&
         (newest_ns - oldest_ns) <= (int64_t)kDisplayFlowSpanMaxNs;
}

static inline float display_choose_refresh_hz(float mode_hz, float live_hz, float current_hz,
                                              int capped, int frames_flowing) {
  const int mode_ok = display_refresh_period_ns(mode_hz) > 0;
  const int live_ok = display_refresh_period_ns(live_hz) > 0;
  const int cur_capped = display_refresh_period_ns(current_hz) > 0 && current_hz < mode_hz;
  if (!mode_ok) return live_ok ? live_hz : 0.0f;
  if (live_ok && live_hz >= mode_hz) return mode_hz;
  if (!live_ok) return (capped && cur_capped) ? current_hz : mode_hz;
  if (capped || frames_flowing) return live_hz;
  if (cur_capped) return live_hz > current_hz ? live_hz : current_hz;
  return mode_hz;
}

struct DisplayRefreshState {
  int32_t display_id;
  int has_display;
  float rate_hz;
};

static inline float display_update_refresh_state(struct DisplayRefreshState* st, int32_t display_id,
                                                 float mode_hz, float live_hz, int capped,
                                                 int frames_flowing, int* switched) {
  const int changed = !st->has_display || st->display_id != display_id;
  if (switched) *switched = changed;
  const float prev_hz = changed ? 0.0f : st->rate_hz;
  const int flowing = changed ? 0 : frames_flowing;
  const float hz = display_choose_refresh_hz(mode_hz, live_hz, prev_hz, capped, flowing);
  if (changed) {
    st->display_id = display_id;
    st->has_display = 1;
    st->rate_hz = 0.0f;
  }
  if (display_refresh_period_ns(hz) > 0) st->rate_hz = hz;
  return hz;
}

static inline struct DisplayPacket display_make_refresh_packet(int64_t period_ns) {
  const uint64_t v = period_ns > 0 ? (uint64_t)period_ns : 0;
  struct DisplayPacket p = {
      kDisplayRefresh,
      (uint32_t)v,
      (uint32_t)(v >> 32),
      0,
      0,
  };
  return p;
}

static inline int display_parse_refresh_packet(const struct DisplayPacket* p, int64_t* period_ns) {
  if (!p || p->magic != kDisplayRefresh) return 0;
  const uint64_t v = ((uint64_t)p->b << 32) | p->a;
  if (v < (uint64_t)kDisplayRefreshPeriodMinNs || v > (uint64_t)kDisplayRefreshPeriodMaxNs) return 0;
  if (period_ns) *period_ns = (int64_t)v;
  return 1;
}

static inline int64_t display_clamp_period_ns(int64_t guest_period_ns, int64_t display_period_ns) {
  if (guest_period_ns <= 0) return guest_period_ns;
  return display_period_ns > guest_period_ns ? display_period_ns : guest_period_ns;
}
