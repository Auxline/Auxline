// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "libc/libc.h"
static inline unsigned char asciilow(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c; }
static inline bool asciinum(unsigned char c) { return c >= '0' && c <= '9'; }
static inline bool asciiword(unsigned char c) { return asciinum(c) || (unsigned char)(asciilow(c) - 'a') < 26; }
static inline bool asciieq(const void *left, const void *right, uz length) {
 const unsigned char *a= left, *b= right;
 for(uz i= 0; i < length; ++i)
  if(asciilow(a[i]) != asciilow(b[i])) return false;
 return true;
}
static inline int asciihex(unsigned char c) {
 if(asciinum(c)) return c - '0';
 c= asciilow(c);
 return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
static inline bool asciiuint(const void *text, uz length, unsigned base, u64 max, u64 *out) {
 if(!length) return false;
 const unsigned char *bytes= text;
 u64 result= 0;
 for(uz i= 0; i < length; ++i) {
  const unsigned digit= (unsigned)asciihex(bytes[i]);
  if(digit >= base || ckd_mul(&result, result, base) || ckd_add(&result, result, digit) || result > max) return false;
 }
 *out= result;
 return true;
}
typedef struct strview {
 const char *data;
 uz size;
} strview;
static inline void textfree(strview text) { free((void *)(uptr)text.data); }
static inline strview textcopyz(char *buffer, strview value) {
 memcpy(buffer, value.data, value.size);
 buffer[value.size]= 0;
 return (strview){buffer, value.size};
}
static inline strview textfrom(const char *text) { return (strview){text, strlen(text)}; }
static inline bool textequal(strview left, strview right) { return left.size == right.size && memcmp(left.data, right.data, left.size) == 0; }
static inline bool textis(strview text, const char *literal) { return textequal(text, textfrom(literal)); }
static inline bool sameci(strview text, const char *literal) { return text.size == strlen(literal) && asciieq(text.data, literal, text.size); }
static inline strview textsplit(strview *rest, int sep) {
 const strview all= *rest;
 const char *at= memchr(all.data, sep, all.size);
 if(!at) {
  *rest= (strview){};
  return all;
 }
 const uz size= (uz)(at - all.data);
 *rest= (strview){at + 1, all.size - size - 1};
 return (strview){all.data, size};
}
static inline bool texttake(strview *text, const char *prefix) {
 const uz size= strlen(prefix);
 if(text->size < size || memcmp(text->data, prefix, size)) return false;
 text->data+= size;
 text->size-= size;
 return true;
}
static inline bool takeci(strview *text, const char *prefix) {
 const uz size= strlen(prefix);
 if(text->size < size || !asciieq(text->data, prefix, size)) return false;
 text->data+= size;
 text->size-= size;
 return true;
}
static inline bool begins(strview text, const char *prefix) { return texttake(&text, prefix); }
static inline bool startsci(strview text, const char *prefix) { return takeci(&text, prefix); }
static inline strview texttrim(strview text) {
 while(text.size && strchr(" \t\r\n", *text.data)) {
  ++text.data;
  --text.size;
 }
 while(text.size && strchr(" \t\r\n", text.data[text.size - 1])) --text.size;
 return text;
}
static inline bool urldecode(strview in, char *out, uz cap, uz *size, bool plus) {
 uz n= 0;
 for(uz i= 0; i < in.size; ++i) {
  u64 c= (unsigned char)in.data[i];
  if(plus && c == '+') c= ' ';
  if(c == '%') {
   if(in.size - i < 3 || !asciiuint(in.data + i + 1, 2, 16, 255, &c)) return false;
   i+= 2;
  }
  if(n == cap) return false;
  out[n++]= (char)c;
 }
 *size= n;
 return true;
}
static inline strview param(strview query, const char *name) {
 while(query.size) {
  strview value= textsplit(&query, '&');
  if(textis(textsplit(&value, '='), name)) return value;
 }
 return (strview){};
}
static inline u32 readbe32(const u8 *data) { return ((u32)data[0] << 24) | ((u32)data[1] << 16) | ((u32)data[2] << 8) | data[3]; }
static inline u64 readbe(const u8 *data, uz size) {
 u64 value= 0;
 for(uz i= 0; i < size; ++i) value= (value << 8) | data[i];
 return value;
}
static inline u16 readbe16(const u8 *data) { return (u16)(((u16)data[0] << 8) | data[1]); }
static inline void writebe16(u8 *data, u16 value) { memcpy(data, &(u16){__builtin_bswap16(value)}, 2); }
static inline void writebe32(u8 *data, u32 value) { memcpy(data, &(u32){__builtin_bswap32(value)}, 4); }
static inline i64 monons(void) {
 struct timespec now;
 clockget(monot, &now);
 return (i64)now.sec * 1'000'000'000 + now.ns;
}
static inline i64 monoms(void) { return monons() / 1'000'000; }
static inline i64 wallms(void) {
 struct timespec now;
 tsget(&now, utc);
 return (i64)now.sec * 1000 + now.ns / 1'000'000;
}
[[nodiscard]] static inline void *growarray(void *data, uz *cap, uz needed, uz first, uz width) {
 if(!*cap) *cap= first;
 while(*cap < needed) *cap*= 2;
 return realloc(data, *cap * width);
}
typedef struct trackopt {
 strview id, name;
 bool main, dubbed;
} trackopt;
typedef struct trackref {
 strview title, author, ident, srcname, uri, arturl, isrc;
 i64 lenms, posms;
 bool seekable;
 const trackopt *dubs;
 uz dubcount;
} trackref;
typedef struct stereomix { float ll, lr, rl, rr; } stereomix;
typedef struct fxdistort { float sinoffset, sinscale, cosoffset, cosscale, tanoffset, tanscale, offset, scale; } fxdistort;
static constexpr u32 pcmrate= 48000, framelen= 960, mixlen= framelen * 2, framems= 20, eqbands= 15;
enum { opusbps= 256'000, opusmost= 1276 };
enum fltid { eqflt, timeflt, tremflt, vibflt, rotflt, distflt, mixflt, lowflt, verbflt, nflt };
static const char *const fltnames[]= {
"equalizer", "timescale", "tremolo", "vibrato", "rotation", "distortion", "channelMix", "lowPass", "reverb",
};
typedef enum loglevel : u8 { logdebug, loginfo, logwarn, logerror } loglevel;
typedef struct logtime { char text[24]; } logtime;
extern loglevel logleast;
logtime logms(i64 ms);
[[gnu::format(printf, 3, 4)]] void logline(loglevel level, const char *category, const char *format, ...);
