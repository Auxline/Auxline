// SPDX-License-Identifier: Apache-2.0
#include <string.h>
#ifdef __x86_64__
#define ends(type) \
 { \
  typedef type piece [[gnu::aligned(1), gnu::may_alias]]; \
  const type first = *(const piece *)from, last = *(const piece *)(from + n - sizeof(type)); \
  *(piece *)to = first; \
  *(piece *)(to + n - sizeof(type)) = last; \
 }
typedef long long half [[gnu::vector_size(16)]];
typedef long long whole [[gnu::vector_size(32), gnu::aligned(1), gnu::may_alias]];
[[clang::no_builtin]] void *memmove(void *out, const void *in, size_t n) {
 char *to = out;
 const char *from = in;
 if(n > 32) {
  const whole first = *(const whole *)from, last = *(const whole *)(from + n - 32);
  if((size_t)(to - from) >= n)
   for(size_t i = 32; i < n - 32; i += 32) *(whole *)(to + i) = *(const whole *)(from + i);
  else
   for(size_t i = n - 32; i > 32; i -= 32) *(whole *)(to + i - 32) = *(const whole *)(from + i - 32);
  *(whole *)to = first;
  *(whole *)(to + n - 32) = last;
 } else if(n >= 16) ends(half) else if(n >= 8) ends(long long) else if(n >= 4) ends(int) else if(n >= 2) ends(short) else if(n) *to = *from;
 return out;
}
[[gnu::alias("memmove")]] void *memcpy(void *restrict, const void *restrict, size_t);
#endif
