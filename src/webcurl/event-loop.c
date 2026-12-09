// SPDX-License-Identifier: Apache-2.0
#include "event-loop.h"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
struct webcurl_loop {
 int epoll_fd;
 int wake_fd;
};
webcurl_loop *webcurl_loop_create(void) {
 webcurl_loop *loop = malloc(sizeof(*loop));
 if(!loop) return nullptr;
 loop->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
 loop->wake_fd = -1;
 if(loop->epoll_fd < 0) goto fail;
 loop->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
 if(loop->wake_fd < 0) goto fail;
 struct epoll_event e = {.events = EPOLLIN, .data.u64 = 0};
 if(epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, loop->wake_fd, &e)) goto fail;
 return loop;
fail:
 webcurl_loop_free(loop);
 return nullptr;
}
void webcurl_loop_free(webcurl_loop *loop) {
 if(!loop) return;
 if(loop->wake_fd >= 0) close(loop->wake_fd);
 if(loop->epoll_fd >= 0) close(loop->epoll_fd);
 free(loop);
}
int wc_borrow_poll(const webcurl_loop *loop) { return loop->epoll_fd; }
static webcurl_result update(webcurl_loop *loop, int op, int fd, uint64_t token, uint32_t interest) {
 struct epoll_event event = {};
 if(op != EPOLL_CTL_DEL) {
  event.data.u64 = token;
  if(interest & wc_readable) event.events |= EPOLLIN;
  if(interest & wc_writable) event.events |= EPOLLOUT;
  event.events |= EPOLLRDHUP;
 }
 return epoll_ctl(loop->epoll_fd, op, fd, &event) == 0 ? wc_ok : wc_io_error;
}
webcurl_result webcurl_loop_add(webcurl_loop *loop, int fd, uint64_t token, uint32_t interest) { return update(loop, EPOLL_CTL_ADD, fd, token, interest); }
webcurl_result webcurl_loop_modify(webcurl_loop *loop, int fd, uint64_t token, uint32_t interest) { return update(loop, EPOLL_CTL_MOD, fd, token, interest); }
webcurl_result webcurl_loop_remove(webcurl_loop *loop, int fd) { return update(loop, EPOLL_CTL_DEL, fd, 0, 0); }
webcurl_result webcurl_loop_wake(webcurl_loop *loop) {
 const uint64_t one = 1;
 ssize_t n;
 do { n = write(loop->wake_fd, &one, sizeof(one)); } while(n < 0 && errno == EINTR);
 return n == (ssize_t)sizeof(one) || (n < 0 && errno == EAGAIN) ? wc_ok : wc_io_error;
}
webcurl_result webcurl_loop_wait(webcurl_loop *loop, webcurl_event *out, size_t cap, size_t *count, int64_t deadline) {
 *count = 0;
 struct epoll_event events[128];
 int capacity = (int)(cap > 128 ? 128 : cap);
 for(;;) {
  int64_t now = webcurl_now_ms();
  if(now < 0) return wc_io_error;
  int64_t remaining = deadline < 0 ? INT64_MAX : deadline <= now ? 0 : deadline - now;
  int timeout = deadline < 0 ? -1 : remaining > INT_MAX ? INT_MAX : (int)remaining;
  int n = epoll_wait(loop->epoll_fd, events, capacity, timeout);
  if(n < 0) {
   if(errno == EINTR) continue;
   return wc_io_error;
  }
  if(!n) {
   if(deadline >= 0 && webcurl_now_ms() >= deadline) return wc_timeout;
   continue;
  }
  for(int i = 0; i < n; ++i) {
   uint64_t token = events[i].data.u64;
   uint32_t flags = 0;
   if(!token) {
    uint64_t value;
    ssize_t r;
    do { r = read(loop->wake_fd, &value, sizeof(value)); } while(r < 0 && errno == EINTR);
    if(r != (ssize_t)sizeof(value) && !(r < 0 && errno == EAGAIN)) return wc_io_error;
    flags = 16;
   } else {
    if(events[i].events & EPOLLIN) flags |= wc_readable;
    if(events[i].events & EPOLLOUT) flags |= wc_writable;
    if(events[i].events & (EPOLLHUP | EPOLLRDHUP)) flags |= wc_hangup;
    if(events[i].events & EPOLLERR) flags |= wc_error;
   }
   out[(*count)++] = (webcurl_event){token, flags};
  }
  return wc_ok;
 }
}
