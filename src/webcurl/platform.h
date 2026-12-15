// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <unistd.h>
int webcurl_set_option(int fd, int level, int option, int value);
int socket_error(int fd, int *error);
ssize_t socket_read(int fd, void *data, size_t length);
ssize_t socket_write(int fd, const void *data, size_t length);
static inline bool was_interrupted(void) { return errno == EINTR; }
static inline bool would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }
