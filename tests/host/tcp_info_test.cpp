// SPDX-License-Identifier: GPL-3.0-or-later
#include "tcp_info.h"

constexpr bool tcp_info_test() {
  tcp_info t{};
  t.tcpi_state = 1;
  t.tcpi_rtt = 1701;
  t.tcpi_rto = 201000;
  t.tcpi_snd_mss = 1448;
  t.tcpi_snd_cwnd = 10;
  t.tcpi_snd_ssthresh = 0x7fffffff;
  t.tcpi_delivery_rate = 1234567;
  t.tcpi_bytes_sent = (1ull << 32) + 7000;
  t.tcpi_bytes_retrans = 1000;
  t.tcpi_bytes_received = (2ull << 32) + 912;
  t.tcpi_unacked = 3;
  t.tcpi_notsent_bytes = 500;
  t.tcpi_rcv_space = 65535;
  auto d = idroid::translate_tcp_info(t, 4500, 4, sizeof t);
  if (d.state != 4 || d.srtt != 2 || d.rto != 201 || d.cwnd != 14480 ||
      d.ssthresh != UINT32_MAX || d.snd_bw != 9876536 || d.snd_nxt != 6000 ||
      d.rcv_nxt != 912 || d.txunacked != 4000 || d.snd_sbbytes != 4500 ||
      d.wifi_txbytes != t.tcpi_bytes_sent || d.last_outif != 4) return false;
  t.tcpi_delivery_rate = UINT64_MAX;
  d = idroid::translate_tcp_info(t, 100, 1, offsetof(tcp_info, tcpi_snd_wnd) + 4);
  return !d.txunacked && d.snd_bw == UINT64_MAX && !d.wifi_txbytes &&
         d.rcv_space == 65535 && d.last_outif == 1;
}

static_assert(tcp_info_test());
int main() { return tcp_info_test() ? 0 : 1; }
