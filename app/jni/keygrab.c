// SPDX-License-Identifier: GPL-3.0-or-later

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVICES 16
#define BITS(n) (((n) + 7) / 8)
#define TEST(bits, n) (((bits)[(n) / 8] >> ((n) % 8)) & 1)

struct device {
  int fd;
  char node[32];
  int grabbed;
  int dropped;
  long tag;
  long long since, until;
  unsigned char down[BITS(KEY_CNT)];
};

static struct device devices[MAX_DEVICES];
static long session;
static int reported = -1;

static int has_keys(int fd) {
  unsigned char ev[BITS(EV_CNT)] = {0}, keys[BITS(KEY_CNT)] = {0};
  if (ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) < 0 || !TEST(ev, EV_KEY)) return 0;
  if (TEST(ev, EV_REL) || TEST(ev, EV_ABS)) return 0;
  if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0) return 0;
  return TEST(keys, KEY_A) && TEST(keys, KEY_Z) && TEST(keys, KEY_SPACE) && TEST(keys, KEY_ENTER);
}

static int keyboard_bus(struct input_id id) {
  return id.bustype != BUS_VIRTUAL || (id.vendor == 0x15d9 && id.product == 0x00a3);
}

static int is_keyboard(int fd) {
  struct input_id id;
  if (ioctl(fd, EVIOCGID, &id) < 0 || !keyboard_bus(id)) return 0;
  return has_keys(fd);
}

static int any_down(int fd) {
  unsigned char state[BITS(KEY_CNT)] = {0};
  if (ioctl(fd, EVIOCGKEY(sizeof state), state) < 0) return 1;
  for (size_t i = 0; i < sizeof state; ++i)
    if (state[i]) return 1;
  return 0;
}

static long long now_us(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static int owned(const struct device *d, const struct input_event *e) {
  long long t = e->input_event_sec * 1000000LL + e->input_event_usec;
  return d->since && t >= d->since && (!d->until || t < d->until);
}

static void emit(struct device *d, int code, int value) {
  int was = TEST(d->down, code);
  if (was == !!value) return;
  d->down[code / 8] ^= 1 << (code % 8);
  for (int i = 0; i < MAX_DEVICES; ++i)
    if (&devices[i] != d && devices[i].fd >= 0 && TEST(devices[i].down, code)) return;
  printf("k %ld %d %d\n", d->tag, code, value);
}

static void release_held(struct device *d) {
  for (int code = 0; code < KEY_CNT; ++code)
    if (TEST(d->down, code)) emit(d, code, 0);
}

static void report(void) {
  int n = 0;
  for (int i = 0; i < MAX_DEVICES; ++i) n += devices[i].fd >= 0 && devices[i].grabbed;
  if (n != reported) printf("n %d\n", n);
  reported = n;
}

static void drop(struct device *d) {
  if (d->since) release_held(d);
  close(d->fd);
  d->fd = -1;
  d->grabbed = 0;
}

static void resync(struct device *d) {
  unsigned char state[BITS(KEY_CNT)] = {0};
  if (ioctl(d->fd, EVIOCGKEY(sizeof state), state) < 0) return;
  for (int code = 0; code < KEY_CNT; ++code) emit(d, code, TEST(state, code));
}

static void readable(struct device *d) {
  struct input_event ev[64];
  for (;;) {
    ssize_t n = read(d->fd, ev, sizeof ev);
    if (n < 0) {
      if (errno == ENODEV) drop(d);
      return;
    }
    for (size_t i = 0; i < (size_t)n / sizeof *ev; ++i) {
      if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED) {
        d->dropped = 1;
        continue;
      }
      if (d->dropped) {
        if (ev[i].type != EV_SYN || ev[i].code != SYN_REPORT) continue;
        d->dropped = 0;
        if (owned(d, &ev[i])) resync(d);
        continue;
      }
      if (!owned(d, &ev[i]) || ev[i].type != EV_KEY || ev[i].value == 2 || ev[i].code >= KEY_CNT) continue;
      emit(d, ev[i].code, ev[i].value);
    }
  }
}

