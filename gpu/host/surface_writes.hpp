// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace idroid {

class SurfaceWrites {
 public:
  using List = std::vector<std::pair<uint64_t, uint64_t>>;

  class Targets {
    using Write = List::value_type;
    std::optional<Write> first_;
    std::map<uint64_t, uint64_t> rest_;
    List earlier_;

   public:
    bool empty() const { return !first_; }

    void add(Write write) {
      if (!first_) {
        first_ = write;
        return;
      }
      auto& through = first_->first == write.first
                          ? first_->second
                          : rest_.try_emplace(write.first, write.second).first->second;
      if (through == write.second) return;
      earlier_.emplace_back(write.first, std::min(through, write.second));
      through = std::max(through, write.second);
    }

    template <class Runs, class Alone>
    std::optional<Write> pending(Runs runs, Alone alone) const {
      auto left = [&](uint64_t queue, uint64_t through) -> std::optional<Write> {
        if (runs(queue, through)) return Write{queue, through};
        if (earlier_.empty() || !alone(queue, through)) return std::nullopt;
        for (const auto& w : earlier_)
          if (w.first == queue && runs(queue, w.second)) return w;
        return std::nullopt;
      };
      if (!first_) return std::nullopt;
      if (auto w = left(first_->first, first_->second)) return w;
      for (const auto& [queue, through] : rest_)
        if (auto w = left(queue, through)) return w;
      return std::nullopt;
    }
    template <class Runs>
    std::optional<Write> pending(Runs runs) const {
      return pending(runs, [](uint64_t, uint64_t) { return false; });
    }
  };

  void add(List& list, uint64_t queue, uint64_t seqno) {
    if (std::none_of(list.begin(), list.end(), [=](auto w) { return w.first == queue; }))
      bucket(queue).push_back({queue, &list});
    list.emplace_back(queue, seqno);
  }

  void retire(uint64_t queue, uint64_t through, uint64_t alone = 0) {
    auto done = [=](uint64_t seqno) { return seqno <= through || (alone && seqno == alone); };
    auto& entries = bucket(queue);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) {
      if (e.queue != queue) return false;
      auto& list = *e.list;
      if (list.size() == 1 && done(list.front().second)) {
        list.clear();
        return true;
      }
      bool remains = false;
      list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& w) {
        if (w.first != queue) return false;
        if (done(w.second)) return true;
        remains = true;
        return false;
      }), list.end());
      return !remains;
    }), entries.end());
  }

  void forget(List& list) {
    for (auto w : list) remove(list, w.first);
    list.clear();
  }

  void downloaded(List& list, const List& snapshot) {
    if (snapshot.empty() || list.empty()) return;
    if (list == snapshot) return forget(list);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& w) {
      return std::find(snapshot.begin(), snapshot.end(), w) != snapshot.end();
    }), list.end());
    for (auto w : snapshot) {
      if (std::none_of(list.begin(), list.end(), [=](auto now) { return now.first == w.first; }))
        remove(list, w.first);
    }
  }

 private:
  struct Entry { uint64_t queue; List* list; };
  std::array<std::vector<Entry>, 64> buckets_;

  std::vector<Entry>& bucket(uint64_t queue) {
    return buckets_[(queue ^ (queue >> 40)) % buckets_.size()];
  }

  void remove(List& list, uint64_t queue) {
    auto& entries = bucket(queue);
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) {
      return e.queue == queue && e.list == &list;
    }), entries.end());
  }
};

}
