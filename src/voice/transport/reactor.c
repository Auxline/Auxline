// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include <stddefer.h>
#include "reactor.h"
#include "transport-state.h"
#include <errno.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
static once_flag reactor_once = ONCE_FLAG_INIT;
static mtx_t reactor_mutex;
static VoiceTransport *reactor_pending;
static int reactor_epoll = -1;
static int reactor_wake = -1;
static bool reactor_ready;
static bool reactor_failed;
static thread_local bool on_voice_reactor;
bool on_reactor_thread(void) { return on_voice_reactor; }
static bool reactor_open(VoiceTransport *transport) {
 if(!voice_poll_open(transport)) return false;
 struct epoll_event event = {.events = EPOLLIN, .data.ptr = transport};
 return epoll_ctl(reactor_epoll, EPOLL_CTL_ADD, transport->reactor_poll_fd, &event) == 0;
}
static void reactor_close(VoiceTransport *transport) {
 if(transport->reactor_poll_fd >= 0) (void)epoll_ctl(reactor_epoll, EPOLL_CTL_DEL, transport->reactor_poll_fd, nullptr);
 transport->reactor_poll_fd = -1;
 voice_poll_close(transport);
}
typedef struct {
 VoiceTransport *transport;
 int64_t due_ns;
} reactorslot;
static int reactor_main(void *) {
 on_voice_reactor = true;
 reactorslot *active = nullptr;
 size_t count = 0, capacity = 0;
 for(;;) {
  mtx_lock(&reactor_mutex);
  VoiceTransport *pending = reactor_pending;
  reactor_pending = nullptr;
  mtx_unlock(&reactor_mutex);
  while(pending) {
   VoiceTransport *transport = pending;
   pending = pending->reactor_next;
   if(atomic_load_explicit(&transport->stop_requested, memory_order_acquire)) {
    reactor_close(transport);
    continue;
   }
   if(count == capacity) {
    reactorslot *slots = grow_array(active, &capacity, count + 1U, 16, SIZE_MAX, sizeof(*active));
    if(!slots) {
     transport->last_failure = retry_service_error;
     reactor_close(transport);
     continue;
    }
    active = slots;
   }
   if(!reactor_open(transport)) {
    reactor_close(transport);
    continue;
   }
   transport->reactor_index = count;
   active[count++] = (reactorslot){.transport = transport};
  }
  int64_t earliest = INT64_MAX;
  const int64_t now = monotonic_ns();
  for(size_t i = 0; i < count;) {
   reactorslot *slot = &active[i];
   VoiceTransport *transport = slot->transport;
   if(now >= slot->due_ns || atomic_load_explicit(&transport->stop_requested, memory_order_acquire)) {
    if(!voice_poll_step(transport)) {
     if(i != --count) {
      *slot = active[count];
      slot->transport->reactor_index = i;
     }
     reactor_close(transport);
     continue;
    }
    slot->due_ns = transport->reactor_due_ns;
   }
   if(slot->due_ns < earliest) earliest = slot->due_ns;
   ++i;
  }
  if(!count) {
   free(active);
   active = nullptr;
   capacity = 0;
  }
  const int64_t remain = earliest == INT64_MAX ? -1 : earliest - monotonic_ns();
  const int timeout = earliest == INT64_MAX ? -1 : remain <= 0 ? 0 : (int)((remain + INT64_C(999'999)) / INT64_C(1'000'000));
  struct epoll_event events[128];
  const int n = epoll_wait(reactor_epoll, events, (int)_Countof(events), timeout);
  if(n < 0) {
   if(errno == EINTR) continue;
   mtx_lock(&reactor_mutex);
   reactor_failed = true;
   pending = reactor_pending;
   reactor_pending = nullptr;
   close(reactor_wake);
   mtx_unlock(&reactor_mutex);
   while(count) {
    VoiceTransport *transport = active[--count].transport;
    transport->last_failure = retry_service_error;
    reactor_close(transport);
   }
   while(pending) {
    VoiceTransport *transport = pending;
    pending = transport->reactor_next;
    transport->last_failure = retry_service_error;
    reactor_close(transport);
   }
   free(active);
   close(reactor_epoll);
   return 1;
  }
  for(int i = 0; i < n; ++i) {
   VoiceTransport *transport = events[i].data.ptr;
   if(transport) {
    transport->reactor_event = true;
    active[transport->reactor_index].due_ns = 0;
   } else {
    uint64_t wakes;
    read(reactor_wake, &wakes, sizeof(wakes));
   }
  }
 }
}
static void reactor_init(void) {
 mtx_init(&reactor_mutex, mtx_plain);
 reactor_epoll = epoll_create1(EPOLL_CLOEXEC);
 reactor_wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
 if(reactor_epoll < 0 || reactor_wake < 0) goto fail;
 struct epoll_event event = {.events = EPOLLIN, .data.ptr = nullptr};
 if(epoll_ctl(reactor_epoll, EPOLL_CTL_ADD, reactor_wake, &event) < 0) goto fail;
 thrd_t worker;
 if(thrd_create(&worker, reactor_main, nullptr) != thrd_success) goto fail;
 thrd_detach(worker);
 reactor_ready = true;
 return;
fail:
 if(reactor_wake >= 0) close(reactor_wake);
 if(reactor_epoll >= 0) close(reactor_epoll);
 mtx_destroy(&reactor_mutex);
}
bool reactor_submit(VoiceTransport *transport) {
 call_once(&reactor_once, reactor_init);
 if(!reactor_ready) return false;
 mtx_lock(&reactor_mutex);
 defer mtx_unlock(&reactor_mutex);
 if(reactor_failed) return false;
 const uint64_t one = 1;
 ssize_t status;
 do { status = write(reactor_wake, &one, sizeof(one)); } while(status < 0 && errno == EINTR);
 if(status != (ssize_t)sizeof(one) && !(status < 0 && errno == EAGAIN)) return false;
 transport->reactor_poll_fd = -1;
 transport->reactor_next = reactor_pending;
 reactor_pending = transport;
 return true;
}
