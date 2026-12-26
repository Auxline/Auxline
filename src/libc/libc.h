// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdarg.h>
#include <stdatomic.h>
#include <stdckdint.h>
#include <stddef.h>
#include <stddefer.h>
#include <stdint.h>
#ifdef __x86_64__
#define x86
#endif
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned __int128 u128;
typedef size_t uz;
typedef uintptr_t uptr;
typedef atomic_bool abool;
typedef atomic_uint auint;
typedef atomic_int_fast64_t ai64;
typedef atomic_uint_fast64_t au64;
typedef va_list vlist;
#define i64max INT64_MAX
#define i64min INT64_MIN
#define u32max UINT32_MAX
#define u64max UINT64_MAX
#define uzmax SIZE_MAX
#define vstart va_start
#define vnext va_arg
#define vend va_end
#define relaxed memory_order_relaxed
#define acq memory_order_acquire
#define rel memory_order_release
#define acqrel memory_order_acq_rel
#define seqcst memory_order_seq_cst
#define aload atomic_load_explicit
#define astore atomic_store_explicit
#define aswap atomic_exchange_explicit
#define aadd atomic_fetch_add_explicit
#define asub atomic_fetch_sub_explicit
#define acas atomic_compare_exchange_strong_explicit
#define ainit atomic_init
#define countof _Countof
#define asm __asm__
#define force [[gnu::always_inline]] static inline
#define nobuiltin [[clang::no_builtin]]
#define simd(n) [[gnu::vector_size(n)]]
#define shuf __builtin_shufflevector
#define vconv __builtin_convertvector
#define bswap __builtin_bswap64
#define adc __builtin_addcl
#define clz __builtin_clz
#define cpy __builtin_memcpy
typedef long iz;
typedef long stime;
typedef unsigned slen;
extern thread_local int errno;
enum { EAGAIN= 11, EINPROGRESS= 115 };
enum { ordonly= 0, owronly= 1, ocreat= 64, otrunc= 512 };
enum { wall= 0, monot= 1, cputime= 2, utc= 1 };
enum { SIGINT= 2, SIGPIPE= 13, SIGTERM= 15 };
enum { maxfiles= 7, atpage= 6 };
enum {
 afany= 0,
 af4= 2,
 af6= 10,
 sockstream= 1,
 dgram= 2,
 socknb= 2048,
 sockexec= 524288,
 dontwait= 64,
 solsock= 1,
 reuseaddr= 2,
 soerror= 4,
 rcvbuf= 8,
 prototcp= 6,
 proto6= 41,
 nodelay= 1,
 freebind= 78,
 SOMAXCONN= 4096,
 ip6len= 46
};
enum { POLLIN= 1, POLLOUT= 4 };
enum { EPOLLIN= 1, EPOLLOUT= 4, EPOLLERR= 8, EPOLLHUP= 16, EPOLLRDHUP= 8192, epadd= 1, epdel= 2, epexec= 524288, efdnb= 2048, efdexec= 524288, tfdexec= 524288, abstime= 1 };
#define EPOLLET (1u << 31)
#define mpi 3.14159265358979323846
static inline u16 htons(u16 x) { return __builtin_bswap16(x); }
struct timespec {
 stime sec;
 long ns;
};
struct itimerspec { struct timespec every, first; };
struct tm { int sec, min, hour; };
struct sockaddr;
struct ip4 { u32 v; };
struct ip6 { u8 v[16]; };
struct sock4 {
 u16 family;
 u16 port;
 struct ip4 addr;
 u8 zero[8];
};
struct iovec {
 void *base;
 uz len;
};
struct msghdr {
 void *name;
 slen namelen;
 struct iovec *iov;
 uz iovlen;
 void *ctl;
 uz ctllen;
 int flags;
};
struct mmsghdr {
 struct msghdr hdr;
 unsigned len;
};
struct sock6 {
 u16 family;
 u16 port;
 u32 flow;
 struct ip6 addr;
 u32 scope;
};
struct addrinfo {
 int family;
 slen len;
 struct sockaddr *addr;
 struct addrinfo *next;
};
struct pollfd {
 int fd;
 short events, revents;
};
struct epev {
 u32 events;
 struct { void *ptr; } data;
}
#ifdef x86
__attribute__((packed))
#endif
;
struct rlimit { u64 cur, max; };
struct sysinfo {
 unsigned long uptime, loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
 unsigned short procs, pad;
 unsigned long totalhigh, freehigh;
 unsigned unit;
 char reserved[8];
};
typedef struct cpuset { unsigned long bits[16]; } cpuset;
typedef struct mtx { _Atomic int state; } mutex;
typedef struct cnd { _Atomic unsigned seq; } cond;
typedef struct thread *thrd;
typedef struct once { _Atomic int state; } onceflag;
enum { thok= 0 };
static inline int cpucount(const cpuset *set) {
 int n= 0;
 for(int i= 0; i < 16; ++i) n+= __builtin_popcountl(set->bits[i]);
 return n;
}
void *malloc(uz);
void *calloc(uz, uz);
void *realloc(void *, uz);
void free(void *);
void purge(i64);
int snprintf(char *restrict, uz, const char *restrict, ...);
int vsnprintf(char *restrict, uz, const char *restrict, vlist);
int sprintf(char *restrict, const char *restrict, ...);
double strtod(const char *restrict, char **restrict);
void qsort(void *, uz, uz, int (*)(const void *, const void *));
void *memcpy(void *restrict, const void *restrict, uz);
void *memmove(void *, const void *, uz);
void *memset(void *, int, uz);
int memcmp(const void *, const void *, uz);
int bcmp(const void *, const void *, uz);
void *memchr(const void *, int, uz);
void *memmem(const void *, uz, const void *, uz);
uz strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, uz);
char *strchr(const char *, int);
char *strstr(const char *, const char *);
uz strspn(const char *, const char *);
uz strcspn(const char *, const char *);
double sin(double), cos(double), remainder(double, double);
static inline double sqrt(double x) { return __builtin_sqrt(x); }
static inline float sqrtf(float x) { return __builtin_sqrtf(x); }
static inline double fabs(double x) { return __builtin_fabs(x); }
static inline float fabsf(float x) { return __builtin_fabsf(x); }
static inline double fmax(double a, double b) { return a > b ? a : b; }
static inline double fmin(double a, double b) { return a < b ? a : b; }
static inline float fmaxf(float a, float b) { return a > b ? a : b; }
static inline float fminf(float a, float b) { return a < b ? a : b; }
static inline double round(double x) { return __builtin_round(x); }
static inline float floorf(float x) { return __builtin_floorf(x); }
static inline float rintf(float x) { return __builtin_rintf(x); }
static inline long long llrint(double x) { return __builtin_llrint(x); }
static inline int abs(int x) { return x < 0 ? -x : x; }
static inline long long llabs(long long x) { return x < 0 ? -x : x; }
float sinf(float), cosf(float), tanf(float), exp2f(float), log2f(float);
void sincos(double, double *, double *);
int open(const char *, int, ...);
int dup(int);
int close(int);
iz read(int, void *, uz);
iz write(int, const void *, uz);
int poll(struct pollfd *, unsigned long, int);
int socket(int, int, int);
int bind(int, const struct sockaddr *, slen);
int listen(int, int);
int accept4(int, struct sockaddr *, slen *, int);
int connect(int, const struct sockaddr *, slen);
iz send(int, const void *, uz, int);
iz recv(int, void *, uz, int);
iz sendto(int, const void *, uz, int, const void *, slen);
int sendmmsg(int, struct mmsghdr *, unsigned, int);
iz recvfrom(int, void *, uz, int, void *, slen *);
int setsockopt(int, int, int, const void *, slen);
int getsockopt(int, int, int, void *, slen *);
int epnew(int);
int epctl(int, int, int, struct epev *);
int epwait(int, struct epev *, int, int);
int tmnew(int, int);
int tmset(int, int, const struct itimerspec *, struct itimerspec *);
int eventfd(unsigned, int);
void evread(int, u64 *);
void evwrite(int, u64);
int clockget(int, struct timespec *);
void tsget(struct timespec *, int);
struct tm *localt(const stime *, struct tm *);
iz getrandom(void *, uz, unsigned);
void signal(int, void (*)(int));
int getrlimit(int, struct rlimit *);
int setrlimit(int, const struct rlimit *);
unsigned long getauxval(unsigned long);
int sysinfo(struct sysinfo *);
int cpusof(int, uz, cpuset *);
struct addrinfo *lookup(const char *, unsigned, int, i64);
void addrfree(struct addrinfo *);
int pton(int, const char *, void *);
void thnew(thrd *, int (*)(void *), void *);
void thjoin(thrd, int *);
void thfree(thrd);
void nap(const struct timespec *, struct timespec *);
void mlock(mutex *);
void munlock(mutex *);
void cndwait(cond *, mutex *);
int cndtill(cond *, mutex *, const struct timespec *);
void cndwake(cond *);
void cndall(cond *);
void doonce(onceflag *, void (*)(void));
