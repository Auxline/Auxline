// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "embedded-json.h"
#include "json-check.h"
#include <string.h>
static bool id_byte(unsigned char c) { return ascii_alnum(c) || c == '_' || c == '$' || c >= 128 || c == '\\'; }
static bool script_skip(strview *s) {
 for(;;) {
  while(s->size && script_space((unsigned char)s->data[0])) {
   ++s->data;
   --s->size;
  }
  if(s->size < 2 || s->data[0] != '/') return true;
  if(s->data[1] == '/') {
   size_t i = 2;
   while(i < s->size && s->data[i] != '\r' && s->data[i] != '\n') ++i;
   s->data += i;
   s->size -= i;
  } else if(s->data[1] == '*') {
   size_t i = 2;
   while(i + 1 < s->size && !(s->data[i] == '*' && s->data[i + 1] == '/')) ++i;
   if(i + 1 >= s->size) {
    s->data += s->size;
    s->size = 0;
    return false;
   }
   s->data += i + 2;
   s->size -= i + 2;
  } else return true;
 }
}
static bool take(strview *s, const char *token, bool word) {
 strview v = *s;
 if(!script_skip(&v)) return false;
 const size_t n = strlen(token);
 if(n > v.size || memcmp(v.data, token, n) || (word && n < v.size && id_byte((unsigned char)v.data[n]))) return false;
 v.data += n;
 v.size -= n;
 *s = v;
 return true;
}
static bool bootstrap(strview *s) {
 strview v = *s;
 if(!take(&v, "(", false) || !take(&v, "function", true) || !take(&v, "ytBootstrapConfig", true) || !take(&v, "(", false) || !take(&v, ")", false) || !take(&v, "{", false) ||
    !take(&v, "window", true) || !take(&v, ".", false) || !take(&v, "ytplayer", true) || !take(&v, "=", false) || !take(&v, "{", false) || !take(&v, "}", false) ||
    !take(&v, ";", false))
  return false;
 *s = v;
 return true;
}
static bool script_obj_size(strview input, size_t *length) {
 unsigned depth = 0;
 bool string = false;
 if(!input.size || input.data[0] != '{') return false;
 for(size_t i = 0; i < input.size; ++i) {
  char c = input.data[i];
  if(string) {
   if(c == '\\') {
    if(++i == input.size) return false;
   } else if(c == '"') string = false;
  } else if(c == '"') string = true;
  else if(c == '{' || c == '[') {
   if(++depth > 64) return false;
  } else if(c == '}' || c == ']') {
   if(!depth) return false;
   if(--depth == 0) {
    *length = i + 1;
    return true;
   }
  }
 }
 return false;
}
yyjson_doc *read_object(strview input) {
 size_t length;
 if(!script_skip(&input) || !script_obj_size(input, &length)) return nullptr;
 for(size_t i = length; i < input.size; ++i)
  if(!script_space((unsigned char)input.data[i])) return nullptr;
 yyjson_doc *doc = yyjson_read(input.data, length, 0);
 if(doc && !json_unique(yyjson_doc_get_root(doc), 64)) {
  yyjson_doc_free(doc);
  return nullptr;
 }
 return doc;
}
yyjson_doc *embedded(strview script, const char *marker) {
 strview v = script;
 const bool call = !strcmp(marker, "ytcfg.set(");
 if(call) {
  if(!bootstrap(&v)) {
   take(&v,
        "var ytcfg={d:function(){return window.yt&&yt.config_||ytcfg.data_||(ytcfg.data_={})},"
        "get:function(k,o){return k in ytcfg.d()?ytcfg.d()[k]:o},"
        "set:function(){var a=arguments;if(a.length>1)ytcfg.d()[a[0]]=a[1];"
        "else{var k;for(k in a[0])ytcfg.d()[k]=a[0][k]}}};",
        false);
  }
  if(!take(&v, "ytcfg", true) || !take(&v, ".", false) || !take(&v, "set", true) || !take(&v, "(", false)) return nullptr;
 } else {
  if(strcmp(marker, "ytInitialData") && strcmp(marker, "ytInitialPlayerResponse")) return nullptr;
  if(!take(&v, "var", true) && !take(&v, "let", true)) (void)take(&v, "const", true);
  if(take(&v, "window", true)) {
   if(take(&v, ".", false)) {
    if(!take(&v, marker, true)) return nullptr;
   } else {
    if(!take(&v, "[", false) || !script_skip(&v)) return nullptr;
    const size_t n = strlen(marker);
    if(v.size < n + 2 || (v.data[0] != '\'' && v.data[0] != '"') || memcmp(v.data + 1, marker, n) || v.data[n + 1] != v.data[0]) return nullptr;
    v.data += n + 2;
    v.size -= n + 2;
    if(!take(&v, "]", false)) return nullptr;
   }
  } else if(!take(&v, marker, true)) return nullptr;
  if(!take(&v, "=", false)) return nullptr;
 }
 size_t n;
 if(!script_skip(&v) || !script_obj_size(v, &n)) return nullptr;
 strview tail = {v.data + n, v.size - n};
 if(!script_skip(&tail)) return nullptr;
 if(call ? (!tail.size || tail.data[0] != ')') : (tail.size && tail.data[0] != ';')) return nullptr;
 yyjson_doc *doc = yyjson_read(v.data, n, 0);
 if(!doc) return nullptr;
 const yyjson_val *root = yyjson_doc_get_root(doc);
 const bool strict = call || !strcmp(marker, "ytInitialPlayerResponse");
 if(!yyjson_is_obj(root) || (strict && !json_unique(root, 64))) {
  yyjson_doc_free(doc);
  return nullptr;
 }
 return doc;
}
