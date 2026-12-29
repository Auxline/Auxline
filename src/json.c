// SPDX-License-Identifier: Apache-2.0
#include "crypto.h"
#include "json.h"
#ifdef __AVX2__
#include <immintrin.h>
#endif
typedef struct {
 char *p, *end;
 jval *next;
 bool bad;
} parser;
force void skip(parser *x) {
 if(*x->p > ' ') return;
 while(*x->p == ' ' || *x->p == '\n' || *x->p == '\t' || *x->p == '\r') ++x->p;
}
force jval *node(parser *x, jtag tag) {
 jval *v= x->next++;
 v->tag= tag;
 return v;
}
static u32 hex4(const char *p) {
 u32 v= 0;
 for(int i= 0; i < 4; ++i) v= v << 4 | (u32)asciihex((unsigned char)p[i]);
 return v;
}
char *utf8(char *out, u32 cp) {
 if(cp < 0x80) *out++= (char)cp;
 else if(cp < 0x800) *out++= (char)(0xc0 | cp >> 6), *out++= (char)(0x80 | (cp & 63));
 else if(cp < 0x10000) *out++= (char)(0xe0 | cp >> 12), *out++= (char)(0x80 | (cp >> 6 & 63)), *out++= (char)(0x80 | (cp & 63));
 else *out++= (char)(0xf0 | cp >> 18), *out++= (char)(0x80 | (cp >> 12 & 63)), *out++= (char)(0x80 | (cp >> 6 & 63)), *out++= (char)(0x80 | (cp & 63));
 return out;
}
static uz unescape(char *start, uz len) {
 char *p= start, *out= start, *end= start + len;
 while(p < end) {
  const char c= *p++;
  if(c != '\\') {
   *out++= c;
   continue;
  }
  const char e= *p++;
  switch(e) {
  case 'n': *out++= '\n'; break;
  case 't': *out++= '\t'; break;
  case 'r': *out++= '\r'; break;
  case 'b': *out++= '\b'; break;
  case 'f': *out++= '\f'; break;
  case 'u': {
   u32 cp= hex4(p);
   p+= 4;
   if(cp >= 0xd800 && cp < 0xdc00 && p[0] == '\\' && p[1] == 'u') cp= 0x10000 + ((cp - 0xd800) << 10) + (hex4(p + 2) - 0xdc00), p+= 6;
   out= utf8(out, cp >> 11 == 27 ? 0xfffd : cp);
   break;
  }
  default: *out++= e; break;
  }
 }
 *out= 0;
 return (uz)(out - start);
}
void jraw(const jval *value) {
 jval *v= (jval *)(uptr)value;
 const uz len= unescape((char *)(uptr)v->s, v->tag >> 8 & 0xffffff);
 v->tag= (v->tag & ~0xffffff10ULL) | len << 8;
}
force char *string(parser *x, uz *len) {
 char *start= ++x->p, *p= start;
 bool raw= false;
 for(;;) {
  for(int i= 0; i < 2; ++i) {
   u64 word;
   memcpy(&word, p, 8);
   const u64 quote= word ^ 0x2222222222222222ULL, slash= word ^ 0x5c5c5c5c5c5c5c5cULL;
   const u64 hit= (((quote - 0x0101010101010101ULL) & ~quote) | ((slash - 0x0101010101010101ULL) & ~slash)) & 0x8080808080808080ULL;
   if(hit) {
    p+= __builtin_ctzll(hit) / 8;
    goto found;
   }
   p+= 8;
  }
#ifdef __AVX2__
  {
   const __m256i quote= _mm256_set1_epi8('"'), slash= _mm256_set1_epi8('\\');
   for(;;) {
    const __m256i word= _mm256_loadu_si256((const __m256i *)p);
    const unsigned hit= (unsigned)_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpeq_epi8(word, quote), _mm256_cmpeq_epi8(word, slash)));
    if(hit) {
     p+= __builtin_ctz(hit);
     break;
    }
    p+= 32;
   }
  }
#else
  continue;