static void apply_grabs(void) {
  for (int i = 0; i < MAX_DEVICES; ++i) {
    struct device *d = &devices[i];
    if (d->fd < 0) continue;
    if (session && !d->grabbed && !any_down(d->fd)) {
      if (ioctl(d->fd, EVIOCGRAB, 1) != 0) continue;
      long long since = now_us();
      if (any_down(d->fd)) {
        ioctl(d->fd, EVIOCGRAB, 0);
        continue;
      }
      d->grabbed = 1;
      d->tag = session;
      d->since = since;
      d->until = 0;
      d->dropped = 0;
      memset(d->down, 0, sizeof d->down);
    } else if (!session && d->grabbed) {
      ioctl(d->fd, EVIOCGRAB, 0);
      d->grabbed = 0;
      d->until = now_us();
      readable(d);
      if (d->fd < 0) continue;
      release_held(d);
      d->since = 0;
    }
  }
  report();
}

static void command(const char *line) {
  if (line[0] == 'g' && line[1] == ' ') {
    long n = strtol(line + 2, NULL, 10);
    if (n <= 0) return;
    if (session) {
      session = 0;
      apply_grabs();
    }
    session = n;
    printf("s %ld\n", session);
    apply_grabs();
  } else if (line[0] == 'r') {
    session = 0;
    apply_grabs();
  }
}

static void add(const char *name) {
  if (strncmp(name, "event", 5) != 0) return;
  char node[32];
  snprintf(node, sizeof node, "/dev/input/%s", name);
  for (int i = 0; i < MAX_DEVICES; ++i)
    if (devices[i].fd >= 0 && strcmp(devices[i].node, node) == 0) return;
  int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return;
  int clock = CLOCK_MONOTONIC;
  ioctl(fd, EVIOCSCLOCKID, &clock);
  if (!is_keyboard(fd)) {
    close(fd);
    return;
  }
  for (int i = 0; i < MAX_DEVICES; ++i) {
    if (devices[i].fd >= 0) continue;
    memset(&devices[i], 0, sizeof devices[i]);
    devices[i].fd = fd;
    snprintf(devices[i].node, sizeof devices[i].node, "%s", node);
    return;
  }
  close(fd);
}

static void scan(void) {
  DIR *dir = opendir("/dev/input");
  if (!dir) return;
  for (struct dirent *e; (e = readdir(dir));) add(e->d_name);
  closedir(dir);
}

int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  for (int i = 0; i < MAX_DEVICES; ++i) devices[i].fd = -1;
  int watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (watch >= 0) inotify_add_watch(watch, "/dev/input", IN_CREATE | IN_ATTRIB);
  scan();
  report();
  char line[64];
  size_t len = 0;
  for (;;) {
    struct pollfd p[MAX_DEVICES + 2];
    int map[MAX_DEVICES + 2], n = 0;
    p[n] = (struct pollfd){.fd = 0, .events = POLLIN};
    map[n++] = -1;
    if (watch >= 0) {
      p[n] = (struct pollfd){.fd = watch, .events = POLLIN};
      map[n++] = -2;
    }
    int waiting = 0;
    for (int i = 0; i < MAX_DEVICES; ++i) {
      if (devices[i].fd < 0) continue;
      waiting |= session && !devices[i].grabbed;
      p[n] = (struct pollfd){.fd = devices[i].fd, .events = POLLIN};
      map[n++] = i;
    }
    if (poll(p, n, waiting ? 20 : -1) < 0 && errno != EINTR) return 1;
    if (p[0].revents) {
      char buf[256];
      ssize_t r = read(0, buf, sizeof buf);
      if (r <= 0) return 0;
      for (ssize_t j = 0; j < r; ++j) {
        if (buf[j] != '\n') {
          if (len < sizeof line - 1) line[len++] = buf[j];
          continue;
        }
        line[len] = 0;
        len = 0;
        command(line);
      }
    }
    for (int k = 1; k < n; ++k) {
      if (!p[k].revents) continue;
      if (map[k] == -2) {
        char buf[1024] __attribute__((aligned(__alignof__(struct inotify_event))));
        ssize_t r;
        while ((r = read(watch, buf, sizeof buf)) > 0) {
          for (char *q = buf; q < buf + r;) {
            struct inotify_event *e = (struct inotify_event *)q;
            if (e->len) add(e->name);
            q += sizeof *e + e->len;
          }
        }
      } else if (devices[map[k]].fd < 0) {
        continue;
      } else if (p[k].revents & (POLLERR | POLLHUP | POLLNVAL)) {
        drop(&devices[map[k]]);
      } else {
        readable(&devices[map[k]]);
      }
    }
    apply_grabs();
  }
}
