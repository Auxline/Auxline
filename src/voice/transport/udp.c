// SPDX-License-Identifier: Apache-2.0
#include "udp.h"
#include <limits.h>
#include <string.h>
typedef struct udp_ipv4_range {
 uint32_t base;
 uint32_t mask;
} udp_ipv4_range;
static constexpr udp_ipv4_range nonglobal_ranges[] = {
{UINT32_C(0x00000000), UINT32_C(0xff000000)}, {UINT32_C(0x0a000000), UINT32_C(0xff000000)}, {UINT32_C(0x64400000), UINT32_C(0xffc00000)},
{UINT32_C(0x7f000000), UINT32_C(0xff000000)}, {UINT32_C(0xa9fe0000), UINT32_C(0xffff0000)}, {UINT32_C(0xac100000), UINT32_C(0xfff00000)},
{UINT32_C(0xc0000000), UINT32_C(0xffffff00)}, {UINT32_C(0xc0000200), UINT32_C(0xffffff00)}, {UINT32_C(0xc0586300), UINT32_C(0xffffff00)},
{UINT32_C(0xc0a80000), UINT32_C(0xffff0000)}, {UINT32_C(0xc6120000), UINT32_C(0xfffe0000)}, {UINT32_C(0xc6336400), UINT32_C(0xffffff00)},
{UINT32_C(0xcb007100), UINT32_C(0xffffff00)}, {UINT32_C(0xe0000000), UINT32_C(0xf0000000)}, {UINT32_C(0xf0000000), UINT32_C(0xf0000000)},
};
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
static bool global_server_ipv4(struct in_addr address) {
 const uint32_t host = ntohl(address.s_addr);
 if(host == INADDR_ANY || host == INADDR_BROADCAST || (host & UINT32_C(0xf0000000)) == UINT32_C(0xe0000000)) return false;
 if(host == UINT32_C(0xc0000009) || host == UINT32_C(0xc000000a)) return true;
 for(size_t i = 0; i < _Countof(nonglobal_ranges); ++i)
  if((host & nonglobal_ranges[i].mask) == nonglobal_ranges[i].base) return false;
 return true;
}
bool ipv4_is_global(const char *host, size_t host_length) {
 if(!host_length || host_length >= 16 || memchr(host, 0, host_length)) return false;
 char host_text[16] = {};
 memcpy(host_text, host, host_length);
 struct in_addr address = {};
 return inet_pton(AF_INET, host_text, &address) == 1 && global_server_ipv4(address);
}
int udp_connect_ipv4(const char *host, size_t host_length, int port) {
 if(!ipv4_is_global(host, host_length)) return voice_bad_udp;
 char host_text[16] = {};
 memcpy(host_text, host, host_length);
 struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
 if(inet_pton(AF_INET, host_text, &address.sin_addr) != 1) return voice_bad_udp;
 const int socket_handle = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_UDP);
 if(socket_handle < 0) return voice_bad_udp;
 if(!connect(socket_handle, (const struct sockaddr *)&address, (socklen_t)sizeof(address))) return socket_handle;
 close(socket_handle);
 return voice_bad_udp;
}
void voice_udp_close(int socket_handle) {
 if(socket_handle != voice_bad_udp) close(socket_handle);
}
static bool temp_socket_error(int error) { return error == EAGAIN || error == EWOULDBLOCK || error == ENOBUFS; }
udp_send_result udp_send_datagram(int socket_handle, const uint8_t *packet, size_t packet_length) {
 if(socket_handle == voice_bad_udp || packet_length > 65507) return send_fatal_error;
 for(unsigned attempt = 0; attempt < 4; ++attempt) {
  const ssize_t written = send(socket_handle, packet, packet_length, MSG_DONTWAIT | MSG_NOSIGNAL);
  if(written >= 0) return (size_t)written == packet_length ? udp_send_sent : send_fatal_error;
  const int error = errno;
  if(error == EINTR) continue;
  return temp_socket_error(error) ? send_temp_error : send_fatal_error;
 }
 return send_temp_error;
}
udp_recv_result udp_recv_datagram(int socket_handle, uint8_t *buffer, size_t capacity, size_t *recv_length) {
 *recv_length = 0;
 if(socket_handle == voice_bad_udp || !capacity) return recv_fatal_error;
 const ssize_t received = recv(socket_handle, buffer, capacity, MSG_DONTWAIT);
 if(received < 0) {
  if(errno == EINTR) return recv_interrupted;
  if(temp_socket_error(errno)) return recv_would_block;
  return recv_fatal_error;
 }
 *recv_length = (size_t)received;
 return udp_recv_data;
}
bool send_budget_retry(udp_budget *budget, udp_send_result result) {
 if(result == udp_send_sent) {
  send_budget_reset(budget);
  return false;
 }
 if(result == send_fatal_error) return true;
 if(budget->failures_in_row < UINT_MAX) ++budget->failures_in_row;
 return budget->failures_in_row >= 5;
}
void send_budget_reset(udp_budget *budget) { budget->failures_in_row = 0; }
