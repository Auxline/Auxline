// SPDX-License-Identifier: Apache-2.0
#include "expiry.h"
#include <stdckdint.h>
uint64_t expires_at(uint64_t dropped_at, int64_t timeout_seconds) {
 uint64_t timeout;
 uint64_t deadline;
 if(timeout_seconds <= 0 || ckd_mul(&timeout, (uint64_t)timeout_seconds, 1000) || ckd_add(&deadline, dropped_at, timeout)) return UINT64_MAX;
 return deadline;
}
static bool expires_before(const sess *left, const sess *right) {
 return left->deadline < right->deadline || (left->deadline == right->deadline && text_compare(left->id, right->id) < 0);
}
static void heap_swap(Registry *registry, size_t i, size_t j) {
 sess *temp = registry->expiries[i];
 registry->expiries[i] = registry->expiries[j];
 registry->expiries[j] = temp;
 registry->expiries[i]->heap_index = i;
 registry->expiries[j]->heap_index = j;
}
static void heap_up(Registry *registry, size_t index) {
 while(index > 0) {
  size_t parent = (index - 1) / 2;
  if(!expires_before(registry->expiries[index], registry->expiries[parent])) break;
  heap_swap(registry, index, parent);
  index = parent;
 }
}
static void heap_down(Registry *registry, size_t index) {
 while(index < registry->expiry_count / 2) {
  size_t child = index * 2 + 1;
  if(child + 1 < registry->expiry_count && expires_before(registry->expiries[child + 1], registry->expiries[child])) ++child;
  if(!expires_before(registry->expiries[child], registry->expiries[index])) break;
  heap_swap(registry, index, child);
  index = child;
 }
}
void expiry_remove(Registry *registry, sess *session) {
 size_t index = session->heap_index;
 if(index == SIZE_MAX) return;
 size_t last = --registry->expiry_count;
 session->heap_index = SIZE_MAX;
 if(index == last) return;
 registry->expiries[index] = registry->expiries[last];
 registry->expiries[index]->heap_index = index;
 if(index > 0 && expires_before(registry->expiries[index], registry->expiries[(index - 1) / 2])) heap_up(registry, index);
 else heap_down(registry, index);
}
void expiry_insert(Registry *registry, sess *session) {
 size_t index = registry->expiry_count++;
 session->heap_index = index;
 registry->expiries[index] = session;
 heap_up(registry, index);
}
