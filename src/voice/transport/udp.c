// SPDX-License-Identifier: Apache-2.0
#include "udp.h"
#include "timing.h"
#include <string.h>
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
void keepalive_start(pingtimer *schedule, int64_t now_ns) {
 schedule->active = true;
 schedule->next_due_ns = now_ns + INT64_C(5'000'000'000);
}
void keepalive_reset(pingtimer *schedule) {
 schedule->active = false;
 schedule->next_due_ns = 0;
}
bool keepalive_left(const pingtimer *schedule, int64_t now_ns, int64_t *remaining_ns) {
 if(!schedule->active) return false;
 *remaining_ns = time_diff_sat(schedule->next_due_ns, now_ns);
 return true;
}
bool next_keepalive(pingtimer *schedule, int64_t now_ns, uint8_t packet[keepalive_size]) {
 if(!schedule->active || now_ns < schedule->next_due_ns) return false;
 memset(packet, 0, keepalive_size);
 const uint32_t counter = schedule->counter++;
 packet[0] = (uint8_t)counter;
 packet[1] = (uint8_t)(counter >> 8);
 packet[2] = (uint8_t)(counter >> 16);
 packet[3] = (uint8_t)(counter >> 24);
 schedule->next_due_ns = now_ns + INT64_C(5'000'000'000);
 return true;
}
int64_t voice_idle_ns(int64_t now_ns, int64_t normal_by_ns, bool haspingleft, int64_t pingleft) {
 int64_t remaining_ns = time_diff_sat(normal_by_ns, now_ns);
 if(haspingleft && pingleft < remaining_ns) remaining_ns = pingleft;
 return remaining_ns;
}
int udp_connect_ipv4(const char *host, size_t host_length, int port) {
 char host_text[16] = {};
 if(host_length >= sizeof(host_text)) return voice_bad_udp;
 memcpy(host_text, host, host_length);
 struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
 if(inet_pton(AF_INET, host_text, &address.sin_addr) != 1) return voice_bad_udp;
 const int socket_handle = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_UDP);
 if(socket_handle < 0) return voice_bad_udp;
 if(!connect(socket_handle, (const struct sockaddr *)&address, (socklen_t)sizeof(address))) return socket_handle;
 close(socket_handle);
 return voice_bad_udp;
}
static bool temp_socket_error(int error) { return error == EINTR || error == EAGAIN || error == ENOBUFS; }
udp_send_result udp_send_datagram(int socket_handle, const uint8_t *packet, size_t packet_length) {
 if(send(socket_handle, packet, packet_length, MSG_DONTWAIT | MSG_NOSIGNAL) >= 0) return udp_send_sent;
 return temp_socket_error(errno) ? send_temp_error : send_fatal_error;
}
udp_recv_result udp_recv_datagram(int socket_handle, uint8_t *buffer, size_t capacity, size_t *recv_length) {
 const ssize_t received = recv(socket_handle, buffer, capacity, MSG_DONTWAIT);
 if(received < 0) return temp_socket_error(errno) ? recv_would_block : recv_fatal_error;
 *recv_length = (size_t)received;
 return udp_recv_data;
}
bool send_budget_retry(udp_budget *budget, udp_send_result result) {
 if(result == udp_send_sent) {
  send_budget_reset(budget);
  return false;
 }
 if(result == send_fatal_error) return true;
 return ++budget->failures_in_row >= 5;
}
void send_budget_reset(udp_budget *budget) { budget->failures_in_row = 0; }
