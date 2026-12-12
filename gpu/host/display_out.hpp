// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <media/NdkImageReader.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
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

#include "display_link.h"

class DisplayOut {
 public:
  explicit DisplayOut(void (*say)(const char* fmt, ...)) : say_(say) {}

  bool start(uint32_t width, uint32_t height, const std::string& relay) {
    width_ = width, height_ = height, relay_ = relay;
    const uint64_t usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    media_status_t r = AImageReader_newWithUsage(static_cast<int32_t>(width), static_cast<int32_t>(height),
                                                 AIMAGE_FORMAT_RGBA_8888, usage, kImages, &reader_);
    if (r != AMEDIA_OK || !reader_) {
      say_("the display: no image reader (%d)", r);
      return false;
    }
    AImageReader_ImageListener listener = {this, [](void* ctx, AImageReader*) {
                                             static_cast<DisplayOut*>(ctx)->image_available();
                                           }};
    AImageReader_setImageListener(reader_, &listener);
    if (AImageReader_getWindow(reader_, &window_) != AMEDIA_OK || !window_) {
      say_("the display: the image reader has no window");
      return false;
    }
    std::thread([this] { link_loop(); }).detach();
    return true;
  }

  ANativeWindow* window() const { return window_; }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }

  bool showing() {
    std::lock_guard<std::mutex> hold(lock_);
    return link_ >= 0 && showing_;
  }

  void note_presented() {
    std::lock_guard<std::mutex> hold(lock_);
    ++presented_;
  }

 private:
  static constexpr int32_t kImages = 8;

  static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  void image_available() {
    std::unique_lock<std::mutex> hold(lock_);
    if (held_.size() == kImages) {
      ++waited_;
      image_released_.wait(hold, [&] { return held_.size() < kImages; });
    }
    AImage* image = nullptr;
    int fence = -1;
    media_status_t r = AImageReader_acquireNextImageAsync(reader_, &image, &fence);
    if (r != AMEDIA_OK || !image) {
      if (++failures_ <= 5) say_("the display: no image of a presented frame (%d)", r);
      return;
    }
    AHardwareBuffer* buffer = nullptr;
    if (link_ < 0 || !showing_ || AImage_getHardwareBuffer(image, &buffer) != AMEDIA_OK || !buffer) {
      if (fence >= 0) close(fence);
      AImage_delete(image);
      ++dropped_;
      return;
    }
    uint64_t id = 0;
    AHardwareBuffer_getId(buffer, &id);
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
                         fence >= 0 ? 1u : 0u};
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
    if (fence >= 0) close(fence);
    if (!ok) {
      AImage_delete(image);
      ++dropped_;
      return;
    }
    held_[seq] = image;
    ++frames_;
    const double t = now();
    if (!since_) since_ = t;
    if (t - since_ >= 1.0) {
      say_("the display: %u frames to the app in %.2f s (%u presents asked, %u released, %u dropped, %u waits "
          "for release, %zu held)",
          frames_, t - since_, presented_, released_, dropped_, waited_, held_.size());
      since_ = t, frames_ = presented_ = released_ = dropped_ = waited_ = 0;
    }
  }

  void forget_link() {
    for (auto& [seq, image] : held_) AImage_delete(image);
    held_.clear();
    image_released_.notify_one();
    sent_.clear();
    showing_ = false;
  }

  void link_loop() {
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
        ssize_t n;
        do n = recv(sv[0], &p, sizeof p, 0);
        while (n < 0 && errno == EINTR);
        if (n != static_cast<ssize_t>(sizeof p)) break;
        std::lock_guard<std::mutex> hold(lock_);
        if (p.magic == kDisplayReleased) {
          auto it = held_.find(p.a);
          if (it != held_.end()) {
            AImage_delete(it->second);
            held_.erase(it);
            image_released_.notify_one();
            ++released_;
          }
        } else if (p.magic == kDisplayShowing) {
          const bool showing = p.a != 0;
          if (showing != showing_) say_("the display: the app %s", showing ? "shows it" : "has no surface");
          if (!showing) forget_link();
          showing_ = showing;
        }
      }
      {
        std::lock_guard<std::mutex> hold(lock_);
        if (showing_) say_("the display: the app is gone");
        link_ = -1;
        forget_link();
      }
      close(sv[0]);
      int status = 0;
      waitpid(pid, &status, 0);
      if (!WIFEXITED(status) || (WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 3)) {
        say_("the display: the relay cannot run (%s: status %#x); frames go the panel link's way", relay_.c_str(),
            status);
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }

  void (*say_)(const char* fmt, ...);
  uint32_t width_ = 0, height_ = 0;
  std::string relay_;
  AImageReader* reader_ = nullptr;
  ANativeWindow* window_ = nullptr;

  std::mutex lock_;
  std::condition_variable image_released_;
  int link_ = -1;
  bool showing_ = false;
  std::set<uint64_t> sent_;
  std::map<uint32_t, AImage*> held_;
  uint32_t seq_ = 0;
  double since_ = 0;
  uint32_t frames_ = 0, presented_ = 0, released_ = 0, dropped_ = 0, waited_ = 0, failures_ = 0;
};
