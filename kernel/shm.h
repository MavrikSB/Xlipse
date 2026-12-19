

#pragma once
#include <cstddef>
#include <cstdint>

#include <atomic>

namespace idroid::shm {

void init();

void* alloc(size_t size);

void* alloc_raw(size_t size);
void free(void* p);
void zero(void* p, size_t len);
template <typename T>
T* make(size_t count = 1) { return static_cast<T*>(alloc(sizeof(T) * count)); }

class Lock {
 public:
  void lock();
  void unlock();

  std::atomic<uint32_t> s_{0};
};

struct Hold {
  explicit Hold(Lock& l) : l_(l) { l_.lock(); }
  ~Hold() { l_.unlock(); }
  Hold(const Hold&) = delete;
  Hold& operator=(const Hold&) = delete;
  Lock& l_;
};





void quiesce_others();

void reset_after_fork();

void clear_tid_cache();



struct QuiesceGuard {
  QuiesceGuard();
  ~QuiesceGuard();
  QuiesceGuard(const QuiesceGuard&) = delete;
  QuiesceGuard& operator=(const QuiesceGuard&) = delete;
};


void wake_all(std::atomic<uint32_t>* word);
void futex_wake_one(std::atomic<uint32_t>* word);
void futex_wake_all(std::atomic<uint32_t>* word);
bool wait(std::atomic<uint32_t>* word, uint32_t expect, int64_t timeout_ns,
          bool* interrupted = nullptr);


bool wait_raw(std::atomic<uint32_t>* word, uint32_t expect, int64_t timeout_ns,
              bool* interrupted = nullptr);

}
