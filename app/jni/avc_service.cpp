// SPDX-License-Identifier: GPL-3.0-or-later
#include "../hw_avc.h"
#include "../../kernel/avc_protocol.h"
#include <android/log.h>
#include <android/sharedmem.h>
#include <cerrno>
#include <ctime>
#include <jni.h>
#include <pthread.h>
#include <sys/mman.h>
#include <vector>

namespace {
using namespace idroid::avc;
#define AVC_LOG(...) __android_log_print(ANDROID_LOG_INFO, "iDroidAvc", __VA_ARGS__)
bool offer(int sock, int fd) {
  alignas(cmsghdr) char buf[CMSG_SPACE(sizeof(int))]{};
  char version = 1;
  iovec io{&version, 1};
  msghdr msg{};
  msg.msg_iov = &io;
  msg.msg_iovlen = 1;
  msg.msg_control = buf;
  msg.msg_controllen = sizeof(buf);
  auto* c = CMSG_FIRSTHDR(&msg);
  c->cmsg_level = SOL_SOCKET;
  c->cmsg_type = SCM_RIGHTS;
  c->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c), &fd, sizeof(fd));
  return sendmsg(sock, &msg, MSG_NOSIGNAL) == 1;
}

int64_t micros() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

void serve(int sock, uint8_t* base) {
  HwAvc codec;
  std::vector<uint8_t> bytes;
  uint32_t width = 0, height = 0;
  int64_t last = 0, start = 0, total = 0, worst = 0, maxGap = 0;
  HwAvc::Timing sums{};
  int count = 0, gaps = 0, forced = 0;
  for (;;) {
    Frame f{};
    ssize_t n = recv(sock, &f, sizeof(f), MSG_TRUNC);
    if (n < 0 && errno == EINTR) continue;
    if (n != sizeof(f) || !valid(f.width, f.height)) break;
    bool reset = width != f.width || height != f.height;
    if (reset) {
      codec.close();
      if (!codec.open(f.width, f.height, 60)) {
        AVC_LOG("hardware encoder unavailable %ux%u", f.width, f.height);
        break;
      }
      width = f.width;
      height = f.height;
      AVC_LOG("opened %s %ux%u", codec.name(), width, height);
    }
    if (reset) {
      last = start = total = worst = maxGap = 0;
      sums = {};
      count = gaps = forced = 0;
    }
    const auto t = micros();
    HwAvc::Timing timing{};
    if (!codec.encode(base, width, base + width * height, width, f.pts, reset || f.idr,
                      bytes, reset ? 500 : 80, &timing)
        || bytes.empty() || bytes.size() > kOutput) {
      AVC_LOG("failed frame %u", f.sequence);
      break;
    }
    memcpy(base + kInput, bytes.data(), bytes.size());
    Reply r{static_cast<uint32_t>(bytes.size()), f.sequence};
    if (send(sock, &r, sizeof(r), MSG_NOSIGNAL) != sizeof(r)) break;
    const auto now = micros();
    if (!last) {
      AVC_LOG("first frame %u bytes in %lld us", r.bytes, (long long)(now-t));
      start = last = now;
      continue;
    }
    if (now - last > 25000) ++gaps;
    if (now - last > maxGap) maxGap = now - last;
    last = now;
    total += now - t;
    sums.acquireUs += timing.acquireUs;
    sums.copyUs += timing.copyUs;
    sums.queueUs += timing.queueUs;
    sums.outputUs += timing.outputUs;
    if (now - t > worst) worst = now - t;
    if (f.idr) ++forced;
    if (++count == 60) {
      AVC_LOG("60 intervals span=%lldms mean=%lldus max=%lldus gaps>25ms=%d maxGap=%lldus idrRequests=%d"
              " meanUs acquire=%lld nv12=%lld queue=%lld output=%lld",
              (long long)((now-start)/1000), (long long)(total/count), (long long)worst,
              gaps, (long long)maxGap, forced, (long long)(sums.acquireUs/count),
              (long long)(sums.copyUs/count), (long long)(sums.queueUs/count), (long long)(sums.outputUs/count));
      start = now;
      sums = {};
      count = gaps = forced = 0;
      total = worst = maxGap = 0;
    }
  }
}

void* accept_loop(void* arg) {
  int listener = static_cast<int>(reinterpret_cast<intptr_t>(arg));
  pthread_setname_np(pthread_self(), "idroid-avc");
  for (;;) {
    int sock = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (sock < 0 && errno == EINTR) continue;
    if (sock < 0) break;
    if (same_uid(sock)) {
      int fd = ASharedMemory_create("idroid-avc", kSize);
      if (fd >= 0) {
        void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
          if (offer(sock, fd)) serve(sock, static_cast<uint8_t*>(p));
          munmap(p, kSize);
        }
        close(fd);
      }
    }
    close(sock);
  }
  close(listener);
  return nullptr;
}
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_idroid_panel_Kernel_startAvc(JNIEnv* env, jclass, jstring endpoint) {
  sockaddr_un addr{};
  const char* name = env->GetStringUTFChars(endpoint, nullptr);
  if (!name) return JNI_FALSE;
  auto len = idroid::avc::address(addr, name);
  env->ReleaseStringUTFChars(endpoint, name);
  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (fd < 0) return JNI_FALSE;
  pthread_t thread;
  if (!len || bind(fd, reinterpret_cast<sockaddr*>(&addr), len) || listen(fd, 1) ||
      pthread_create(&thread, nullptr, accept_loop, reinterpret_cast<void*>(static_cast<intptr_t>(fd)))) {
    close(fd);
    return JNI_FALSE;
  }
  pthread_detach(thread);
  return JNI_TRUE;
}
