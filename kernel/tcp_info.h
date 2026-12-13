// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <linux/tcp.h>

namespace idroid {

struct DarwinTcpInfo {
  uint8_t state, options, snd_scale, rcv_scale;
  uint32_t flags, rto, snd_mss, rcv_mss, rttcur, srtt, rttvar, rttbest;
  uint32_t ssthresh, cwnd, rcv_space, snd_wnd, snd_nxt, rcv_nxt, last_outif, snd_sbbytes, pad;
  uint64_t txpackets, txbytes, txretransmitbytes, txunacked;
  uint64_t rxpackets, rxbytes, rxduplicatebytes, rxoutoforderbytes, snd_bw;
  uint64_t reserved[5], wifi_rxpackets, wifi_rxbytes, wifi_txpackets, wifi_txbytes, tail[5];
};
static_assert(offsetof(DarwinTcpInfo, snd_sbbytes) == 64 &&
              offsetof(DarwinTcpInfo, txunacked) == 96 &&
              offsetof(DarwinTcpInfo, snd_bw) == 136 &&
              offsetof(DarwinTcpInfo, wifi_rxpackets) == 184 && sizeof(DarwinTcpInfo) == 256);

template<class T>
constexpr uint32_t tcp_receive_window(const T& t, size_t length) {
  if constexpr (requires { t.tcpi_rcv_wnd; }) {
    if (length >= offsetof(T, tcpi_rcv_wnd) + sizeof(t.tcpi_rcv_wnd)) return t.tcpi_rcv_wnd;
  }
  return t.tcpi_rcv_space;
}

constexpr DarwinTcpInfo translate_tcp_info(const tcp_info& t, uint32_t queued, uint32_t iface,
                                            size_t length) {
  DarwinTcpInfo d{};
  constexpr uint8_t states[] = {0,4,2,3,6,9,10,0,5,8,1,7,3};
  d.state = t.tcpi_state < sizeof states ? states[t.tcpi_state] : 0;
  d.options = t.tcpi_options & 15;
  d.snd_scale = t.tcpi_snd_wscale;
  d.rcv_scale = t.tcpi_rcv_wscale;
  d.flags = t.tcpi_ca_state == TCP_CA_Recovery;
  d.rto = t.tcpi_rto / 1000;
  d.snd_mss = t.tcpi_snd_mss;
  d.rcv_mss = t.tcpi_rcv_mss;
  d.rttcur = d.srtt = (t.tcpi_rtt + 999ull) / 1000;
  d.rttvar = t.tcpi_rttvar / 1000;
  d.rttbest = t.tcpi_min_rtt / 1000;
  auto window = [&](uint32_t segments) {
    uint64_t bytes = uint64_t(segments) * t.tcpi_snd_mss;
    return bytes > UINT32_MAX ? UINT32_MAX : uint32_t(bytes);
  };
  d.ssthresh = window(t.tcpi_snd_ssthresh);
  d.cwnd = window(t.tcpi_snd_cwnd);
  d.rcv_space = tcp_receive_window(t, length);
  d.snd_wnd = t.tcpi_snd_wnd;
  d.last_outif = iface;
  d.snd_sbbytes = queued;
  d.txpackets = t.tcpi_segs_out;
  d.txbytes = t.tcpi_bytes_sent;
  d.txretransmitbytes = t.tcpi_bytes_retrans;
  d.txunacked = queued > t.tcpi_notsent_bytes ? queued - t.tcpi_notsent_bytes : 0;
  d.rxpackets = t.tcpi_segs_in;
  d.rxbytes = t.tcpi_bytes_received;
  d.snd_nxt = uint32_t(d.txbytes - d.txretransmitbytes);
  d.rcv_nxt = uint32_t(d.rxbytes);
  d.snd_bw = t.tcpi_delivery_rate > UINT64_MAX / 8 ? UINT64_MAX : t.tcpi_delivery_rate * 8;
  if (iface > 1) {
    d.wifi_rxpackets = d.rxpackets;
    d.wifi_rxbytes = d.rxbytes;
    d.wifi_txpackets = d.txpackets;
    d.wifi_txbytes = d.txbytes;
  }
  return d;
}
}
