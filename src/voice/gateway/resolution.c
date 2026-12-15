// SPDX-License-Identifier: Apache-2.0
#include "resolution.h"
#include <threads.h>
#include <stdatomic.h>
#include <stdlib.h>
static atomic_uint active_resolvers;
struct VoiceResolve {
 atomic_uint references;
 atomic_bool done;
 mtx_t wake_mutex;
 webcurl_loop *loop;
 webcurl_url url;
 webcurl_result result;
 webcurl_address addresses[16];
 size_t count;
};
static void release_reference(VoiceResolve *resolution) {
 if(atomic_fetch_sub_explicit(&resolution->references, 1, memory_order_acq_rel) == 1) {
  mtx_destroy(&resolution->wake_mutex);
  free(resolution);
 }
}
void resolve_release(VoiceResolve *resolution) {
 if(!resolution) return;
 mtx_lock(&resolution->wake_mutex);
 resolution->loop = nullptr;
 mtx_unlock(&resolution->wake_mutex);
 release_reference(resolution);
}
static bool allow_address(const webcurl_url *, const webcurl_address *address) { return address->address.ss_family == AF_INET || address->address.ss_family == AF_INET6; }
static int resolve(void *argument) {
 VoiceResolve *resolution = argument;
 resolution->result = webcurl_url_resolve(&resolution->url, allow_address, resolution->addresses, _Countof(resolution->addresses), &resolution->count);
 atomic_store_explicit(&resolution->done, true, memory_order_release);
 mtx_lock(&resolution->wake_mutex);
 if(resolution->loop) (void)webcurl_loop_wake(resolution->loop);
 mtx_unlock(&resolution->wake_mutex);
 release_reference(resolution);
 atomic_fetch_sub_explicit(&active_resolvers, 1, memory_order_release);
 return 0;
}
VoiceResolve *resolve_start(const webcurl_url *url, webcurl_loop *loop) {
 unsigned count = atomic_load_explicit(&active_resolvers, memory_order_relaxed);
 do {
  if(count >= 128) return nullptr;
 } while(!atomic_compare_exchange_weak_explicit(&active_resolvers, &count, count + 1U, memory_order_acq_rel, memory_order_relaxed));
 VoiceResolve *resolution = calloc(1, sizeof(*resolution));
 if(resolution) {
  mtx_init(&resolution->wake_mutex, mtx_plain);
  resolution->loop = loop;
  atomic_init(&resolution->references, 2);
  atomic_init(&resolution->done, false);
  resolution->url = *url;
  thrd_t thread;
  if(thrd_create(&thread, resolve, resolution) == thrd_success) {
   thrd_detach(thread);
   return resolution;
  }
  mtx_destroy(&resolution->wake_mutex);
 }
 free(resolution);
 atomic_fetch_sub_explicit(&active_resolvers, 1, memory_order_release);
 return nullptr;
}
webcurl_result resolve_poll(const VoiceResolve *resolution, const webcurl_address **addresses, size_t *count) {
 *addresses = nullptr;
 *count = 0;
 if(!atomic_load_explicit(&resolution->done, memory_order_acquire)) return wc_more;
 *addresses = resolution->addresses;
 *count = resolution->count;
 return resolution->result;
}
