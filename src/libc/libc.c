// SPDX-License-Identifier: Apache-2.0
#include "libc.h"
#include "ascii.h"
#include "bytes.h"
#include "clock.h"
#include <stdatomic.h>
thread_local int errno;
static char **environ;
static unsigned long *auxv;
#ifdef __x86_64__
enum {
 sys_read= 0,
 sys_write= 1,
 sys_open= 2,
 sys_close= 3,
 sys_poll= 7,
 sys_mmap= 9,
 sys_mprotect= 10,
 sys_munmap= 11,
 sys_madvise= 28,
 sys_dup= 32,
 sys_sigaction= 13,
 sys_socket= 41,
 sys_connect= 42,
 sys_sendto= 44,
 sys_sendmmsg= 307,
 sys_recvfrom= 45,
 sys_bind= 49,
 sys_listen= 50,
 sys_setsockopt= 54,
 sys_getsockopt= 55,
 sys_exit= 60,
 sys_nanosleep= 35,
 sys_getrlimit= 97,
 sys_sysinfo= 99,
 sys_futex= 202,
 sys_affinity= 204,
 sys_exit_group= 231,
 sys_epoll_wait= 232,
 sys_epoll_ctl= 233,
 sys_setrlimit= 160,
 sys_arch_prctl= 158,
 sys_accept4= 288,
 sys_eventfd= 290,
 sys_epoll_create= 291,
 sys_timer_create= 283,
 sys_timer_set= 286,
 sys_set_tid= 218,
 sys_getrandom= 318
};
static long raw(long n, long a, long b, long c, long d, long e, long f) {
 long r;
 register long r10 __asm__("r10")= d, r8 __asm__("r8")= e, r9 __asm__("r9")= f;
 __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
 return r;
}
#else
enum {
 sys_eventfd= 19,
 sys_epoll_create= 20,
 sys_epoll_ctl= 21,
 sys_epoll_wait= 22,
 sys_dup= 23,
 sys_timer_create= 85,
 sys_timer_set= 86,
 sys_open= 56,
 sys_close= 57,
 sys_read= 63,
 sys_write= 64,
 sys_poll= 73,
 sys_exit= 93,
 sys_exit_group= 94,
 sys_set_tid= 96,
 sys_futex= 98,
 sys_nanosleep= 101,
 sys_affinity= 123,
 sys_sigaction= 134,
 sys_getrlimit= 163,
 sys_setrlimit= 164,
 sys_sysinfo= 179,
 sys_socket= 198,
 sys_bind= 200,
 sys_listen= 201,
 sys_connect= 203,
 sys_sendto= 206,
 sys_sendmmsg= 269,
 sys_recvfrom= 207,
 sys_setsockopt= 208,
 sys_getsockopt= 209,
 sys_mmap= 222,
 sys_munmap= 215,
 sys_mprotect= 226,
 sys_madvise= 233,
 sys_accept4= 242,
 sys_getrandom= 278
};
static long raw(long n, long a, long b, long c, long d, long e, long f) {
 register long x8 __asm__("x8")= n, x0 __asm__("x0")= a, x1 __asm__("x1")= b, x2 __asm__("x2")= c, x3 __asm__("x3")= d, x4 __asm__("x4")= e, x5 __asm__("x5")= f;
 __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
 return x0;
}
#endif
#define sys1(n, a) raw(n, (long)(a), 0, 0, 0, 0, 0)
#define sys2(n, a, b) raw(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define sys3(n, a, b, c) raw(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define sys4(n, a, b, c, d) raw(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0)
#define sys5(n, a, b, c, d, e) raw(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), 0)
#define sys6(n, a, b, c, d, e, f) raw(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))
static long wrap(long r) {
 if(r < 0 && r > -4096) errno= (int)-r, r= -1;
 return r;
}
static void *mapmem(size_t n) { return (void *)sys6(sys_mmap, 0, n, 3, 0x22, -1, 0); }
[[clang::no_builtin]] void *memset(void *out, int c, size_t n) {
 uint8_t *p= out;
 const uint64_t w= (uint8_t)c * 0x0101010101010101ULL;
 while(n >= 32) __builtin_memcpy(p, &(uint64_t[4]){w, w, w, w}, 32), p+= 32, n-= 32;
 while(n >= 8) __builtin_memcpy(p, &w, 8), p+= 8, n-= 8;
 while(n) *p++= (uint8_t)c, --n;
 return out;
}
#ifdef __x86_64__
#define ends(type) \
 { \
  typedef type piece [[gnu::aligned(1), gnu::may_alias]]; \
  const type first= *(const piece *)from, last= *(const piece *)(from + n - sizeof(type)); \
  *(piece *)to= first; \
  *(piece *)(to + n - sizeof(type))= last; \
 }
