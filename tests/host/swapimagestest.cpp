// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdint>
#include <cstdio>

#include "../../gpu/host/swap_images.hpp"

namespace {

int failures;

void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

constexpr int64_t kUs = 1000;
constexpr int64_t kStart = 5000000 * kUs;

struct Told {
  uint32_t swap;
  bool sure;
  uint64_t time;
};

Told image(SwapImages& images, int64_t queued) {
  Told told = {0, true, 9};
  told.swap = images.image(kStart + queued * kUs, kStart + (queued + 100) * kUs, &told.time, &told.sure);
  return told;
}

Told untimed(SwapImages& images, int64_t queued_ns, int64_t taken) {
  Told told = {0, true, 9};
  told.swap = images.image(queued_ns, kStart + taken * kUs, &told.time, &told.sure);
  return told;
}

bool its(const Told& told, uint32_t swap) { return told.swap == swap && told.sure && told.time == 1000 + swap; }
bool shown(const Told& told, uint32_t swap) { return told.swap == swap && !told.sure && told.time == 0; }
bool none(const Told& told) { return told.swap == 0 && !told.sure && told.time == 0; }

void posted(SwapImages& images, uint32_t swap, int64_t at) {
  images.posted(swap, kStart + at * kUs, 1000 + swap);
  images.bind(swap, swap);
}
void drawn(SwapImages& images, uint32_t swap, int64_t at) { images.drawn(swap, kStart + at * kUs); }

void gave_up(SwapImages& images, uint32_t swap, int64_t at) { posted(images, swap, at); }

}

