// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstring>

namespace idroid::bluetooth {


inline const char* socket_path = nullptr;
inline std::atomic<bool> wireless_iap{false};
inline bool daemon(const char* path) { return !strcmp(path, "/usr/sbin/bluetoothd"); }
bool supported(const char* machine, const char* build, const char* socket);



inline constexpr char kTransport[] = "BT_HCI_TRANSPORT=VIRT:VIRT:/dev/idroid-hci";
inline constexpr char kCommands[] = "/dev/idroid-hci-in";
inline constexpr char kEvents[] = "/dev/idroid-hci-out";

int open_endpoint(bool commands, int flags);

}
