// SPDX-License-Identifier: Apache-2.0
#include "platform.h"
#include <limits.h>
#include <time.h>
void socket_close(int fd) {
 if(fd != bad_socket) close(fd);
}
int webcurl_set_option(int fd, int level, int option, int value) { return setsockopt(fd, level, option, &value, sizeof(value)); }
int socket_error(int fd, int *error) {
 socklen_t length = sizeof(*error);
 return getsockopt(fd, SOL_SOCKET, SO_ERROR, error, &length);
}
ssize_t socket_read(int fd, void *data, size_t length) {
 ssize_t n;
 do { n = recv(fd, data, length > SSIZE_MAX ? (size_t)SSIZE_MAX : length, 0); } while(n < 0 && was_interrupted());
 return n;
}
ssize_t socket_write(int fd, const void *data, size_t length) {
 ssize_t n;
 do { n = send(fd, data, length > SSIZE_MAX ? (size_t)SSIZE_MAX : length, MSG_NOSIGNAL); } while(n < 0 && was_interrupted());
 return n;
}
int64_t webcurl_now_ms(void) {
 struct timespec ts;
 if(clock_gettime(CLOCK_MONOTONIC, &ts) || ts.tv_sec < 0 || ts.tv_sec > INT64_MAX / 1000 - 1) return -1;
 return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1'000'000;
}