int main() {
  {
    SwapImages images;
    check(none(image(images, 0)), "an image with no present noted is no swap's");
    posted(images, 1, 0);
    check(its(image(images, 700), 1), "an image is of the present posted before it, with its time");
    drawn(images, 1, 750);
    posted(images, 2, 16000);
    drawn(images, 2, 16800);
    posted(images, 3, 33000);
    check(its(image(images, 16750), 2), "one taken after the next present was posted, and queued before, is the earlier one's");
    check(its(image(images, 33900), 3) && images.waiting() == 0, "and the next image the next present's");
    posted(images, 4, 50000);
    check(none(image(images, 49000)) && images.waiting() == 1, "an image queued before its present was noted is no swap's");
    check(its(image(images, 50800), 4), "and leaves the present its own image");
    posted(images, 5, 66000);
    images.refused(5);
    posted(images, 6, 82000);
    check(its(image(images, 82700), 6), "a refused present makes no image");
  }

  {
    SwapImages images;
    posted(images, 1, 0);
    drawn(images, 1, 440);
    posted(images, 2, 449);
    const Told raced = image(images, 451);
    check(shown(raced, 1),
          "an image queued 2 us after the next present was posted is told of as the earlier one's, with no time");
    check(raced.time != 1001 && raced.time != 1002, "and with neither present's time");
    drawn(images, 2, 990);
    check(its(image(images, 1022), 2) && images.waiting() == 0, "the image after it is the later present's, with its time");
    posted(images, 3, 20000);
    drawn(images, 3, 22600);
    posted(images, 4, 22629);
    check(shown(image(images, 23166), 3), "as with one queued half a millisecond after the next present was posted");
    check(its(image(images, 24250), 4) && images.waiting() == 0,
          "the next image is the next present's, seen drawn yet or not: no other is posted");
    drawn(images, 4, 24300);
  }

  {
    SwapImages images;
    posted(images, 1, 0);
    drawn(images, 1, 1000);
    check(its(image(images, 9000), 1), "an image queued 8 ms after its present was seen drawn, with no other posted, is its");
    posted(images, 2, 20000);
    drawn(images, 2, 21000);
    posted(images, 3, 22000);
    const Told late = image(images, 28000);
    check(shown(late, 2), "one queued 7 ms after, with the next present posted, is told of as its present's with no time");
    check(late.swap != 3 && late.time != 1003, "and not as the next present's, nor with that one's time");
    drawn(images, 3, 28400);
    check(its(image(images, 28500), 3) && images.waiting() == 0, "the image after it is the next present's, with its own time");
  }

  {
    SwapImages images;
    posted(images, 1, 0);
    drawn(images, 1, 700);
    posted(images, 2, 16000);
    drawn(images, 2, 16650);
    check(its(image(images, 16700), 2) && images.waiting() == 0,
          "an image queued after a later present was seen drawn is that one's, not the earlier one's that never came");
    posted(images, 3, 32000);
    drawn(images, 3, 32700);
    posted(images, 4, 48000);
    check(shown(image(images, 48700), 3) && images.waiting() == 1,
          "queued before the later present was seen drawn, it is told of as the earlier one's with no time");
    drawn(images, 4, 48750);
    posted(images, 5, 64000);
    drawn(images, 5, 64650);
    check(its(image(images, 64700), 5) && images.waiting() == 0, "and the next image is its present's again");
    posted(images, 6, 80000);
    drawn(images, 6, 80700);
    posted(images, 7, 80800);
    const Told next = image(images, 81500);
    check(shown(next, 6) && next.time != 1006,
          "with the next present posted at once, it has no time, and not the earlier present's");
    drawn(images, 7, 81550);
    posted(images, 8, 96000);
    check(shown(image(images, 96600), 7) && images.waiting() == 1,
          "a present kept whose image has come costs the next image its time, and gives it no wrong one");
    drawn(images, 8, 96650);
    posted(images, 9, 112000);
    drawn(images, 9, 112650);
    check(its(image(images, 112700), 9) && images.waiting() == 0,
          "and the one after, queued after its present was seen drawn, is told right");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    images.posted(2, kStart + 60000 * kUs, 1002);
    constexpr uint64_t seq = (1ull << 32) + 1;
    images.bind(2, seq);
    images.drawn(seq, kStart + 62000 * kUs);
    check(its(image(images, 63000), 2) && images.waiting() == 0,
          "the service's draw notice restores the next image's time after a timeout");
  }

  {
    SwapImages images;
    images.posted(7, kStart, 500);
    images.bind(7, 101);
    images.posted(7, kStart + 60000 * kUs, 1007);
    images.bind(7, 102);
    images.refused(101);
    check(its(image(images, 62000), 7) && images.waiting() == 0,
          "a late refusal retires only the matching control sequence");
  }

  {
    SwapImages images;
    images.posted(7, kStart, 500);
    images.bind(7, 101);
    images.posted(7, kStart + 60000 * kUs, 1007);
    images.bind(7, 102);
    images.drawn(101, kStart + 61000 * kUs);
    check(shown(image(images, 62000), 7) && images.waiting() == 1,
          "an old draw cannot establish that a reused swap id made the image");
    check(its(image(images, 63000), 7), "the replacement retains its own target");
  }

  {
    SwapImages images;
    images.posted(3, kStart, 1003);
    check(its(image(images, 500), 3), "an image can arrive before its sequence is bound");
    images.bind(3, 201);
    posted(images, 4, 16000);
    images.refused(201);
    check(its(image(images, 16700), 4), "binding a consumed post leaves no stale match");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    posted(images, 2, 60000);
    check(shown(image(images, 60500), 1), "a late image after the next present was posted is told of with no time");
    drawn(images, 2, 61150);
    check(its(image(images, 61200), 2), "the image after it is the later present's, with its own time");
    check(images.waiting() == 0, "and nothing is left waiting");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    posted(images, 2, 60000);
    drawn(images, 2, 60650);
    check(its(image(images, 60700), 2) && images.waiting() == 0,
          "a present seen drawn before its image was queued is told, whatever gave up before it");
    gave_up(images, 3, 80000);
    posted(images, 4, 140000);
    check(shown(image(images, 140700), 3), "an image that may be the present's that gave up is told of with no time");
    drawn(images, 4, 140750);
    posted(images, 5, 156000);
    drawn(images, 5, 156650);
    check(its(image(images, 156700), 5) && images.waiting() == 0, "the present after it is told by its image again");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    check(its(image(images, 55000), 1), "a late image with no present after it is its own present's");
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    check(its(image(images, 110000), 2), "as is one queued before the next present was posted");
    check(its(image(images, 120700), 3), "and the next present's image is then its own");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    check(shown(image(images, 120300), 1), "after two presents gave up, the first image is told of with no time");
    check(shown(image(images, 120600), 2) && images.waiting() == 1, "as is the second: it may be the second's that gave up");
    drawn(images, 3, 120850);
    check(its(image(images, 120900), 3), "the third image is the third present's, with its time");
    check(images.waiting() == 0, "and nothing is left waiting");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    check(shown(image(images, 120300), 1), "with one of the two drawn late, its image is told of with no time");
    drawn(images, 3, 120850);
    check(its(image(images, 120900), 3) && images.waiting() == 0,
          "and the third present's own, queued after it was seen drawn, is its");
  }
  {
    SwapImages images;
    gave_up(images, 1, 0);
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    check(shown(image(images, 120300), 1), "the same, the third present seen drawn only after its image was queued");
    check(shown(image(images, 120900), 2) && images.waiting() == 1, "its image may be the other's late one: no time");
    drawn(images, 3, 120950);
    posted(images, 4, 136000);
    drawn(images, 4, 136650);
    check(its(image(images, 136700), 4) && images.waiting() == 0, "the present after them is told by its image again");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    drawn(images, 3, 120850);
    check(its(image(images, 120900), 3) && images.waiting() == 0, "with neither drawn, the third present's image is its");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    posted(images, 2, 60000);
    check(shown(image(images, 60700), 1), "an image that may be the earlier present's late one is told of with no time");
    drawn(images, 2, 60750);
    gave_up(images, 3, 80000);
    posted(images, 4, 140000);
    check(shown(image(images, 140300), 2) && images.waiting() == 2,
          "one that may be any of three presents' is told of as the earliest's, with no time");
    drawn(images, 4, 140850);
    check(its(image(images, 140900), 4) && images.waiting() == 0, "and the image after it is the last present's");
  }

  {
    SwapImages images;
    for (uint32_t swap = 1; swap <= 18; ++swap) gave_up(images, swap, swap * 60000);
    posted(images, 19, 19 * 60000);
    check(images.waiting() == 16, "no more presents are kept than sixteen");
    bool unnamed = true;
    for (int late = 0; late < 3; ++late) unnamed = none(image(images, 19 * 60000 + 100 + late * 10)) && unnamed;
    check(unnamed && images.waiting() == 16, "the late images of three presents kept no longer are no swap's, and take none kept");
    bool in_turn = true;
    for (uint32_t swap = 4; swap <= 18; ++swap) in_turn = shown(image(images, 19 * 60000 + 100 + swap * 10), swap) && in_turn;
    check(in_turn && images.waiting() == 1, "those of the fifteen kept are told of in their turn, with no time");
    drawn(images, 19, 19 * 60000 + 650);
    check(its(image(images, 19 * 60000 + 700), 19), "and the image after them is the last present's");
  }
  {
    SwapImages images;
    for (uint32_t swap = 1; swap <= 18; ++swap) gave_up(images, swap, swap * 60000);
    posted(images, 19, 19 * 60000);
    drawn(images, 19, 19 * 60000 + 650);
    check(its(image(images, 19 * 60000 + 700), 19) && images.waiting() == 0,
          "after as many that drew nothing, the last present's image, queued after it was seen drawn, is its");
  }
  {
    SwapImages images;
    for (uint32_t swap = 1; swap <= 17; ++swap) gave_up(images, swap, swap * 60000);
    check(none(image(images, 30000)), "an image queued before every present kept is no swap's");
    check(images.waiting() == 16, "and takes none of them");
  }

  {
    SwapImages images;
    posted(images, 1, 0);
    check(its(image(images, 700), 1), "an image in time");
    drawn(images, 1, 800);
    drawn(images, 8, 800);
    images.refused(1);
    images.refused(9);
    posted(images, 2, 60000);
    check(its(image(images, 60700), 2), "a present told of after its image came is not in the way of the next");
  }

  {
    SwapImages images;
    posted(images, 1, 0);
    posted(images, 2, 16000);
    check(shown(untimed(images, 0, 20000), 1), "with no time to go by, the earlier present is told of as shown, with no time");
    check(shown(untimed(images, kStart + 3600000000LL * kUs, 21000), 2), "then the later one, the same");
    gave_up(images, 3, 33000);
    posted(images, 4, 90000);
    check(shown(untimed(images, 0, 95000), 3), "as is one that gave up, in its turn");
    check(shown(untimed(images, 0, 96000), 4) && images.waiting() == 0, "and the one after it");
    check(none(untimed(images, 0, 97000)), "and one with no present waiting is no swap's");
  }

  {
    SwapImages images;
    gave_up(images, 1, 0);
    gave_up(images, 2, 60000);
    posted(images, 3, 120000);
    check(shown(untimed(images, 0, 120400), 1) && images.waiting() == 2,
          "a late image with no usable time is told of as the earliest present's, and takes that one alone");
    const Told second = image(images, 120600);
    check(shown(second, 2) && images.waiting() == 1, "the late image after it is told of with no time");
    check(second.swap != 3 && second.time != 1003, "and not as the third present's, nor with its time");
    drawn(images, 3, 120850);
    check(its(image(images, 120900), 3) && images.waiting() == 0, "the third image is the third present's, with its time");
  }

  {
    SwapImages images;
    for (uint32_t swap = 1; swap <= 40; ++swap) {
      posted(images, swap, swap * 16000);
      drawn(images, swap, swap * 16000 + 650);
    }
    check(images.waiting() == 16, "presents whose images never come are not kept for ever");
    check(its(image(images, 40 * 16000 + 700), 40) && images.waiting() == 0, "and the newest is still told");
  }

  {
    FrameSwaps frames;
    bool timed = false;
    check(frames.sent(1, 11, true) == 0 && frames.sent(2, 12, false) == 0 && frames.awaited() == 2,
          "a swap with no time for its frame is not told of ahead of the one before it, which waits for its time");
    check(frames.on_glass(1, &timed) == 11 && timed, "the earlier swap is told of first, with the time the app gives");
    check(frames.on_glass(2, &timed) == 12 && !timed && frames.awaited() == 0, "and the later one after it, with no time");
    check(frames.on_glass(2, &timed) == 0 && !timed, "a frame told of twice, or one never sent, is no swap's");
    frames.sent(3, 13, true);
    frames.sent(4, 14, false);
    frames.sent(5, 15, true);
    frames.sent(6, 16, false);
    check(frames.on_glass(5, &timed) == 15 && timed && frames.awaited() == 1,
          "frames before one on the glass that were not told of never were: their swaps are not told of");
    check(frames.on_glass(4, &timed) == 0 && frames.awaited() == 1, "nor later, out of their turn");
    check(frames.on_glass(6, &timed) == 16 && !timed && frames.awaited() == 0, "and the frame after is told of in its own");
    bool none_yet = true;
    for (uint32_t seq = 10; seq < 18; ++seq) none_yet = frames.sent(seq, 100 + seq, seq % 2 == 0) == 0 && none_yet;
    check(none_yet && frames.awaited() == 8, "eight frames are awaited");
    check(frames.sent(18, 118, true) == 110 && frames.awaited() == 8,
          "with a ninth, the oldest one's swap is told of, with no time");
    check(frames.sent(19, 119, true) == 111, "and so each in its turn");
    frames.clear();
    check(frames.awaited() == 0 && frames.on_glass(19, &timed) == 0, "an app that is gone tells of none");
  }

  {
    FrameSwaps frames;
    uint64_t stamp;
    bool timed;
    frames.sent(1, 31, true, 111);
    frames.sent(2, 32, true, 222);
    frames.sent(3, 33, false, 333);
    check(frames.on_glass(2, &timed, &stamp) == 32 && timed && stamp == 222,
          "a replaced frame cannot donate its send time");
    check(!frames.on_glass(1, &timed, &stamp) && !stamp, "no time for a discarded frame");
    check(frames.on_glass(3, &timed, &stamp) == 33 && !stamp, "no transit sample for an uncertain match");
  }

  {
    const DisplayColorState kNeutral = {true, {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    const DisplayColorState kWarm = {true, {1, 0, 0, 0, 0.85f, 0, 0, 0, 0.65f}};
    SwapImages images;
    images.posted(1, kStart + 0 * kUs, 1001, kNeutral);
    images.bind(1, 1);
    images.drawn(1, kStart + 700 * kUs);
    images.posted(2, kStart + 1000 * kUs, 1002, kWarm);
    images.bind(2, 2);
    uint64_t t = 0;
    bool sure = false;
    DisplayColorState got;
    const uint32_t sw1 = images.image(kStart + 650 * kUs, kStart + 1200 * kUs, &t, &sure, &got);
    check(sw1 == 1 && sure && got.same_as(kNeutral),
          "delayed image A queued before warm present B retains A's neutral baked matrix");
    images.refused(2);
    images.posted(3, kStart + 2000 * kUs, 1003, kWarm);
    images.bind(3, 3);
    const uint32_t sw3 = images.image(kStart + 2500 * kUs, kStart + 2600 * kUs, &t, &sure, &got);
    check(sw3 == 3 && sure && got.same_as(kWarm),
          "next present after refused replacement receives its own warm baked matrix");
  }

  {
    const DisplayColorState kNeutral = {true, {1, 0, 0, 0, 1, 0, 0, 0, 1}};
    const DisplayColorState kWarm = {true, {1, 0, 0, 0, 0.85f, 0, 0, 0, 0.65f}};
    SwapImages images;
    images.posted(1, kStart + 0 * kUs, 1001, kWarm);
    images.bind(1, 1);
    images.drawn(1, kStart + 440 * kUs);
    images.posted(2, kStart + 449 * kUs, 1002, kWarm);
    images.bind(2, 2);
    uint64_t t = 0;
    bool sure = false;
    DisplayColorState got;
    const uint32_t sw1 = images.image(kStart + 451 * kUs, kStart + 500 * kUs, &t, &sure, &got);
    check(sw1 == 1 && !sure && got.same_as(kWarm),
          "ambiguous image with unanimous warm candidates preserves warm baked state");
    images.drawn(2, kStart + 900 * kUs);
    const uint32_t sw2 = images.image(kStart + 950 * kUs, kStart + 1000 * kUs, &t, &sure, &got);
    check(sw2 == 2 && sure && got.same_as(kWarm), "following image resolves cleanly");

    images.posted(3, kStart + 10000 * kUs, 1003, kNeutral);
    images.bind(3, 3);
    images.drawn(3, kStart + 10440 * kUs);
    images.posted(4, kStart + 10449 * kUs, 1004, kWarm);
    images.bind(4, 4);
    const uint32_t sw3 = images.image(kStart + 10451 * kUs, kStart + 10500 * kUs, &t, &sure, &got);
    check(sw3 == 3 && !sure && !got.applied,
          "ambiguous image across neutral->warm boundary conservatively clears applied");
    images.refused(4);
    check(images.waiting() == 0, "refusing B leaves queue clean");
  }

  printf("%s\n", failures ? "FAILED" : "done");
  return failures ? 1 : 0;
}
