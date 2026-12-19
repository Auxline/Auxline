// SPDX-License-Identifier: Apache-2.0
#include "udp.h"
#include <string.h>
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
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
void voice_udp_close(int socket_handle) { close(socket_handle); }
static bool temp_socket_error(int error) { return error == EINTR || error == EAGAIN || error == EWOULDBLOCK || error == ENOBUFS; }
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