typedef long long half [[gnu::vector_size(16)]];
typedef long long whole [[gnu::vector_size(32), gnu::aligned(1), gnu::may_alias]];
[[clang::no_builtin]] void *memmove(void *out, const void *in, size_t n) {
 char *to= out;
 const char *from= in;
 if(n > 32) {
  const whole first= *(const whole *)from, last= *(const whole *)(from + n - 32);
  if((size_t)(to - from) >= n)
   for(size_t i= 32; i < n - 32; i+= 32) *(whole *)(to + i)= *(const whole *)(from + i);
  else
   for(size_t i= n - 32; i > 32; i-= 32) *(whole *)(to + i - 32)= *(const whole *)(from + i - 32);
  *(whole *)to= first;
  *(whole *)(to + n - 32)= last;
 } else if(n >= 16) ends(half) else if(n >= 8) ends(long long) else if(n >= 4) ends(int) else if(n >= 2) ends(short) else if(n) *to= *from;
 return out;
}
[[gnu::alias("memmove")]] void *memcpy(void *restrict, const void *restrict, size_t);
#else
[[clang::no_builtin]] void *memcpy(void *restrict out, const void *restrict in, size_t n) {
 uint8_t *p= out;
 const uint8_t *q= in;
 while(n >= 32) __builtin_memcpy(p, q, 32), p+= 32, q+= 32, n-= 32;
 while(n >= 8) __builtin_memcpy(p, q, 8), p+= 8, q+= 8, n-= 8;
 while(n) *p++= *q++, --n;
 return out;
}
[[clang::no_builtin]] void *memmove(void *out, const void *in, size_t n) {
 uint8_t *p= out;
 const uint8_t *q= in;
 if(p < q) return memcpy(out, in, n);
 while(n) --n, p[n]= q[n];
 return out;
}
#endif
[[clang::no_builtin]] int memcmp(const void *a, const void *b, size_t n) {
 const uint8_t *p= a, *q= b;
 while(n >= 8) {
  uint64_t x, y;
  __builtin_memcpy(&x, p, 8), __builtin_memcpy(&y, q, 8);
  if(x != y) break;
  p+= 8, q+= 8, n-= 8;
 }
 while(n && *p == *q) ++p, ++q, --n;
 return n ? *p - *q : 0;
}
int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
static uint64_t hasbyte(uint64_t w, uint64_t c) {
 const uint64_t x= w ^ c * 0x0101010101010101ULL;
 return (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
}
[[clang::no_builtin]] void *memchr(const void *in, int c, size_t n) {
 const uint8_t *p= in;
 while(n >= 8) {
  uint64_t w;
  __builtin_memcpy(&w, p, 8);
  const uint64_t hit= hasbyte(w, (uint8_t)c);
  if(hit) return (void *)(uintptr_t)(p + (__builtin_ctzll(hit) >> 3));
  p+= 8, n-= 8;
 }
 while(n && *p != (uint8_t)c) ++p, --n;
 return n ? (void *)(uintptr_t)p : nullptr;
}
[[clang::no_builtin]] size_t strlen(const char *s) {
 const char *p= s;
 for(; (uintptr_t)p & 7; ++p)
  if(!*p) return (size_t)(p - s);
 while(1) {
  uint64_t w;
  __builtin_memcpy(&w, p, 8);
  const uint64_t hit= hasbyte(w, 0);
  if(hit) return (size_t)(p - s) + (size_t)(__builtin_ctzll(hit) >> 3);
  p+= 8;
 }
}
char *strchr(const char *s, int c) {
 for(; *s; ++s)
  if(*s == c) return (char *)(uintptr_t)s;
 return c ? nullptr : (char *)(uintptr_t)s;
}
int strcmp(const char *a, const char *b) {
 while(*a && *a == *b) ++a, ++b;
 return (uint8_t)*a - (uint8_t)*b;
}
void *memmem(const void *hay, size_t hn, const void *needle, size_t nn) {
 const uint8_t *p= hay, *end= p + hn;
 while(end - p >= (long)nn && (p= memchr(p, *(const uint8_t *)needle, (size_t)(end - p) - nn + 1))) {
  if(!memcmp(p, needle, nn)) return (void *)(uintptr_t)p;
  ++p;
 }
 return nullptr;
}
enum { unit= 65536, large= 255 };
typedef struct span {
 uint64_t left;
 unsigned next;
 uint8_t cls;
 bool dirty;
} span;
static struct {
 mtx_t lock;
 unsigned ready[80], low, high;
 char *base;
 int64_t next;
 span spans[1 << 18];
} heap;
static unsigned classof(size_t n) {
 const size_t m= n > 64 ? (n - 1) >> 4 : 3;
 const unsigned e= m < 16 ? 0 : 60 - (unsigned)__builtin_clzll(m);
 return e * 8 + (unsigned)(m >> e);
}
static size_t strideof(unsigned cls) {
 const unsigned e= cls < 16 ? 0 : cls / 8 - 1;
 return (size_t)(cls - e * 8 + 1) << (e + 4);
}
static uint64_t slots(unsigned cls) {
 const size_t n= unit / strideof(cls);
 return ~0ULL >> (n < 64 ? 64 - n : 0);
}
static void reach(unsigned top) {
 if(top <= heap.high) return;
 sys3(sys_mprotect, heap.base + (size_t)heap.high * unit, (size_t)(top - heap.high) * unit, 3);
 heap.high= top;
}
static unsigned grab(size_t n) {
 unsigned at= heap.low;
 for(size_t run= 0; run < n; ++at) run= heap.spans[at].cls ? 0 : run + 1;
 if(n == 1) heap.low= at;
 reach(at);
 return at - (unsigned)n;
}
void *malloc(size_t n) {
 unsigned at;
 size_t off= 0;
 mtx_lock(&heap.lock);
 if(n > unit) {
  const size_t count= (n + unit - 1) / unit;
  at= grab(count);
  for(size_t i= 0; i < count; ++i) heap.spans[at + i].cls= large;
  heap.spans[at].left= count;
 } else {
  const unsigned cls= classof(n);
  at= heap.ready[cls];
  if(!at) {
   at= heap.ready[cls]= grab(1);
   heap.spans[at].left= slots(cls);
   heap.spans[at].next= 0;
   heap.spans[at].cls= (uint8_t)cls;
  }
  span *s= &heap.spans[at];
  off= (size_t)__builtin_ctzll(s->left) * strideof(cls);
  s->left&= s->left - 1;
  if(!s->left) heap.ready[cls]= s->next;
 }
 mtx_unlock(&heap.lock);
 return heap.base + (size_t)at * unit + off;
}
void free(void *ptr) {
 if(!ptr) return;
 const size_t off= (size_t)((char *)ptr - heap.base);
 const unsigned at= (unsigned)(off / unit);
 span *s= &heap.spans[at];
 mtx_lock(&heap.lock);
 if(s->cls == large) {
  for(uint64_t i= 0; i < s->left; ++i) s[i].cls= 0, s[i].dirty= true;
  if(at < heap.low) heap.low= at;
 } else {
  if(!s->left) {
   s->next= heap.ready[s->cls];
   heap.ready[s->cls]= at;
  }
  s->left|= 1ULL << (unsigned)(off % unit) / (unsigned)strideof(s->cls);
  s->dirty= true;
 }
 mtx_unlock(&heap.lock);
}
static bool vacant(const span *s, size_t page) {
 if(!s->cls || s->cls == large) return !s->cls;
 const size_t stride= strideof(s->cls), from= page * 4096 / stride, to= (page * 4096 + 4095) / stride;
 return from > 63 || !(~s->left & slots(s->cls) & ~0ULL << from & ~0ULL >> (to < 63 ? 63 - to : 0));
}
void purge(int64_t now) {
 if(now < heap.next) return;
 heap.next= now + 1000;
 mtx_lock(&heap.lock);
 for(unsigned cls= 0; cls < _Countof(heap.ready); ++cls)
  for(unsigned *at= &heap.ready[cls]; *at;) {
   span *s= &heap.spans[*at];
   if(s->left == slots(cls)) {
    if(*at < heap.low) heap.low= *at;
    s->cls= 0;
    *at= s->next;
   } else at= &s->next;
  }
 char *from= nullptr;
 for(unsigned i= 1; i <= heap.high; ++i) {
  span *s= &heap.spans[i];
  const bool dirty= s->dirty;
  s->dirty= false;
  for(size_t page= 0; page < (dirty ? 16 : 1); ++page) {
   char *at= heap.base + (size_t)i * unit + page * 4096;
   const bool loose= dirty && vacant(s, page);
   if(loose && !from) from= at;
   if(loose || !from) continue;
   sys3(sys_madvise, from, at - from, 4);
   from= nullptr;
   mtx_unlock(&heap.lock);
   mtx_lock(&heap.lock);
  }
 }
 while(heap.high > 1 && !(heap.spans[heap.high - 1].cls | heap.spans[heap.high - 1].dirty)) --heap.high;
 mtx_unlock(&heap.lock);
}
void *calloc(size_t n, size_t size) { return memset(malloc(n * size), 0, n * size); }
void *realloc(void *ptr, size_t n) {
 if(!ptr) return malloc(n);
 const unsigned at= (unsigned)((size_t)((char *)ptr - heap.base) / unit);
 span *s= &heap.spans[at];
 const size_t cap= s->cls == large ? s->left * unit : strideof(s->cls);
 if(n <= cap) return ptr;
 if(s->cls == large) {
  mtx_lock(&heap.lock);
  while(s->left * unit < n && !s[s->left].cls) s[s->left++].cls= large;
  reach(at + (unsigned)s->left);
  mtx_unlock(&heap.lock);
  if(n <= s->left * unit) return ptr;
 }
 void *next= malloc(n);
 memcpy(next, ptr, cap);
 free(ptr);
 return next;
}
static long futex(_Atomic int *addr, int op, int val, const struct timespec *until) { return sys6(sys_futex, addr, op, val, until, 0, ~0u); }
#ifdef __x86_64__
#define relax() __builtin_ia32_pause()
#else
#define relax() __asm__ volatile("yield")
#endif
void mtx_lock(mtx_t *m) {
 for(int spins= 0; spins < 100; ++spins) {
  int want= 0;
  if(!atomic_load_explicit(&m->state, memory_order_relaxed) && atomic_compare_exchange_strong(&m->state, &want, 1)) return;
  relax();
 }
 while(atomic_exchange(&m->state, 2)) futex(&m->state, 128, 2, nullptr);
}
void mtx_unlock(mtx_t *m) {
 if(atomic_exchange(&m->state, 0) == 2) futex(&m->state, 129, 1, nullptr);
}
void cnd_wait(cnd_t *c, mtx_t *m) {
 const unsigned seq= atomic_load(&c->seq);
 mtx_unlock(m);
 futex((_Atomic int *)&c->seq, 128, (int)seq, nullptr);
 mtx_lock(m);
}
int cnd_timedwait(cnd_t *c, mtx_t *m, const struct timespec *until) {
 const unsigned seq= atomic_load(&c->seq);
 mtx_unlock(m);
 const long r= futex((_Atomic int *)&c->seq, 128 | 9 | 256, (int)seq, until);
 mtx_lock(m);
 return r == -110;
}
void cnd_signal(cnd_t *c) {
 atomic_fetch_add(&c->seq, 1);
 futex((_Atomic int *)&c->seq, 129, 1, nullptr);
}
void cnd_broadcast(cnd_t *c) {
 atomic_fetch_add(&c->seq, 1);
 futex((_Atomic int *)&c->seq, 129, 2147483647, nullptr);
}
void call_once(once_flag *once, void (*fn)(void)) {
 int want= 0;
 if(atomic_compare_exchange_strong(&once->state, &want, 1)) {
  fn();
  atomic_store(&once->state, 2);
  futex(&once->state, 129, 2147483647, nullptr);
  return;
 }
 while(atomic_load(&once->state) != 2) futex(&once->state, 128, 1, nullptr);
}
int open(const char *path, int flags, ...) {
 va_list args;
 va_start(args, flags);
 const int mode= va_arg(args, int);
 va_end(args);
#ifdef __x86_64__
 return (int)sys3(sys_open, path, flags, mode);
#else
 return (int)sys4(sys_open, -100, path, flags, mode);
#endif
}
int dup(int fd) { return (int)sys1(sys_dup, fd); }
int close(int fd) { return (int)sys1(sys_close, fd); }
ssize_t read(int fd, void *buf, size_t n) { return sys3(sys_read, fd, buf, n); }
ssize_t write(int fd, const void *buf, size_t n) { return sys3(sys_write, fd, buf, n); }
int poll(struct pollfd *fds, unsigned long n, int ms) {
#ifdef __x86_64__
 return (int)sys3(sys_poll, fds, n, ms);
#else
 const struct timespec until= {ms / 1000, (long)(ms % 1000) * 1000000};
 return (int)sys5(sys_poll, fds, n, ms < 0 ? nullptr : &until, 0, 8);
#endif
}
int socket(int family, int type, int proto) { return (int)sys3(sys_socket, family, type, proto); }
int bind(int fd, const struct sockaddr *addr, socklen_t n) { return (int)sys3(sys_bind, fd, addr, n); }
int listen(int fd, int backlog) { return (int)sys2(sys_listen, fd, backlog); }
int accept4(int fd, struct sockaddr *addr, socklen_t *n, int flags) { return (int)sys4(sys_accept4, fd, addr, n, flags); }
int connect(int fd, const struct sockaddr *addr, socklen_t n) { return (int)wrap(sys3(sys_connect, fd, addr, n)); }
ssize_t send(int fd, const void *buf, size_t n, int flags) { return wrap(sys6(sys_sendto, fd, buf, n, flags, 0, 0)); }
ssize_t recv(int fd, void *buf, size_t n, int flags) { return wrap(sys6(sys_recvfrom, fd, buf, n, flags, 0, 0)); }
ssize_t sendto(int fd, const void *buf, size_t n, int flags, const void *to, socklen_t size) { return wrap(sys6(sys_sendto, fd, buf, n, flags, to, size)); }
int sendmmsg(int fd, struct mmsghdr *all, unsigned n, int flags) { return (int)wrap(sys4(sys_sendmmsg, fd, all, n, flags)); }
ssize_t recvfrom(int fd, void *buf, size_t n, int flags, void *from, socklen_t *size) { return wrap(sys6(sys_recvfrom, fd, buf, n, flags, from, size)); }
int setsockopt(int fd, int level, int name, const void *value, socklen_t n) { return (int)sys5(sys_setsockopt, fd, level, name, value, n); }
int getsockopt(int fd, int level, int name, void *value, socklen_t *n) { return (int)sys5(sys_getsockopt, fd, level, name, value, n); }
int epoll_create1(int flags) { return (int)sys1(sys_epoll_create, flags); }
int epoll_ctl(int ep, int op, int fd, struct epoll_event *event) { return (int)sys4(sys_epoll_ctl, ep, op, fd, event); }
int epoll_wait(int ep, struct epoll_event *events, int max, int ms) {
#ifdef __x86_64__
 return (int)sys4(sys_epoll_wait, ep, events, max, ms);
#else
 return (int)sys6(sys_epoll_wait, ep, events, max, ms, 0, 8);
#endif
}
int timerfd_create(int clock, int flags) { return (int)sys2(sys_timer_create, clock, flags); }
int timerfd_settime(int fd, int flags, const struct itimerspec *next, struct itimerspec *old) { return (int)sys4(sys_timer_set, fd, flags, next, old); }
int eventfd(unsigned init, int flags) { return (int)sys2(sys_eventfd, init, flags); }
void eventfd_read(int fd, eventfd_t *value) { read(fd, value, 8); }
void eventfd_write(int fd, eventfd_t value) { write(fd, &value, 8); }
ssize_t getrandom(void *buf, size_t n, unsigned flags) { return sys3(sys_getrandom, buf, n, flags); }
int getrlimit(int resource, struct rlimit *limit) { return (int)sys2(sys_getrlimit, resource, limit); }
int setrlimit(int resource, const struct rlimit *limit) { return (int)sys2(sys_setrlimit, resource, limit); }
int sysinfo(struct sysinfo *info) { return (int)sys1(sys_sysinfo, info); }
int sched_getaffinity(int pid, size_t size, cpu_set_t *set) {
 memset(set, 0, size);
 return (int)sys3(sys_affinity, pid, size, set);
}
unsigned long getauxval(unsigned long type) {
 for(unsigned long *p= auxv; p[0]; p+= 2)
  if(p[0] == type) return p[1];
 return 0;
}
#ifdef __x86_64__
#define clockname "__vdso_clock_gettime"
#else
#define clockname "__kernel_clock_gettime"
#endif
static int (*vdso)(int, struct timespec *);
int clock_gettime(int clock, struct timespec *now) { return vdso(clock, now); }
void timespec_get(struct timespec *now, int) { clock_gettime(CLOCK_REALTIME, now); }
void thrd_sleep(const struct timespec *want, struct timespec *) { sys2(sys_nanosleep, want, 0); }
#ifdef __x86_64__
__asm__(".globl restorer\nrestorer:\n mov $15, %rax\n syscall\n");
extern void restorer(void);
#endif
void signal(int sig, void (*handler)(int)) {
 struct {
  void (*handler)(int);
  unsigned long flags;
  void (*restorer)(void);
  unsigned long mask[2];
 } action= {handler,
#ifdef __x86_64__
            0x14000000,
            restorer,
#else
            0x10000000,
            nullptr,
#endif
            {0, 0}};
 sys4(sys_sigaction, sig, &action, 0, 8);
}
typedef struct thread {
 int tid;
 _Atomic int state;
 int (*fn)(void *);
 void *arg;
 char *map;
 size_t maplen;
} thread;
static size_t tlsmem;
static void *tlspoint(char *base) {
#ifdef __x86_64__
 char *tp= base + tlsmem;
 *(void **)tp= tp;
 return tp;
#else
 return base;
#endif
}
static void threadrun(thread *t) {
 t->fn(t->arg);
 if(atomic_exchange(&t->state, 1) == 2) {
  sys1(sys_set_tid, 0);
#ifdef __x86_64__
  __asm__ volatile("syscall\n mov $60, %%eax\n xor %%edi, %%edi\n syscall" ::"a"(sys_munmap), "D"(t->map), "S"(t->maplen));
#else
  register long x8 __asm__("x8")= sys_munmap, x0 __asm__("x0")= (long)t->map, x1 __asm__("x1")= (long)t->maplen;
  __asm__ volatile("svc 0\n mov x8, #93\n svc 0" ::"r"(x8), "r"(x0), "r"(x1));
#endif
 }
 sys1(sys_exit, 0);
}
#ifdef __x86_64__
__asm__(".globl spawn\nspawn:\n push %r12\n push %r13\n mov %rdi, %r12\n mov %rsi, %r13\n mov %rdx, %rsi\n mov %rcx, %r10\n mov %rcx, %rdx\n mov $0x3d0f00, %rdi\n "
        "mov $56, %rax\n syscall\n test %rax, %rax\n jnz 1f\n xor %rbp, %rbp\n mov %r13, %rdi\n call *%r12\n hlt\n1: pop %r13\n pop %r12\n ret\n");
#else
__asm__(".globl spawn\nspawn:\n stp x19, x20, [sp, #-32]!\n stp x21, x30, [sp, #16]\n mov x19, x0\n mov x20, x1\n mov x21, x3\n mov x0, #0xf00\n movk x0, #0x3d, lsl "
        "#16\n mov x1, x2\n mov x2, x21\n mov x3, x4\n mov x4, x21\n mov x8, #220\n svc 0\n cbnz x0, 1f\n mov x0, x20\n blr x19\n b .\n1: ldp x21, x30, [sp, #16]\n ldp x19, x20, "
        "[sp], #32\n ret\n");
#endif
extern long spawn(void (*)(thread *), thread *, void *, int *, void *);
enum { stacksize= 131072 };
void thrd_create(thrd_t *out, int (*fn)(void *), void *arg) {
 const size_t maplen= stacksize + tlsmem + 64 + sizeof(thread);
 char *map= mapmem(maplen), *top= map + stacksize;
 thread *t= (thread *)(top + tlsmem + 64);
 *t= (thread){.fn= fn, .arg= arg, .map= map, .maplen= maplen};
 *out= t;
 spawn(threadrun, t, top, &t->tid, tlspoint(top));
}
void thrd_join(thrd_t t, int *) {
 for(int tid; (tid= atomic_load((_Atomic int *)&t->tid));) futex((_Atomic int *)&t->tid, 0, tid, nullptr);
 sys2(sys_munmap, t->map, t->maplen);
}
void thrd_detach(thrd_t t) {
 if(atomic_exchange(&t->state, 2) == 1) thrd_join(t, nullptr);
}
static void vdsoinit(void) {
 const char *head= (const char *)getauxval(33), *base= nullptr, *dyn= nullptr, *strtab= nullptr, *symtab= nullptr;
 const uint64_t *ph= (const uint64_t *)(head + *(const uint64_t *)(head + 32));
 for(int i= *(const uint16_t *)(head + 56); i; --i, ph+= 7)
  if((uint32_t)*ph == 1) base= head + ph[1] - ph[2];
  else if((uint32_t)*ph == 2) dyn= head + ph[1];
 for(const uint64_t *d= (const uint64_t *)dyn; d[0]; d+= 2) {
  if(d[0] == 5) strtab= base + d[1];
  if(d[0] == 6) symtab= base + d[1];
 }
 for(const char *sym= symtab; !vdso && sym < strtab; sym+= 24)
  if(!strcmp(strtab + *(const uint32_t *)sym, clockname)) vdso= (int (*)(int, struct timespec *))(uintptr_t)(base + *(const uint64_t *)(sym + 8));
}
int main(void);
[[gnu::used]] static void start(long *sp) {
 const long argc= sp[0];
 environ= (char **)(sp + argc + 2);
 unsigned long *p= (unsigned long *)environ;
 while(*p) ++p;
 auxv= p + 1;
 const char *ph= (const char *)getauxval(3);
 const long phnum= (long)getauxval(5);
 for(long i= 0; i < phnum; ++i, ph+= 56)
  if(*(const uint32_t *)ph == 7) {
   const size_t align= *(const size_t *)(ph + 48);
   tlsmem= (*(const size_t *)(ph + 40) + align - 1) & ~(align - 1);
  }
 void *tp= tlspoint(mapmem(tlsmem + 64));
#ifdef __x86_64__
 sys2(sys_arch_prctl, 0x1002, tp);
#else
 __asm__ volatile("msr tpidr_el0, %0" ::"r"(tp));
#endif
 heap.base= (char *)sys6(sys_mmap, 0, _Countof(heap.spans) * unit, 0, 0x4022, -1, 0);
 heap.low= heap.high= 1;
 vdsoinit();
 sys1(sys_exit_group, main());
 __builtin_unreachable();
}
#ifdef __x86_64__
__asm__(".globl _start\n_start:\n xor %rbp, %rbp\n mov %rsp, %rdi\n and $-16, %rsp\n call start\n hlt\n");
#else
__asm__(".globl _start\n_start:\n mov x0, sp\n bl start\n b .\n");
#endif
static uint64_t dbits(double x) {
 union {
  double d;
  uint64_t u;
 } v;
 v.d= x;
 return v.u;
}
static double dfrom(uint64_t u) {
 union {
  double d;
  uint64_t u;
 } v;
 v.u= u;
 return v.d;
}
void sincos(double x, double *so, double *co) {
 double n= x * 0.6366197723675814;
 n= n + 6755399441055744.0 - 6755399441055744.0;
 double a= x - n * 1.5707963267341256;
 double c= -n * 6.077100506303966e-11;
 double s= a + c;
 double b= s - a;
 double lo= (a - (s - b)) + (c - b);
 c= -n * 2.0222662487959506e-21;
 a= s + c;
 b= a - s;
 lo+= (s - (a - b)) + (c - b);
 const double z= a * a;
 const double sr= a + a * z *
                      (-1.6666666666666632e-01 +
                       z * (8.333333333322489e-03 + z * (-1.9841269829857949e-04 + z * (2.7557313707070068e-06 + z * (-2.5050760253406863e-08 + z * 1.5896909952115501e-10)))));
 const double cr=
 1.0 + z * (-0.5 + z * (4.1666666666666602e-02 +
                        z * (-1.388888888887411e-03 + z * (2.480158728947673e-05 + z * (-2.7557314351390663e-07 + z * (2.0875723212981748e-09 - z * 1.1359647557788195e-11))))));
 const int q= (int)(int64_t)n & 3;
 double sv= q & 1 ? cr : sr;
 double cv= q & 1 ? sr : cr;
 if(q & 2) sv= -sv;
 if((q + 1) & 2) cv= -cv;
 *so= sv + lo * cv;
 *co= cv - lo * sv;
}
double sin(double x) {
 double s, c;
 sincos(x, &s, &c);
 return s;
}
double cos(double x) {
 double s, c;
 sincos(x, &s, &c);
 return c;
}
float sinf(float x) {
 double s, c;
 sincos((double)x, &s, &c);
 return (float)s;
}
float cosf(float x) {
 double s, c;
 sincos((double)x, &s, &c);
 return (float)c;
}
float tanf(float x) {
 double s, c;
 sincos((double)x, &s, &c);
 return (float)(s / c);
}
float exp2f(float x) {
 if(x < -150.0f) return 0;
 const double k= (double)x + 6755399441055744.0 - 6755399441055744.0;
 const double f= (double)x - k;
 const double p=
 1.0 + f * (0.6931471805599453 +
            f * (0.2402265069591007 +
                 f * (0.055504108664821576 +
                      f * (0.009618129107628477 + f * (0.0013333558146428441 + f * (0.00015403530393381606 + f * (1.5252733804059838e-05 + f * 1.3215486790144305e-06)))))));
 return (float)(p * dfrom((uint64_t)((int)k + 1023) << 52));
}
float log2f(float x) {
 const uint64_t b= dbits((double)x);
 int e= (int)(b >> 52 & 0x7ff) - 1023;
 double m= dfrom((b & 0xfffffffffffffULL) | 0x3ff0000000000000ULL);
 if(m > 1.4142135623730951) m*= 0.5, ++e;
 const double t= (m - 1.0) / (m + 1.0);
 const double z= t * t;
 return (float)(e + 2.8853900817779268 * t * (1.0 + z * (1.0 / 3 + z * (0.2 + z * (1.0 / 7 + z * (1.0 / 9 + z * (1.0 / 11)))))));
}
double remainder(double x, double y) { return x - y * __builtin_rint(x / y); }
int inet_pton(int family, const char *src, void *dst) {
 uint8_t *out= dst;
 if(family == AF_INET) {
  for(int i= 0; i < 4; ++i) {
   if(*src < '0' || *src > '9') return 0;
   for(out[i]= 0; *src >= '0' && *src <= '9'; ++src) out[i]= (uint8_t)(out[i] * 10 + *src - '0');
   if(*src++ != (i < 3 ? '.' : 0)) return 0;
  }
  return 1;
 }
 if(!strchr(src, ':')) return 0;
 int n= 0, gap= 0;
 memset(out, 0, 16);
 while(n < 16 && (*src == ':' || asciihex((unsigned char)*src) >= 0)) {
  if(*src == ':') {
   if(*++src == ':') gap= n;
   continue;
  }
  unsigned v= 0;
  while(asciihex((unsigned char)*src) >= 0) v= v * 16 + (unsigned)asciihex((unsigned char)*src++);
  out[n++]= (uint8_t)(v >> 8), out[n++]= (uint8_t)v;
 }
 if(n < 16) {
  memmove(out + 16 - (n - gap), out + gap, (size_t)(n - gap));
  memset(out + gap, 0, (size_t)(16 - n));
 }
 return 1;
}
typedef struct anode {
 struct addrinfo info;
 union {
  struct sockaddr_in in;
  struct sockaddr_in6 in6;
 } addr;
} anode;
static void addaddr(struct addrinfo ***tail, int family, const uint8_t *ip, unsigned port) {
 anode *node= calloc(1, sizeof(*node));
 node->info.ai_family= family;
 node->info.ai_addr= (struct sockaddr *)&node->addr;
 node->info.ai_addrlen= family == AF_INET ? sizeof(node->addr.in) : sizeof(node->addr.in6);
 node->addr.in.sin_family= (sa_family_t)family;
 node->addr.in.sin_port= htons((uint16_t)port);
 memcpy(family == AF_INET ? (uint8_t *)&node->addr.in.sin_addr : node->addr.in6.sin6_addr.s6_addr, ip, family == AF_INET ? 4 : 16);
 **tail= &node->info;
 *tail= &node->info.ai_next;
}
void freeaddrinfo(struct addrinfo *list) {
 while(list) {
  struct addrinfo *next= list->ai_next;
  free(list);
  list= next;
 }
}
static char *readfile(const char *path, char *buf, size_t cap) {
 const int fd= open(path, O_RDONLY);
 const ssize_t n= read(fd, buf, cap - 1);
 close(fd);
 buf[n < 0 ? 0 : n]= 0;
 return buf;
}
static char *cutat(char **at, const char *stop) {
 char *text= *at, *end= text + strcspn(text, stop);
 *at= end + !!*end;
 *end= 0;
 return text;
}
static char *word(char **at) {
 *at+= strspn(*at, " \t");
 return cutat(at, " \t");
}
static bool literal(const char *ip, int family, unsigned port, struct addrinfo ***tail) {
 uint8_t raw[16];
 for(int kind= AF_INET; kind <= AF_INET6; kind+= AF_INET6 - AF_INET)
  if((family == AF_UNSPEC || family == kind) && inet_pton(kind, ip, raw)) return addaddr(tail, kind, raw, port), true;
 return false;
}
static void hosts(const char *host, int family, unsigned port, struct addrinfo ***tail) {
 char buf[8192], *at= readfile("/etc/hosts", buf, sizeof(buf));
 while(*at) {
  char *line= cutat(&at, "\n");
  const char *ip= word(&line);
  for(const char *name; *(name= word(&line));)
   if(!strcmp(host, name)) literal(ip, family, port, tail);
 }
}
static const uint8_t *skipname(const uint8_t *p) {
 while(*p) {
  if(*p >= 0xc0) return p + 2;
  p+= *p + 1;
 }
 return p + 1;
}
static void dnsask(const char *name, int family, unsigned port, struct addrinfo ***tail, int64_t until) {
 char buf[4096], *line= readfile("/etc/resolv.conf", buf, sizeof(buf));
 struct addrinfo *server= nullptr, **at= &server;
 while(*line && !server) {
  char *rest= cutat(&line, "\n");
  if(!strcmp(word(&rest), "nameserver")) literal(word(&rest), AF_UNSPEC, 53, &at);
 }
 const int fd= socket(server->ai_family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
 bool want4= family != AF_INET6, want6= family != AF_INET;
 while((want4 || want6) && monoms() < until) {
  for(int type= 1; type <= 28; type+= 27) {
   if(!(type == 1 ? want4 : want6)) continue;
   uint8_t query[512]= {0, (uint8_t)type, 1, 0, 0, 1}, *q= query + 12;
   for(const char *p= name; *p;) {
    const size_t n= strcspn(p, ".");
    *q++= (uint8_t)n, memcpy(q, p, n), q+= n, p+= n + !!p[n];
   }
   memcpy(q, (uint8_t[]){0, 0, (uint8_t)type, 0, 1}, 5);
   sys6(sys_sendto, fd, query, q + 5 - query, 0, server->ai_addr, server->ai_addrlen);
  }
  const int64_t again= until - monoms() < 300 ? until : monoms() + 300;
  for(int64_t left; (want4 || want6) && (left= again - monoms()) > 0 && poll(&(struct pollfd){.fd= fd, .events= POLLIN}, 1, (int)left) > 0;) {
   uint8_t answer[2048];
   recv(fd, answer, sizeof(answer), 0);
   bool *want= answer[1] == 1 ? &want4 : &want6;
   if(!*want) continue;
   *want= false;
   const uint8_t *p= skipname(answer + 12) + 4;
   for(int i= answer[6] << 8 | answer[7]; i; --i) {
    p= skipname(p);
    if(p[1] == answer[1]) addaddr(tail, p[1] == 1 ? AF_INET : AF_INET6, p + 10, port);
    p+= 10 + (p[8] << 8 | p[9]);
   }
  }
 }
 close(fd);
 freeaddrinfo(server);
}
struct addrinfo *resolveaddr(const char *host, unsigned port, int family, int64_t until) {
 struct addrinfo *head= nullptr, **tail= &head;
 if(!literal(host, family, port, &tail)) hosts(host, family, port, &tail);
 if(!head) dnsask(host, family, port, &tail, until);
 return head;
}
static int32_t zone;
static int64_t zoneend;
static void tzload(int64_t now) {
 const char *tz= nullptr;
 for(char **e= environ; *e; ++e)
  if(!strncmp(*e, "TZ=", 3)) tz= *e + 3;
 char path[256];
 uint8_t *file= malloc(8192);
 if(tz) snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", tz);
 readfile(tz ? path : "/etc/localtime", (char *)file, 8192);
 zoneend= INT64_MAX;
 if(!*file) {
  free(file);
  return;
 }
 const uint8_t *counts= file + 20;
 const uint8_t *trans=
 file + 88 + readbe32(counts + 12) * 5 + readbe32(counts + 16) * 6 + readbe32(counts + 20) + readbe32(counts + 8) * 8 + readbe32(counts + 4) + readbe32(counts);
 const int count= (int)readbe32(trans - 12);
 const uint8_t *types= trans + count * 8;
 int type= count ? types[0] : 0;
 for(int i= 0; i < count; ++i) {
  int64_t at= 0;
  for(int j= 0; j < 8; ++j) at= at << 8 | trans[i * 8 + j];
  if(now < at) {
   zoneend= at;
   break;
  }
  type= types[i];
 }
 zone= (int32_t)readbe32(types + count + type * 6);
 free(file);
}
struct tm *localtime_r(const time_t *now, struct tm *t) {
 if(*now >= zoneend) tzload(*now);
 int secs= (int)((*now + zone) % 86400);
 if(secs < 0) secs+= 86400;
 t->tm_hour= secs / 3600, t->tm_min= secs / 60 % 60, t->tm_sec= secs % 60;
 return t;
}