#endif
 found:
  if(*p == '"') break;
  raw= true, p+= 2;
 }
 *len= (uz)(p - start) | (raw ? 1ULL << 63 : 0), *p= 0, x->p= p + 1;
 return start;
}
force jval *number(parser *x) {
 char *start= x->p, *p= start + (*start == '-');
 while(*p >= '0' && *p <= '9') ++p;
 jtag tag= *start == '-' ? jsint : juint;
 if(*p == '.' || *p == 'e' || *p == 'E') {
  tag= jreal, ++p;
  while((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '-' || *p == '+') ++p;
 }
 x->p= p;
 jval *v= node(x, tag);
 v->s= start, v->tag|= 16 | (u64)(p - start) << 8;
 return v;
}
static jval *value(parser *x, int depth);
static jval *nest(parser *x, jtag tag, int depth) {
 if(depth == 56) return x->bad= true, nullptr;
 jval *v= node(x, tag), *last= nullptr;
 uz count= 0;
 v->u= 0, ++x->p, skip(x);
 if(*x->p == '}' || *x->p == ']') return ++x->p, v;
 for(;;) {
  jval *at= x->next;
  if(tag == jobj) {
   skip(x);
   uz len;
   char *s= string(x, &len);
   if(len >> 63) len= unescape(s, len & ~(1ULL << 63));
   node(x, jstr);
   at->s= s, at->tag|= (u64)len << 8;
   skip(x), ++x->p;
  }
  if(last) last->tag|= (u64)(at - last) << 32;
  else v->u= (u64)(at - v);
  last= value(x, depth + 1), ++count;
  skip(x);
  if(*x->p++ != ',') return v->tag|= count << 8, v;
 }
}
static jval *value(parser *x, int depth) {
 skip(x);
 if(x->p >= x->end) return x->bad= true, nullptr;
 switch(*x->p) {
 case '{': return nest(x, jobj, depth);
 case '[': return nest(x, jarr, depth);
 case '"': {
  uz len;
  char *s= string(x, &len);
  jval *v= node(x, jstr);
  v->s= s, v->tag|= (len >> 63 ? 16 : 0) | (u64)(len & 0xffffff) << 8;
  return v;
 }
 case 't': return x->p+= 4, node(x, jtrue);
 case 'f': return x->p+= 5, node(x, jfalse);
 case 'n': return x->p+= 4, node(x, jnull);
 default: return (*x->p == '-' || (*x->p >= '0' && *x->p <= '9')) ? number(x) : (x->bad= true, nullptr);
 }
}
static jdoc *parse(jdoc *doc, char *buf, uz size, bool own) {
 memset(buf + size, '"', 64);
 doc->buf= own ? buf : nullptr;
 parser x= {buf, buf + size, doc->root, false};
 value(&x, 0);
 return x.bad ? jfree(doc), nullptr : doc;
}
jdoc *jparseown(char *buf, uz size, uz cap) {
 if(cap < size + 64) buf= realloc(buf, size + 64);
 return parse(malloc(sizeof(jdoc) + (size / 2 + 32) * sizeof(jval)), buf, size, true);
}
jdoc *jparse(strview text) {
 const uz cells= text.size / 2 + 32;
 jdoc *doc= malloc(sizeof(*doc) + cells * sizeof(jval) + text.size + 64);
 char *buf= (char *)(doc->root + cells);
 memcpy(buf, text.data, text.size);
 return parse(doc, buf, text.size, false);
}
void jfree(jdoc *doc) {
 if(!doc) return;
 free(doc->buf), free(doc);
}
static void dump(json *b, const jval *v) {
 const jtag tag= (jtag)(v->tag & 15);
 const char *comma= "";
 if(tag == jstr) quote(b, (strview){jstrv(v), jlen(v)});
 else if(tag >= jarr) {
  add(b, tag == jobj ? "{" : "[");
  for(const jval *child= jfirst(v); child; child= jnext(child + (tag == jobj)), comma= ",") {
   add(b, "%s", comma);
   dump(b, child);
   if(tag == jobj) add(b, ":"), dump(b, child + 1);
  }
  add(b, tag == jobj ? "}" : "]");
 } else if(tag >= juint) raw(b, (strview){v->s, jlen(v)});
 else add(b, "%s", tag == jnull ? "null" : yes(tag == jtrue));
}
strview jwrite(const jval *value) {
 json b= {};
 dump(&b, value);
 return jsonview(&b);
}
static void room(json *b, uz more) {
 if(b->cap - b->size < more) b->data= growarray(b->data, &b->cap, b->size + more, 256, 1);
}
void raw(json *b, strview text) {
 room(b, text.size + 1);
 textcopyz(b->data + b->size, text);
 b->size+= text.size;
}
void add(json *b, const char *format, ...) {
 for(uz n= 64;;) {
  room(b, n + 1);
  vlist args;
  vstart(args, format);
  n= (uz)vsnprintf(b->data + b->size, b->cap - b->size, format, args);
  vend(args);
  if(n >= b->cap - b->size) continue;
  b->size+= n;
  return;
 }
}
void quote(json *b, strview text) {
 room(b, text.size * 6 + 3);
 char *p= b->data + b->size;
 *p++= '"';
 for(uz i= 0; i < text.size; ++i) {
  const char c= text.data[i];
  if((unsigned char)c < 32) {
   p+= sprintf(p, "\\u%04x", (unsigned)c);
   continue;
  }
  if(c == '"' || c == '\\') *p++= '\\';
  *p++= c;
 }
 *p++= '"';
 b->size= (uz)(p - b->data);
}
void pair(json *b, const char *key, strview value) {
 add(b, ",\"%s\":", key);
 quote(b, value);
}
static void field(json *b, const char *key, strview value) {
 if(value.size) pair(b, key, value);
 else add(b, ",\"%s\":null", key);
}
void trackenc(json *b, const trackref *t) {
 json j= {};
 add(&j, "{\"title\":");
 quote(&j, t->title);
 pair(&j, "author", t->author);
 add(&j, ",\"length\":%ld", t->lenms);
 pair(&j, "identifier", t->ident);
 add(&j, ",\"isStream\":%s", yes(t->lenms == i64max));
 if(t->uri.size) pair(&j, "uri", t->uri);
 if(t->arturl.size) pair(&j, "artworkUrl", t->arturl);
 if(t->isrc.size) pair(&j, "isrc", t->isrc);
 pair(&j, "sourceName", t->srcname);
 add(&j, ",\"position\":%ld}", t->posms);
 const uz size= (j.size + 2) / 3 * 4;
 add(b, "\"");
 room(b, size + 1);
 base64enc((u8 *)b->data + b->size, (const u8 *)j.data, j.size);
 b->size+= size;
 add(b, "\"");
 free(j.data);
}
void puttrack(json *b, const trackref *t, strview encoded, bool options, strview userdata) {
 add(b, "{\"encoded\":");
 if(encoded.size) quote(b, encoded);
 else trackenc(b, t);
 add(b, ",\"info\":{\"identifier\":");
 quote(b, t->ident);
 add(b, ",\"isSeekable\":%s,\"author\":", yes(t->lenms < i64max));
 quote(b, t->author);
 add(b, ",\"length\":%ld,\"isStream\":%s,\"position\":%ld,\"title\":", t->lenms, yes(t->lenms == i64max), t->posms);
 quote(b, t->title);
 field(b, "uri", t->uri);
 field(b, "artworkUrl", t->arturl);
 field(b, "isrc", t->isrc);
 pair(b, "sourceName", t->srcname);
 add(b, "},\"pluginInfo\":{");
 for(uz i= 0; options && i < t->dubcount; ++i) {
  const trackopt *item= &t->dubs[i];
  add(b, i ? ",{\"id\":" : "\"audioTracks\":[{\"id\":");
  quote(b, item->id);
  pair(b, "name", item->name);
  add(b, ",\"isDefault\":%s,\"isAutoDubbed\":%s", yes(item->main), yes(item->dubbed));
  add(b, i + 1 < t->dubcount ? "}" : "}]");
 }
 add(b, "},\"userData\":");
 raw(b, userdata.size ? userdata : textfrom("{}"));
 add(b, "}");
}
trackref *trackdec(strview encoded) {
 trackref *t= malloc(sizeof(*t) + encoded.size + 64);
 char *text= (char *)(t + 1);
 uz size= 0;
 base64dec((u8 *)text, &size, (const u8 *)encoded.data, encoded.size);
 jdoc *doc= parse(malloc(sizeof(jdoc) + (size / 2 + 32) * sizeof(jval)), text, size, false);
 defer jfree(doc);
 jval *root= jroot(doc);
 *t= (trackref){.title= jsonfield(root, "title"),
                .author= jsonfield(root, "author"),
                .ident= jsonfield(root, "identifier"),
                .srcname= jsonfield(root, "sourceName"),
                .uri= jsonfield(root, "uri"),
                .arturl= jsonfield(root, "artworkUrl"),
                .isrc= jsonfield(root, "isrc"),
                .lenms= jintv(jget(root, "length")),
                .posms= jintv(jget(root, "position"))};
 if(t->ident.size && t->srcname.size) return t;
 free(t);
 return nullptr;
}
