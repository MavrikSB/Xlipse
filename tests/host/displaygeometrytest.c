// SPDX-License-Identifier: GPL-3.0-or-later


#include "../../app/jni/display.c"
#include <assert.h>
#include <stdio.h>

static void check(int turns, ARect panel, ARect source, ARect dest) {
  g_transform = transform_for_quarter_turns(turns);
  g_left = panel.left;
  g_top = panel.top;
  g_width = panel.right - panel.left;
  g_height = panel.bottom - panel.top;
  struct Look look;
  look_now(&look);
  assert(look.visible && look.placed && look.transform == g_transform);
  assert(!memcmp(&look.source, &source, sizeof source));
  assert(!memcmp(&look.dest, &dest, sizeof dest));
}

int main(void) {
  g_on_screen = 1;
  g_alpha = 1.0f;
  g_frame_width = 800;
  g_frame_height = 1200;

  ARect panel = {-200, -200, 600, 1000}, dest = {0, 0, 600, 1000};
  check(0, panel, (ARect){200, 200, 800, 1200}, dest);
  check(2, panel, (ARect){0, 0, 600, 1000}, dest);
  panel = (ARect){-300, -150, 900, 750};
  dest = (ARect){0, 0, 900, 750};
  check(1, panel, (ARect){0, 300, 667, 1200}, dest);
  check(3, panel, (ARect){133, 0, 800, 900}, dest);

  check(0, (ARect){-291, 45, 1371, 2537}, (ARect){140, 0, 800, 1200}, (ARect){0, 45, 1371, 2537});
  panel = (ARect){0, 383, 1080, 2027};
  check(0, panel, (ARect){0, 0, 800, 1200}, panel);

  check(0, (ARect){-1999, 0, 1, 3000}, (ARect){799, 0, 800, 1200}, (ARect){0, 0, 1, 3000});
  g_left = -g_width;
  struct Look hidden;
  look_now(&hidden);
  assert(!hidden.placed && !hidden.visible);
  puts("display geometry OK");
}
