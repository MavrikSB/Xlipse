// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <android/data_space.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <media/NdkImageReader.h>
#include <reims_vgpu.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "display_link.h"

class DisplayOut {
 public:
  explicit DisplayOut(void (*say)(const char* fmt, ...)) : say_(say) {}

  bool start(uint32_t width, uint32_t height, const std::string& relay) {
    width_ = width, height_ = height, relay_ = relay;
    const char* drv = getenv("IDROID_VULKAN_DRIVER_NAME");
    panvk_ = drv && strcmp(drv, "libvulkan_panfrost.so") == 0;
    reader_ = make_reader(&window_);
    if (!reader_) return false;
    std::thread([this] { link_loop(); }).detach();
    return true;
  }

  ANativeWindow* window() const { return window_; }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }

  bool showing() {
    std::lock_guard<std::mutex> hold(lock_);
    return link_ >= 0 && showing_ && !retired_;
  }

  void note_presented() {
    std::lock_guard<std::mutex> hold(lock_);
    ++presented_;
    hidden_ = false;
  }

  
  
  
  void hide() {
    std::lock_guard<std::mutex> hold(lock_);
    if (hidden_) return;
    hidden_ = true;
    if (link_ < 0 || !showing_) return;
    DisplayPacket p = {kDisplayFrame, 0, 0, 0, 0};
    if (send(link_, &p, sizeof p, MSG_NOSIGNAL) != static_cast<ssize_t>(sizeof p)) shutdown(link_, SHUT_RDWR);
  }

 private:
  static constexpr int32_t kImages = 8;
  using GetId = int (*)(const AHardwareBuffer*, uint64_t*);
  const GetId get_id_ = reinterpret_cast<GetId>(dlsym(RTLD_DEFAULT, "AHardwareBuffer_getId"));

  AImageReader* make_reader(ANativeWindow** window) {
    const uint64_t usage = panvk_
        ? (AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
           AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN)
        : (AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY);
    AImageReader* reader = nullptr;
    media_status_t result = AImageReader_newWithUsage(static_cast<int32_t>(width_), static_cast<int32_t>(height_),
                                                      AIMAGE_FORMAT_RGBA_8888, usage, kImages, &reader);
    if (result != AMEDIA_OK || !reader) {
      say_("the display: no image reader (%d)", result);
      return nullptr;
    }
    AImageReader_ImageListener listener = {this, [](void* ctx, AImageReader* source) {
                                             static_cast<DisplayOut*>(ctx)->image_available(source);
                                           }};
    AImageReader_BufferRemovedListener removed = {
        this, [](void* ctx, AImageReader* source, AHardwareBuffer* buffer) {
          static_cast<DisplayOut*>(ctx)->buffer_removed(source, buffer);
        }};
    if (AImageReader_getWindow(reader, window) != AMEDIA_OK || !*window ||
        AImageReader_setImageListener(reader, &listener) != AMEDIA_OK ||
        (!get_id_ && AImageReader_setBufferRemovedListener(reader, &removed) != AMEDIA_OK)) {
      say_("the display: cannot set up the image reader");
      AImageReader_delete(reader);
      return nullptr;
    }
    ANativeWindow_setBuffersDataSpace(*window, ADATASPACE_SRGB);
    return reader;
  }

  bool replace_reader() {
    ANativeWindow* next_window = nullptr;
    AImageReader* next = make_reader(&next_window);
    if (!next) return false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      next_reader_ = next;
    }
    const bool replaced = rvg_android_replace_native_window(next_window);
    AImageReader* discard = next;
    std::vector<AHardwareBuffer*> drop;
    {
      std::lock_guard<std::mutex> hold(lock_);
      next_reader_ = nullptr;
      if (replaced) {
        discard = reader_;
        reader_ = next;
        held_.clear();
        retired_ = false;
      }
      drop = take_fallback_buffers_locked(discard);
    }
    if (!get_id_) AImageReader_setBufferRemovedListener(discard, nullptr);
    release_buffers(drop);
    AImageReader_delete(discard);
    return replaced;
  }

  static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  void reset_counts_locked(double since) {
    since_ = since;
    frames_ = presented_ = released_ = dropped_ = waited_ = 0;
  }

  static void release_buffers(const std::vector<AHardwareBuffer*>& buffers) {
    for (AHardwareBuffer* b : buffers) AHardwareBuffer_release(b);
  }

  std::vector<AHardwareBuffer*> take_fallback_buffers_locked(AImageReader* source) {
    std::vector<AHardwareBuffer*> drop;
    for (auto it = fallback_ids_.begin(); it != fallback_ids_.end();) {
      if (!source || it->first.first == source) {
        sent_.erase(it->second);
        drop.push_back(it->first.second);
        it = fallback_ids_.erase(it);
      } else {
        ++it;
      }
    }
    return drop;
  }

  void buffer_removed(AImageReader* source, AHardwareBuffer* buffer) {
    AHardwareBuffer* release = nullptr;
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = fallback_ids_.find({source, buffer});
      if (it != fallback_ids_.end()) {
        sent_.erase(it->second);
        release = it->first.second;
        fallback_ids_.erase(it);
      }
    }
    if (release) AHardwareBuffer_release(release);
  }

  uint64_t buffer_id_locked(AImageReader* source, AHardwareBuffer* buffer) {
    uint64_t id = 0;
    if (get_id_) return get_id_(buffer, &id) == 0 ? id : 0;
    const auto key = std::make_pair(source, buffer);
    auto it = fallback_ids_.find(key);
    if (it != fallback_ids_.end()) return it->second;
    AHardwareBuffer_acquire(buffer);
    id = next_fallback_id_++;
    if (next_fallback_id_ == 0) next_fallback_id_ = 1;
    fallback_ids_.emplace(key, id);
    return id;
  }

  void image_available(AImageReader* source) {
    std::unique_lock<std::mutex> hold(lock_);
    if (source == reader_ && held_.size() == kImages) {
      ++waited_;
      image_released_.wait(hold, [&] { return held_.size() < kImages || retired_ || source != reader_; });
    }
    if (source != next_reader_ && (source != reader_ || retired_)) return;
    AImage* image = nullptr;
    int fence = -1;
    media_status_t r = AImageReader_acquireNextImageAsync(source, &image, &fence);
    if (r != AMEDIA_OK || !image) {
      if (++failures_ <= 5) say_("the display: no image of a presented frame (%d)", r);
      return;
    }
    if (panvk_ && fence >= 0) {
      pollfd p = {fence, POLLIN, 0};
      int waited;
      do {
        p.revents = 0;
        waited = poll(&p, 1, 200);
      } while (waited < 0 && errno == EINTR);
      if (waited <= 0 || !(p.revents & POLLIN)) {
        if (++failures_ <= 5) say_("the display: PanVK acquire fence did not signal (%d)", waited);
        AImage_deleteAsync(image, fence);
        ++dropped_;
        return;
      }
      close(fence);
      fence = -1;
    }
    AHardwareBuffer* buffer = nullptr;
    if (link_ < 0 || !showing_ || hidden_ || AImage_getHardwareBuffer(image, &buffer) != AMEDIA_OK || !buffer) {
      AImage_deleteAsync(image, fence);
      ++dropped_;
      return;
    }
    const uint64_t id = buffer_id_locked(source, buffer);
    if (!id) {
      if (++failures_ <= 5) say_("the display: cannot get a buffer ID");
      AImage_deleteAsync(image, fence);
      ++dropped_;
      return;
    }
    bool ok = true;
    if (!sent_.count(id)) {
      AHardwareBuffer_Desc d = {};
      AHardwareBuffer_describe(buffer, &d);
      DisplayPacket p = {kDisplayBuffer, static_cast<uint32_t>(id), static_cast<uint32_t>(id >> 32), d.width,
                         d.height};
      ok = send(link_, &p, sizeof p, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof p) &&
           AHardwareBuffer_sendHandleToUnixSocket(buffer, link_) == 0;
      if (ok) sent_.insert(id);
    }
    const uint32_t seq = ++seq_;
    if (ok) {
      DisplayPacket p = {kDisplayFrame, static_cast<uint32_t>(id), static_cast<uint32_t>(id >> 32), seq,
                         (fence >= 0 ? kDisplayAcquireFence : 0u) |
                             (release_fences_ ? kDisplayReleaseFences : 0u)};
      iovec iov = {&p, sizeof p};
      msghdr msg = {};
      msg.msg_iov = &iov;
      msg.msg_iovlen = 1;
      alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
      if (fence >= 0) {
        msg.msg_control = control;
        msg.msg_controllen = sizeof control;
        cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cm), &fence, sizeof(int));
      }
      ok = sendmsg(link_, &msg, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof p);
    }
    if (!ok) {
      shutdown(link_, SHUT_RDWR);
      AImage_deleteAsync(image, fence);
      ++dropped_;
      return;
    }
    if (fence >= 0) close(fence);
    held_[seq] = image;
    ++frames_;
    const double t = now();
    if (!since_) since_ = t;
    if (t - since_ >= 1.0) {
      say_("the display: %u frames to the app in %.2f s (%u presents asked, %u released, %u dropped, %u waits "
          "for release, %zu held)",
          frames_, t - since_, presented_, released_, dropped_, waited_, held_.size());
      reset_counts_locked(t);
    }
  }

  void link_loop() {
    pthread_setname_np(pthread_self(), "display-link");
    for (;;) {
      int sv[2];
      if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
        say_("the display: no socket pair (%s)", strerror(errno));
        return;
      }
      const std::string command = "exec " + relay_ + " " + std::to_string(sv[1]);
      const pid_t pid = fork();
      if (pid == 0) {
        fcntl(sv[1], F_SETFD, 0);
        for (int fd = 3; fd < 1024; ++fd)
          if (fd != sv[1]) close(fd);
        execl("/system/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        _exit(127);
      }
      close(sv[1]);
      if (pid < 0) {
        close(sv[0]);
        say_("the display: no relay (%s)", strerror(errno));
        return;
      }
      {
        std::lock_guard<std::mutex> hold(lock_);
        link_ = sv[0];
      }
      for (;;) {
        DisplayPacket p;
        iovec iov = {&p, sizeof p};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
        msghdr msg = {};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof control;
        ssize_t n;
        do n = recvmsg(sv[0], &msg, MSG_CMSG_CLOEXEC);
        while (n < 0 && errno == EINTR);
        int fence = -1;
        size_t descriptors = 0;
        for (cmsghdr* c = n > 0 ? CMSG_FIRSTHDR(&msg) : nullptr; c; c = CMSG_NXTHDR(&msg, c)) {
          if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
          const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
          descriptors += count;
          for (size_t i = 0; i < count; ++i) {
            int fd;
            memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
            if (fence < 0) fence = fd;
            else close(fd);
          }
        }
        const bool received = n == static_cast<ssize_t>(sizeof p) && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
        const bool released = received && p.magic == kDisplayReleased;
        const bool with_fence = released && p.b == kDisplayReleaseFence;
        if (!received || (released && p.b && !with_fence) || descriptors != static_cast<size_t>(with_fence)) {
          if (fence >= 0) close(fence);
          if (n > 0) say_("the display: incomplete release packet");
          break;
        }
        std::lock_guard<std::mutex> hold(lock_);
        if (released) {
          auto it = held_.find(p.a);
          if (it != held_.end()) {
            AImage_deleteAsync(it->second, fence);
            fence = -1;
            held_.erase(it);
            image_released_.notify_one();
            ++released_;
          }
        } else if (p.magic == kDisplayShowing) {
          const bool compatible = p.c == kDisplayVersion;
          const bool showing = compatible && p.a != 0;
          if (showing != showing_) say_("the display: the app %s", showing ? "shows it" : "has no surface");
          release_fences_ = compatible && p.b != 0;
          
          if (showing && !showing_) reset_counts_locked(0);
          showing_ = showing;
        }
        if (fence >= 0) close(fence);
      }
      shutdown(sv[0], SHUT_RDWR);
      std::vector<AHardwareBuffer*> drop;
      bool retired;
      {
        std::lock_guard<std::mutex> hold(lock_);
        if (showing_) say_("the display: the app is gone");
        link_ = -1;
        showing_ = false;
        release_fences_ = false;
        sent_.clear();
        drop = take_fallback_buffers_locked(nullptr);
        retired = retired_ = !held_.empty();
        image_released_.notify_one();
      }
      release_buffers(drop);
      close(sv[0]);
      int status = 0;
      pid_t ended;
      do ended = waitpid(pid, &status, 0);
      while (ended < 0 && errno == EINTR);
      if (ended < 0) {
        say_("the display: waiting for the relay failed (%s)", strerror(errno));
        return;
      }
      const bool killed = WIFSIGNALED(status) && ++relay_kills_ <= kRelayRestarts;
      if (!killed && (!WIFEXITED(status) || (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 3))) {
        say_("the display: the relay cannot run (%s: status %#x); frames go the panel link's way", relay_.c_str(),
            status);
        return;
      }
      if (killed) say_("the display: the relay was killed (signal %d); starting it again", WTERMSIG(status));
      if (retired && !replace_reader()) {
        say_("the display: cannot replace the retired queue; frames go the panel link's way");
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }

  void (*say_)(const char* fmt, ...);
  uint32_t width_ = 0, height_ = 0;
  std::string relay_;
  bool panvk_ = false;
  static constexpr unsigned kRelayRestarts = 5;
  unsigned relay_kills_ = 0;
  ANativeWindow* window_ = nullptr;

  std::mutex lock_;
  AImageReader* reader_ = nullptr;
  AImageReader* next_reader_ = nullptr;
  std::condition_variable image_released_;
  int link_ = -1;
  bool showing_ = false;
  bool release_fences_ = false;
  bool retired_ = false;
  bool hidden_ = false;  
  std::set<uint64_t> sent_;          
  std::map<std::pair<AImageReader*, AHardwareBuffer*>, uint64_t> fallback_ids_;
  uint64_t next_fallback_id_ = 1;
  std::map<uint32_t, AImage*> held_;
  uint32_t seq_ = 0;
  double since_ = 0;
  uint32_t frames_ = 0, presented_ = 0, released_ = 0, dropped_ = 0, waited_ = 0, failures_ = 0;
};
