// SPDX-License-Identifier: Apache-2.0
thread_local int errno;
static char **environ;
static unsigned long *auxv;
#ifdef x86
enum {
 sysread= 0,
 syswrite= 1,
 sysopen= 2,
 sysclose= 3,
 syspoll= 7,
 sysmmap= 9,
 sysprotect= 10,
 sysmunmap= 11,
 sysmadvise= 28,
 sysdup= 32,
 syssignal= 13,
 syssocket= 41,
 sysconnect= 42,
 syssend= 44,
 syssendmany= 307,
 sysrecv= 45,
 sysbind= 49,
 syslisten= 50,
 syssetopt= 54,
 sysgetopt= 55,
 sysexit= 60,
 sysnap= 35,
 sysgetlimit= 97,
 sysmem= 99,
 sysfutex= 202,
 sysaffinity= 204,
 sysquit= 231,
 sysepwait= 232,
 sysepctl= 233,
 syssetlimit= 160,
 sysprctl= 158,
 sysaccept= 288,
 syseventfd= 290,
 sysepnew= 291,
 systmnew= 283,
 systmset= 286,
 syssettid= 218,
 sysrandom= 318
};
static long raw(long n, long a, long b, long c, long d, long e, long f) {
 long r;
 register long r10 asm("r10")= d, r8 asm("r8")= e, r9 asm("r9")= f;
 asm volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
 return r;
}
#else
enum {
 syseventfd= 19,
 sysepnew= 20,
 sysepctl= 21,
 sysepwait= 22,
 sysdup= 23,
 systmnew= 85,
 systmset= 86,
 sysopen= 56,
 sysclose= 57,
 sysread= 63,
 syswrite= 64,
 syspoll= 73,
 sysexit= 93,
 sysquit= 94,
 syssettid= 96,
 sysfutex= 98,
 sysnap= 101,
 sysaffinity= 123,
 syssignal= 134,
 sysgetlimit= 163,
 syssetlimit= 164,
 sysmem= 179,
 syssocket= 198,
 sysbind= 200,
 syslisten= 201,
 sysconnect= 203,
 syssend= 206,
 syssendmany= 269,
 sysrecv= 207,
 syssetopt= 208,
 sysgetopt= 209,
 sysmmap= 222,
 sysmunmap= 215,
 sysprotect= 226,
 sysmadvise= 233,
 sysaccept= 242,
 sysrandom= 278
};
static long raw(long n, long a, long b, long c, long d, long e, long f) {
 register long x8 asm("x8")= n, x0 asm("x0")= a, x1 asm("x1")= b, x2 asm("x2")= c, x3 asm("x3")= d, x4 asm("x4")= e, x5 asm("x5")= f;
 asm volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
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
static void *mapmem(uz n) { return (void *)sys6(sysmmap, 0, n, 3, 0x22, -1, 0); }
nobuiltin void *memset(void *out, int c, uz n) {
 u8 *p= out;
 const u64 w= (u8)c * 0x0101010101010101ULL;
 while(n >= 32) cpy(p, &(u64[4]){w, w, w, w}, 32), p+= 32, n-= 32;
 while(n >= 8) cpy(p, &w, 8), p+= 8, n-= 8;
 while(n) *p++= (u8)c, --n;
 return out;
}
#ifdef x86
#define ends(type) \
 { \
  typedef type piece [[gnu::aligned(1), gnu::may_alias]]; \
  const type first= *(const piece *)from, last= *(const piece *)(from + n - sizeof(type)); \
  *(piece *)to= first; \
  *(piece *)(to + n - sizeof(type))= last; \
 }
typedef long long half simd(16);
typedef long long whole [[gnu::vector_size(32), gnu::aligned(1), gnu::may_alias]];
nobuiltin void *memmove(void *out, const void *in, uz n) {
 char *to= out;
 const char *from= in;
 if(n > 32) {
  const whole first= *(const whole *)from, last= *(const whole *)(from + n - 32);
  if((uz)(to - from) >= n)
   for(uz i= 32; i < n - 32; i+= 32) *(whole *)(to + i)= *(const whole *)(from + i);
  else
   for(uz i= n - 32; i > 32; i-= 32) *(whole *)(to + i - 32)= *(const whole *)(from + i - 32);
  *(whole *)to= first;
  *(whole *)(to + n - 32)= last;
 } else if(n >= 16) ends(half) else if(n >= 8) ends(long long) else if(n >= 4) ends(int) else if(n >= 2) ends(short) else if(n) *to= *from;
 return out;
}
[[gnu::alias("memmove")]] void *memcpy(void *restrict, const void *restrict, uz);
#else
nobuiltin void *memcpy(void *restrict out, const void *restrict in, uz n) {
 u8 *p= out;
 const u8 *q= in;
 while(n >= 32) cpy(p, q, 32), p+= 32, q+= 32, n-= 32;
 while(n >= 8) cpy(p, q, 8), p+= 8, q+= 8, n-= 8;
 while(n) *p++= *q++, --n;
 return out;
}
nobuiltin void *memmove(void *out, const void *in, uz n) {
 u8 *p= out;
 const u8 *q= in;
 if(p < q) return memcpy(out, in, n);
 while(n) --n, p[n]= q[n];
 return out;
}
#endif
nobuiltin int memcmp(const void *a, const void *b, uz n) {
 const u8 *p= a, *q= b;
 while(n >= 8) {
  u64 x, y;
  cpy(&x, p, 8), cpy(&y, q, 8);
  if(x != y) break;
  p+= 8, q+= 8, n-= 8;
 }
 while(n && *p == *q) ++p, ++q, --n;
 return n ? *p - *q : 0;
}
int bcmp(const void *a, const void *b, uz n) { return memcmp(a, b, n); }
static u64 hasbyte(u64 w, u64 c) {
 const u64 x= w ^ c * 0x0101010101010101ULL;
 return (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
}
nobuiltin void *memchr(const void *in, int c, uz n) {
 const u8 *p= in;
 while(n >= 8) {
  u64 w;
  cpy(&w, p, 8);
  const u64 hit= hasbyte(w, (u8)c);
  if(hit) return (void *)(uptr)(p + (__builtin_ctzll(hit) >> 3));
  p+= 8, n-= 8;
 }
 while(n && *p != (u8)c) ++p, --n;
 return n ? (void *)(uptr)p : nullptr;
}
nobuiltin uz strlen(const char *s) {
 const char *p= s;
 for(; (uptr)p & 7; ++p)
  if(!*p) return (uz)(p - s);
 while(1) {
  u64 w;
  cpy(&w, p, 8);
  const u64 hit= hasbyte(w, 0);
  if(hit) return (uz)(p - s) + (uz)(__builtin_ctzll(hit) >> 3);
  p+= 8;
 }
}
char *strchr(const char *s, int c) {
 for(; *s; ++s)
  if(*s == c) return (char *)(uptr)s;
 return c ? nullptr : (char *)(uptr)s;
}
int strcmp(const char *a, const char *b) {
 while(*a && *a == *b) ++a, ++b;
 return (u8)*a - (u8)*b;
}
void *memmem(const void *hay, uz hn, const void *needle, uz nn) {
 const u8 *p= hay, *end= p + hn;
 while(end - p >= (long)nn && (p= memchr(p, *(const u8 *)needle, (uz)(end - p) - nn + 1))) {
  if(!memcmp(p, needle, nn)) return (void *)(uptr)p;
  ++p;
 }
 return nullptr;
}
enum { unit= 65536, large= 255 };
typedef struct span {
 u64 left;
 unsigned next;
 u8 cls;
 bool dirty;
} span;
static struct {
 mutex lock;
 unsigned ready[80], low, high;
 char *base;
 i64 next;
 span spans[1 << 18];
} heap;
static unsigned classof(uz n) {
 const uz m= n > 64 ? (n - 1) >> 4 : 3;
 const unsigned e= m < 16 ? 0 : 60 - (unsigned)__builtin_clzll(m);
 return e * 8 + (unsigned)(m >> e);
}
static uz strideof(unsigned cls) {
 const unsigned e= cls < 16 ? 0 : cls / 8 - 1;
 return (uz)(cls - e * 8 + 1) << (e + 4);
}
static u64 slots(unsigned cls) {
 const uz n= unit / strideof(cls);
 return ~0ULL >> (n < 64 ? 64 - n : 0);
}
static void reach(unsigned top) {
 if(top <= heap.high) return;
 sys3(sysprotect, heap.base + (uz)heap.high * unit, (uz)(top - heap.high) * unit, 3);
 heap.high= top;
}
static unsigned grab(uz n) {
 unsigned at= heap.low;
 for(uz run= 0; run < n; ++at) run= heap.spans[at].cls ? 0 : run + 1;
 if(n == 1) heap.low= at;
 reach(at);
 return at - (unsigned)n;
}
void *malloc(uz n) {
 unsigned at;
 uz off= 0;
 mlock(&heap.lock);
 if(n > unit) {
  const uz count= (n + unit - 1) / unit;
  at= grab(count);
  for(uz i= 0; i < count; ++i) heap.spans[at + i].cls= large;
  heap.spans[at].left= count;
 } else {
  const unsigned cls= classof(n);
  at= heap.ready[cls];
  if(!at) {
   at= heap.ready[cls]= grab(1);
   heap.spans[at].left= slots(cls);
   heap.spans[at].next= 0;
   heap.spans[at].cls= (u8)cls;
  }
  span *s= &heap.spans[at];
  off= (uz)__builtin_ctzll(s->left) * strideof(cls);
  s->left&= s->left - 1;
  if(!s->left) heap.ready[cls]= s->next;
 }
 munlock(&heap.lock);
 return heap.base + (uz)at * unit + off;
}
void free(void *ptr) {
 if(!ptr) return;
 const uz off= (uz)((char *)ptr - heap.base);
 const unsigned at= (unsigned)(off / unit);
 span *s= &heap.spans[at];
 mlock(&heap.lock);
 if(s->cls == large) {
  for(u64 i= 0; i < s->left; ++i) s[i].cls= 0, s[i].dirty= true;
  if(at < heap.low) heap.low= at;
 } else {
  if(!s->left) {
   s->next= heap.ready[s->cls];
   heap.ready[s->cls]= at;
  }
  s->left|= 1ULL << (unsigned)(off % unit) / (unsigned)strideof(s->cls);
  s->dirty= true;
 }
 munlock(&heap.lock);
}
static bool vacant(const span *s, uz page) {
 if(!s->cls || s->cls == large) return !s->cls;
 const uz stride= strideof(s->cls), from= page * 4096 / stride, to= (page * 4096 + 4095) / stride;
 return from > 63 || !(~s->left & slots(s->cls) & ~0ULL << from & ~0ULL >> (to < 63 ? 63 - to : 0));
}
void purge(i64 now) {
 if(now < heap.next) return;
 heap.next= now + 1000;
 mlock(&heap.lock);
 for(unsigned cls= 0; cls < countof(heap.ready); ++cls)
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
  for(uz page= 0; page < (dirty ? 16 : 1); ++page) {
   char *at= heap.base + (uz)i * unit + page * 4096;
   const bool loose= dirty && vacant(s, page);
   if(loose && !from) from= at;
   if(loose || !from) continue;
   sys3(sysmadvise, from, at - from, 4);
   from= nullptr;
   munlock(&heap.lock);
   mlock(&heap.lock);
  }
 }
 while(heap.high > 1 && !(heap.spans[heap.high - 1].cls | heap.spans[heap.high - 1].dirty)) --heap.high;
 munlock(&heap.lock);
}
void *calloc(uz n, uz size) { return memset(malloc(n * size), 0, n * size); }
void *realloc(void *ptr, uz n) {
 if(!ptr) return malloc(n);
 const unsigned at= (unsigned)((uz)((char *)ptr - heap.base) / unit);
 span *s= &heap.spans[at];
 const uz cap= s->cls == large ? s->left * unit : strideof(s->cls);
 if(n <= cap) return ptr;
 if(s->cls == large) {
  mlock(&heap.lock);
  while(s->left * unit < n && !s[s->left].cls) s[s->left++].cls= large;
  reach(at + (unsigned)s->left);
  munlock(&heap.lock);
  if(n <= s->left * unit) return ptr;
 }
 void *next= malloc(n);
 memcpy(next, ptr, cap);
 free(ptr);
 return next;
}
static long futex(_Atomic int *addr, int op, int val, const struct timespec *until) { return sys6(sysfutex, addr, op, val, until, 0, ~0u); }
#ifdef x86
#define relax() __builtin_ia32_pause()
#else
#define relax() asm volatile("yield")
#endif
void mlock(mutex *m) {
 for(int spins= 0; spins < 100; ++spins) {
  int want= 0;
  if(!aload(&m->state, relaxed) && acas(&m->state, &want, 1, seqcst, seqcst)) return;
  relax();
 }
 while(aswap(&m->state, 2, seqcst)) futex(&m->state, 128, 2, nullptr);
}
void munlock(mutex *m) {
 if(aswap(&m->state, 0, seqcst) == 2) futex(&m->state, 129, 1, nullptr);
}
void cndwait(cond *c, mutex *m) {
 const unsigned seq= aload(&c->seq, seqcst);
 munlock(m);
 futex((_Atomic int *)&c->seq, 128, (int)seq, nullptr);
 mlock(m);
}
int cndtill(cond *c, mutex *m, const struct timespec *until) {
 const unsigned seq= aload(&c->seq, seqcst);
 munlock(m);
 const long r= futex((_Atomic int *)&c->seq, 128 | 9 | 256, (int)seq, until);
 mlock(m);
 return r == -110;
}
void cndwake(cond *c) {
 aadd(&c->seq, 1, seqcst);
 futex((_Atomic int *)&c->seq, 129, 1, nullptr);
}
void cndall(cond *c) {
 aadd(&c->seq, 1, seqcst);
 futex((_Atomic int *)&c->seq, 129, 2147483647, nullptr);
}
void doonce(onceflag *once, void (*fn)(void)) {
 int want= 0;
 if(acas(&once->state, &want, 1, seqcst, seqcst)) {
  fn();
  astore(&once->state, 2, seqcst);
  futex(&once->state, 129, 2147483647, nullptr);
  return;
 }
 while(aload(&once->state, seqcst) != 2) futex(&once->state, 128, 1, nullptr);
}
int open(const char *path, int flags, ...) {
 vlist args;
 vstart(args, flags);
 const int mode= vnext(args, int);
 vend(args);
#ifdef x86
 return (int)sys3(sysopen, path, flags, mode);
#else
 return (int)sys4(sysopen, -100, path, flags, mode);
#endif
}
int dup(int fd) { return (int)sys1(sysdup, fd); }
int close(int fd) { return (int)sys1(sysclose, fd); }
iz read(int fd, void *buf, uz n) { return sys3(sysread, fd, buf, n); }
iz write(int fd, const void *buf, uz n) { return sys3(syswrite, fd, buf, n); }
int poll(struct pollfd *fds, unsigned long n, int ms) {
#ifdef x86
 return (int)sys3(syspoll, fds, n, ms);
#else
 const struct timespec until= {ms / 1000, (long)(ms % 1000) * 1000000};
 return (int)sys5(syspoll, fds, n, ms < 0 ? nullptr : &until, 0, 8);
#endif
}
int socket(int family, int type, int proto) { return (int)sys3(syssocket, family, type, proto); }
int bind(int fd, const struct sockaddr *addr, slen n) { return (int)sys3(sysbind, fd, addr, n); }
int listen(int fd, int backlog) { return (int)sys2(syslisten, fd, backlog); }
int accept4(int fd, struct sockaddr *addr, slen *n, int flags) { return (int)sys4(sysaccept, fd, addr, n, flags); }
int connect(int fd, const struct sockaddr *addr, slen n) { return (int)wrap(sys3(sysconnect, fd, addr, n)); }
iz send(int fd, const void *buf, uz n, int flags) { return wrap(sys6(syssend, fd, buf, n, flags, 0, 0)); }
iz recv(int fd, void *buf, uz n, int flags) { return wrap(sys6(sysrecv, fd, buf, n, flags, 0, 0)); }
iz sendto(int fd, const void *buf, uz n, int flags, const void *to, slen size) { return wrap(sys6(syssend, fd, buf, n, flags, to, size)); }
int sendmmsg(int fd, struct mmsghdr *all, unsigned n, int flags) { return (int)wrap(sys4(syssendmany, fd, all, n, flags)); }
iz recvfrom(int fd, void *buf, uz n, int flags, void *from, slen *size) { return wrap(sys6(sysrecv, fd, buf, n, flags, from, size)); }
int setsockopt(int fd, int level, int name, const void *value, slen n) { return (int)sys5(syssetopt, fd, level, name, value, n); }
int getsockopt(int fd, int level, int name, void *value, slen *n) { return (int)sys5(sysgetopt, fd, level, name, value, n); }
int epnew(int flags) { return (int)sys1(sysepnew, flags); }
int epctl(int ep, int op, int fd, struct epev *event) { return (int)sys4(sysepctl, ep, op, fd, event); }
int epwait(int ep, struct epev *events, int max, int ms) {
#ifdef x86
 return (int)sys4(sysepwait, ep, events, max, ms);
#else
 return (int)sys6(sysepwait, ep, events, max, ms, 0, 8);
#endif
}
int tmnew(int clock, int flags) { return (int)sys2(systmnew, clock, flags); }
int tmset(int fd, int flags, const struct itimerspec *next, struct itimerspec *old) { return (int)sys4(systmset, fd, flags, next, old); }
int eventfd(unsigned init, int flags) { return (int)sys2(syseventfd, init, flags); }
void evread(int fd, u64 *value) { read(fd, value, 8); }
void evwrite(int fd, u64 value) { write(fd, &value, 8); }
iz getrandom(void *buf, uz n, unsigned flags) { return sys3(sysrandom, buf, n, flags); }
int getrlimit(int resource, struct rlimit *limit) { return (int)sys2(sysgetlimit, resource, limit); }
int setrlimit(int resource, const struct rlimit *limit) { return (int)sys2(syssetlimit, resource, limit); }
int sysinfo(struct sysinfo *info) { return (int)sys1(sysmem, info); }
int cpusof(int pid, uz size, cpuset *set) {
 memset(set, 0, size);
 return (int)sys3(sysaffinity, pid, size, set);
}
unsigned long getauxval(unsigned long type) {
 for(unsigned long *p= auxv; p[0]; p+= 2)
  if(p[0] == type) return p[1];
 return 0;
}
#ifdef x86
#define clockname "__vdso_clock_gettime"
#else
#define clockname "__kernel_clock_gettime"
#endif
static int (*vdso)(int, struct timespec *);
int clockget(int clock, struct timespec *now) { return vdso(clock, now); }
void tsget(struct timespec *now, int) { clockget(wall, now); }
void nap(const struct timespec *want, struct timespec *) { sys2(sysnap, want, 0); }
#ifdef x86
asm(".globl restorer\nrestorer:\n mov $15, %rax\n syscall\n");
extern void restorer(void);
#endif
void signal(int sig, void (*handler)(int)) {
 struct {
  void (*handler)(int);
  unsigned long flags;
  void (*restorer)(void);
  unsigned long mask[2];
 } action= {handler,
#ifdef x86
            0x14000000,
            restorer,
#else
            0x10000000,
            nullptr,
#endif
            {0, 0}};
 sys4(syssignal, sig, &action, 0, 8);
}
typedef struct thread {
 int tid;
 _Atomic int state;
 int (*fn)(void *);
 void *arg;
 char *map;
 uz maplen;
} thread;
static uz tlsmem;
static void *tlspoint(char *base) {
#ifdef x86
 char *tp= base + tlsmem;
 *(void **)tp= tp;
 return tp;
#else
 return base;
#endif
}
static void threadrun(thread *t) {
 t->fn(t->arg);
 if(aswap(&t->state, 1, seqcst) == 2) {
  sys1(syssettid, 0);
#ifdef x86
  asm volatile("syscall\n mov $60, %%eax\n xor %%edi, %%edi\n syscall" ::"a"(sysmunmap), "D"(t->map), "S"(t->maplen));
#else
  register long x8 asm("x8")= sysmunmap, x0 asm("x0")= (long)t->map, x1 asm("x1")= (long)t->maplen;
  asm volatile("svc 0\n mov x8, #93\n svc 0" ::"r"(x8), "r"(x0), "r"(x1));
#endif
 }
 sys1(sysexit, 0);
}
#ifdef x86
asm(".globl spawn\nspawn:\n push %r12\n push %r13\n mov %rdi, %r12\n mov %rsi, %r13\n mov %rdx, %rsi\n mov %rcx, %r10\n mov %rcx, %rdx\n mov $0x3d0f00, %rdi\n "
    "mov $56, %rax\n syscall\n test %rax, %rax\n jnz 1f\n xor %rbp, %rbp\n mov %r13, %rdi\n call *%r12\n hlt\n1: pop %r13\n pop %r12\n ret\n");
#else
asm(".globl spawn\nspawn:\n stp x19, x20, [sp, #-32]!\n stp x21, x30, [sp, #16]\n mov x19, x0\n mov x20, x1\n mov x21, x3\n mov x0, #0xf00\n movk x0, #0x3d, lsl "
    "#16\n mov x1, x2\n mov x2, x21\n mov x3, x4\n mov x4, x21\n mov x8, #220\n svc 0\n cbnz x0, 1f\n mov x0, x20\n blr x19\n b .\n1: ldp x21, x30, [sp, #16]\n ldp x19, x20, "
    "[sp], #32\n ret\n");
#endif
extern long spawn(void (*)(thread *), thread *, void *, int *, void *);
enum { stacksize= 131072 };
void thnew(thrd *out, int (*fn)(void *), void *arg) {
 const uz maplen= stacksize + tlsmem + 64 + sizeof(thread);
 char *map= mapmem(maplen), *top= map + stacksize;
 thread *t= (thread *)(top + tlsmem + 64);
 *t= (thread){.fn= fn, .arg= arg, .map= map, .maplen= maplen};
 *out= t;
 spawn(threadrun, t, top, &t->tid, tlspoint(top));
}
void thjoin(thrd t, int *) {
 for(int tid; (tid= aload((_Atomic int *)&t->tid, seqcst));) futex((_Atomic int *)&t->tid, 0, tid, nullptr);
 sys2(sysmunmap, t->map, t->maplen);
}
void thfree(thrd t) {
 if(aswap(&t->state, 2, seqcst) == 1) thjoin(t, nullptr);
}
static void vdsoinit(void) {
 const char *head= (const char *)getauxval(33), *base= nullptr, *dyn= nullptr, *strtab= nullptr, *symtab= nullptr;
 const u64 *ph= (const u64 *)(head + *(const u64 *)(head + 32));
 for(int i= *(const u16 *)(head + 56); i; --i, ph+= 7)
  if((u32)*ph == 1) base= head + ph[1] - ph[2];
  else if((u32)*ph == 2) dyn= head + ph[1];
 for(const u64 *d= (const u64 *)dyn; d[0]; d+= 2) {
  if(d[0] == 5) strtab= base + d[1];
  if(d[0] == 6) symtab= base + d[1];
 }
 for(const char *sym= symtab; !vdso && sym < strtab; sym+= 24)
  if(!strcmp(strtab + *(const u32 *)sym, clockname)) vdso= (int (*)(int, struct timespec *))(uptr)(base + *(const u64 *)(sym + 8));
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
  if(*(const u32 *)ph == 7) {
   const uz align= *(const uz *)(ph + 48);
   tlsmem= (*(const uz *)(ph + 40) + align - 1) & ~(align - 1);
  }
 void *tp= tlspoint(mapmem(tlsmem + 64));
#ifdef x86
 sys2(sysprctl, 0x1002, tp);
#else
 asm volatile("msr tpidr_el0, %0" ::"r"(tp));
#endif
 heap.base= (char *)sys6(sysmmap, 0, countof(heap.spans) * unit, 0, 0x4022, -1, 0);
 heap.low= heap.high= 1;
 vdsoinit();
 sys1(sysquit, main());
 __builtin_unreachable();
}
#ifdef x86
asm(".globl _start\n_start:\n xor %rbp, %rbp\n mov %rsp, %rdi\n and $-16, %rsp\n call start\n hlt\n");
#else
asm(".globl _start\n_start:\n mov x0, sp\n bl start\n b .\n");
#endif
static u64 dbits(double x) {
 union {
  double d;
  u64 u;
 } v;
 v.d= x;
 return v.u;
}
static double dfrom(u64 u) {
 union {
  double d;
  u64 u;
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
 const int q= (int)(i64)n & 3;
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
 return (float)(p * dfrom((u64)((int)k + 1023) << 52));
}
float log2f(float x) {
 const u64 b= dbits((double)x);
 int e= (int)(b >> 52 & 0x7ff) - 1023;
 double m= dfrom((b & 0xfffffffffffffULL) | 0x3ff0000000000000ULL);
 if(m > 1.4142135623730951) m*= 0.5, ++e;
 const double t= (m - 1.0) / (m + 1.0);
 const double z= t * t;
 return (float)(e + 2.8853900817779268 * t * (1.0 + z * (1.0 / 3 + z * (0.2 + z * (1.0 / 7 + z * (1.0 / 9 + z * (1.0 / 11)))))));
}
double remainder(double x, double y) { return x - y * __builtin_rint(x / y); }
int pton(int family, const char *src, void *dst) {
 u8 *out= dst;
 if(family == af4) {
  for(int i= 0; i < 4; ++i) {
   if(*src < '0' || *src > '9') return 0;
   for(out[i]= 0; *src >= '0' && *src <= '9'; ++src) out[i]= (u8)(out[i] * 10 + *src - '0');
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
  out[n++]= (u8)(v >> 8), out[n++]= (u8)v;
 }
 if(n < 16) {
  memmove(out + 16 - (n - gap), out + gap, (uz)(n - gap));
  memset(out + gap, 0, (uz)(16 - n));
 }
 return 1;
}
typedef struct anode {
 struct addrinfo info;
 union {
  struct sock4 in;
  struct sock6 in6;
 } addr;
} anode;
static void addaddr(struct addrinfo ***tail, int family, const u8 *ip, unsigned port) {
 anode *node= calloc(1, sizeof(*node));
 node->info.family= family;
 node->info.addr= (struct sockaddr *)&node->addr;
 node->info.len= family == af4 ? sizeof(node->addr.in) : sizeof(node->addr.in6);
 node->addr.in.family= (u16)family;
 node->addr.in.port= htons((u16)port);
 memcpy(family == af4 ? (u8 *)&node->addr.in.addr : node->addr.in6.addr.v, ip, family == af4 ? 4 : 16);
 **tail= &node->info;
 *tail= &node->info.next;
}
void addrfree(struct addrinfo *list) {
 while(list) {
  struct addrinfo *next= list->next;
  free(list);
  list= next;
 }
}
static char *readfile(const char *path, char *buf, uz cap) {
 const int fd= open(path, ordonly);
 const iz n= read(fd, buf, cap - 1);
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
 u8 raw[16];
 for(int kind= af4; kind <= af6; kind+= af6 - af4)
  if((family == afany || family == kind) && pton(kind, ip, raw)) return addaddr(tail, kind, raw, port), true;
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
static const u8 *skipname(const u8 *p) {
 while(*p) {
  if(*p >= 0xc0) return p + 2;
  p+= *p + 1;
 }
 return p + 1;
}
static void dnsask(const char *name, int family, unsigned port, struct addrinfo ***tail, i64 until) {
 char buf[4096], *line= readfile("/etc/resolv.conf", buf, sizeof(buf));
 struct addrinfo *server= nullptr, **at= &server;
 while(*line && !server) {
  char *rest= cutat(&line, "\n");
  if(!strcmp(word(&rest), "nameserver")) literal(word(&rest), afany, 53, &at);
 }
 const int fd= socket(server->family, dgram | socknb | sockexec, 0);
 bool want4= family != af6, want6= family != af4;
 while((want4 || want6) && monoms() < until) {
  for(int type= 1; type <= 28; type+= 27) {
   if(!(type == 1 ? want4 : want6)) continue;
   u8 query[512]= {0, (u8)type, 1, 0, 0, 1}, *q= query + 12;
   for(const char *p= name; *p;) {
    const uz n= strcspn(p, ".");
    *q++= (u8)n, memcpy(q, p, n), q+= n, p+= n + !!p[n];
   }
   memcpy(q, (u8[]){0, 0, (u8)type, 0, 1}, 5);
   sys6(syssend, fd, query, q + 5 - query, 0, server->addr, server->len);
  }
  const i64 again= until - monoms() < 300 ? until : monoms() + 300;
  for(i64 left; (want4 || want6) && (left= again - monoms()) > 0 && poll(&(struct pollfd){.fd= fd, .events= POLLIN}, 1, (int)left) > 0;) {
   u8 answer[2048];
   recv(fd, answer, sizeof(answer), 0);
   bool *want= answer[1] == 1 ? &want4 : &want6;
   if(!*want) continue;
   *want= false;
   const u8 *p= skipname(answer + 12) + 4;
   for(int i= answer[6] << 8 | answer[7]; i; --i) {
    p= skipname(p);
    if(p[1] == answer[1]) addaddr(tail, p[1] == 1 ? af4 : af6, p + 10, port);
    p+= 10 + (p[8] << 8 | p[9]);
   }
  }
 }
 close(fd);
 addrfree(server);
}
struct addrinfo *lookup(const char *host, unsigned port, int family, i64 until) {
 struct addrinfo *head= nullptr, **tail= &head;
 if(!literal(host, family, port, &tail)) hosts(host, family, port, &tail);
 if(!head) dnsask(host, family, port, &tail, until);
 return head;
}
static i32 zone;
static i64 zoneend;
static void tzload(i64 now) {
 const char *tz= nullptr;
 for(char **e= environ; *e; ++e)
  if(!strncmp(*e, "TZ=", 3)) tz= *e + 3;
 char path[256];
 u8 *file= malloc(8192);
 if(tz) snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", tz);
 readfile(tz ? path : "/etc/localtime", (char *)file, 8192);
 zoneend= i64max;
 if(!*file) {
  free(file);
  return;
 }
 const u8 *counts= file + 20;
 const u8 *trans= file + 88 + readbe32(counts + 12) * 5 + readbe32(counts + 16) * 6 + readbe32(counts + 20) + readbe32(counts + 8) * 8 + readbe32(counts + 4) + readbe32(counts);
 const int count= (int)readbe32(trans - 12);
 const u8 *types= trans + count * 8;
 int type= count ? types[0] : 0;
 for(int i= 0; i < count; ++i) {
  i64 at= 0;
  for(int j= 0; j < 8; ++j) at= at << 8 | trans[i * 8 + j];
  if(now < at) {
   zoneend= at;
   break;
  }
  type= types[i];
 }
 zone= (i32)readbe32(types + count + type * 6);
 free(file);
}
struct tm *localt(const stime *now, struct tm *t) {
 if(*now >= zoneend) tzload(*now);
 int secs= (int)((*now + zone) % 86400);
 if(secs < 0) secs+= 86400;
 t->hour= secs / 3600, t->min= secs / 60 % 60, t->sec= secs % 60;
 return t;
}
