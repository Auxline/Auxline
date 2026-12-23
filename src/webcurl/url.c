// SPDX-License-Identifier: Apache-2.0
#include "webcurl.h"
static bool clean(strview s) {
 for(size_t i = 0; i < s.size; ++i)
  if(s.data[i] <= 32 || s.data[i] == 127 || s.data[i] == '\\') return false;
 return s.size;
}
static void squash(char *path) {
 const size_t end = strcspn(path, "?");
 size_t in = 0, out = 0;
 while(in < end) {
  const size_t n = 1 + strcspn(path + in + 1, "/?");
  const bool up = n == 3 && path[in + 1] == '.' && path[in + 2] == '.';
  if(up)
   while(out && path[--out] != '/') {}
  if(up || (n == 2 && path[in + 1] == '.')) {
   if(in + n == end) path[out++] = '/';
  } else {
   memmove(path + out, path + in, n);
   out += n;
  }
  in += n;
 }
 memmove(path + out, path + end, strlen(path + end) + 1);
}
static bool target(weburl *u, size_t at, strview path) {
 path = textsplit(&path, '#');
 if(at + path.size >= sizeof(u->target)) return false;
 textcopyz(u->target + at, path);
 squash(u->target);
 return true;
}
static bool place(weburl *u, strview s) {
 size_t end = 0;
 while(end < s.size && !strchr("/?#", s.data[end])) ++end;
 strview host = {s.data, end};
 const bool v6 = texttake(&host, "[");
 const strview name = textsplit(&host, v6 ? ']' : ':');
 if(v6) texttake(&host, ":");
 uint64_t port = u->tls ? 443 : 80;
 if(!name.size || name.size >= sizeof(u->host) || (host.size && !asciiuint(host.data, host.size, 10, 65535, &port))) return false;
 textcopyz(u->host, name);
 u->port = (uint16_t)port;
 *u->target = '/';
 return target(u, end == s.size || s.data[end] != '/', (strview){s.data + end, s.size - end});
}
bool urlparse(strview s, weburl *u) {
 if(!clean(s)) return false;
 u->net = 0;
 u->tls = takeci(&s, "https://");
 return (u->tls || takeci(&s, "http://")) && place(u, s);
}
bool urlredirect(weburl *u, strview to) {
 if(!clean(to)) return false;
 if(startsci(to, "http://") || startsci(to, "https://")) return urlparse(to, u);
 if(texttake(&to, "//")) return place(u, to);
 size_t at = *to.data == '/' ? 0 : strcspn(u->target, "?");
 if(*to.data != '?')
  while(at && u->target[at - 1] != '/') --at;
 return target(u, at, to);
}
static size_t length(const weburl *u) { return offsetof(weburl, target) + strlen(u->target) + 1; }
weburl *urlkeep(weburl *old, const weburl *u) {
 weburl *kept = realloc(old, length(u));
 if(kept) memcpy(kept, u, length(u));
 return kept;
}
weburl *urlnew(strview text) {
 weburl u;
 return urlparse(text, &u) ? urlkeep(nullptr, &u) : nullptr;
}
void urlcopy(weburl *u, const weburl *kept) { memcpy(u, kept, length(kept)); }
