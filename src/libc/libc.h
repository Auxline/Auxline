// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
typedef long ssize_t;
typedef long time_t;
typedef unsigned socklen_t;
typedef unsigned short sa_family_t;
typedef uint64_t eventfd_t;
extern thread_local int errno;
enum { EAGAIN= 11, EINPROGRESS= 115 };
enum { O_RDONLY= 0, O_WRONLY= 1, O_CREAT= 64, O_TRUNC= 512 };
enum { CLOCK_REALTIME= 0, CLOCK_MONOTONIC= 1, CLOCK_PROCESS_CPUTIME_ID= 2, TIME_UTC= 1 };
enum { SIGINT= 2, SIGPIPE= 13, SIGTERM= 15 };
#define SIG_IGN ((void (*)(int))1)
enum { RLIMIT_NOFILE= 7, AT_PAGESZ= 6 };
enum {
 AF_UNSPEC= 0,
 AF_INET= 2,
 AF_INET6= 10,
 SOCK_STREAM= 1,
 SOCK_DGRAM= 2,
 SOCK_NONBLOCK= 2048,
 SOCK_CLOEXEC= 524288,
 MSG_DONTWAIT= 64,
 SOL_SOCKET= 1,
 SO_REUSEADDR= 2,
 SO_ERROR= 4,
 SO_RCVBUF= 8,
 IPPROTO_TCP= 6,
 IPPROTO_IPV6= 41,
 TCP_NODELAY= 1,
 IPV6_FREEBIND= 78,
 SOMAXCONN= 4096,
 INET6_ADDRSTRLEN= 46
};
enum { POLLIN= 1, POLLOUT= 4 };
enum {
 EPOLLIN= 1,
 EPOLLOUT= 4,
 EPOLLERR= 8,
 EPOLLHUP= 16,
 EPOLLRDHUP= 8192,
 EPOLL_CTL_ADD= 1,
 EPOLL_CTL_DEL= 2,
 EPOLL_CLOEXEC= 524288,
 EFD_NONBLOCK= 2048,
 EFD_CLOEXEC= 524288,
 TFD_CLOEXEC= 524288,
 TFD_TIMER_ABSTIME= 1
};
#define EPOLLET (1u << 31)
#define M_PI 3.14159265358979323846
#define INFINITY __builtin_inff()
#define PRId64 "ld"
#define PRIu32 "u"
#define PRIu64 "lu"
#define PRIx64 "lx"
#define htobe64(x) __builtin_bswap64(x)
#define be64toh(x) __builtin_bswap64(x)
static inline uint16_t htons(uint16_t x) { return __builtin_bswap16(x); }
struct timespec {
 time_t tv_sec;
 long tv_nsec;
};
struct itimerspec { struct timespec it_interval, it_value; };
struct tm { int tm_sec, tm_min, tm_hour; };
struct sockaddr;
struct in_addr { uint32_t s_addr; };
struct in6_addr { uint8_t s6_addr[16]; };
struct sockaddr_in {
 sa_family_t sin_family;
 uint16_t sin_port;
 struct in_addr sin_addr;
 uint8_t sin_zero[8];
};
struct iovec {
 void *iov_base;
 size_t iov_len;
};
struct msghdr {
 void *msg_name;
 socklen_t msg_namelen;
 struct iovec *msg_iov;
 size_t msg_iovlen;
 void *msg_control;
 size_t msg_controllen;
 int msg_flags;
};
struct mmsghdr {
 struct msghdr msg_hdr;
 unsigned msg_len;
};
struct sockaddr_in6 {
 sa_family_t sin6_family;
 uint16_t sin6_port;
 uint32_t sin6_flowinfo;
 struct in6_addr sin6_addr;
 uint32_t sin6_scope_id;
};
struct addrinfo {
 int ai_family;
 socklen_t ai_addrlen;
 struct sockaddr *ai_addr;
 struct addrinfo *ai_next;
};
struct pollfd {
 int fd;
 short events, revents;
};
struct epoll_event {
 uint32_t events;
 struct { void *ptr; } data;
}
#ifdef __x86_64__
__attribute__((packed))
#endif
;
struct rlimit { uint64_t rlim_cur, rlim_max; };
struct sysinfo {
 unsigned long uptime, loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
 unsigned short procs, pad;
 unsigned long totalhigh, freehigh;
 unsigned mem_unit;
 char reserved[8];
};
typedef struct cpu_set_t { unsigned long bits[16]; } cpu_set_t;
typedef struct mtx { _Atomic int state; } mtx_t;
typedef struct cnd { _Atomic unsigned seq; } cnd_t;
typedef struct thread *thrd_t;
typedef struct once { _Atomic int state; } once_flag;
#define ONCE_FLAG_INIT {0}
enum { thrd_success= 0 };
static inline int cpucount(const cpu_set_t *set) {
 int n= 0;
 for(int i= 0; i < 16; ++i) n+= __builtin_popcountl(set->bits[i]);
 return n;
}
#define CPU_COUNT(set) cpucount(set)
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);
void purge(int64_t);
int snprintf(char *restrict, size_t, const char *restrict, ...);
int vsnprintf(char *restrict, size_t, const char *restrict, va_list);
int sprintf(char *restrict, const char *restrict, ...);
double strtod(const char *restrict, char **restrict);
void qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *memcpy(void *restrict, const void *restrict, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
int bcmp(const void *, const void *, size_t);
void *memchr(const void *, int, size_t);
void *memmem(const void *, size_t, const void *, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
char *strchr(const char *, int);
char *strstr(const char *, const char *);
size_t strspn(const char *, const char *);
size_t strcspn(const char *, const char *);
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
ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
int poll(struct pollfd *, unsigned long, int);
int socket(int, int, int);
int bind(int, const struct sockaddr *, socklen_t);
int listen(int, int);
int accept4(int, struct sockaddr *, socklen_t *, int);
int connect(int, const struct sockaddr *, socklen_t);
ssize_t send(int, const void *, size_t, int);
ssize_t recv(int, void *, size_t, int);
ssize_t sendto(int, const void *, size_t, int, const void *, socklen_t);
int sendmmsg(int, struct mmsghdr *, unsigned, int);
ssize_t recvfrom(int, void *, size_t, int, void *, socklen_t *);
int setsockopt(int, int, int, const void *, socklen_t);
int getsockopt(int, int, int, void *, socklen_t *);
int epoll_create1(int);
int epoll_ctl(int, int, int, struct epoll_event *);
int epoll_wait(int, struct epoll_event *, int, int);
int timerfd_create(int, int);
int timerfd_settime(int, int, const struct itimerspec *, struct itimerspec *);
int eventfd(unsigned, int);
void eventfd_read(int, eventfd_t *);
void eventfd_write(int, eventfd_t);
int clock_gettime(int, struct timespec *);
void timespec_get(struct timespec *, int);
struct tm *localtime_r(const time_t *, struct tm *);
ssize_t getrandom(void *, size_t, unsigned);
void signal(int, void (*)(int));
int getrlimit(int, struct rlimit *);
int setrlimit(int, const struct rlimit *);
unsigned long getauxval(unsigned long);
int sysinfo(struct sysinfo *);
int sched_getaffinity(int, size_t, cpu_set_t *);
struct addrinfo *resolveaddr(const char *, unsigned, int, int64_t);
void freeaddrinfo(struct addrinfo *);
int inet_pton(int, const char *, void *);
void thrd_create(thrd_t *, int (*)(void *), void *);
void thrd_join(thrd_t, int *);
void thrd_detach(thrd_t);
void thrd_sleep(const struct timespec *, struct timespec *);
void mtx_lock(mtx_t *);
void mtx_unlock(mtx_t *);
void cnd_wait(cnd_t *, mtx_t *);
int cnd_timedwait(cnd_t *, mtx_t *, const struct timespec *);
void cnd_signal(cnd_t *);
void cnd_broadcast(cnd_t *);
void call_once(once_flag *, void (*)(void));
