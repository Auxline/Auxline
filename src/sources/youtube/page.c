// SPDX-License-Identifier: Apache-2.0
#include "page.h"
#include "shared.h"
#include "embedded-json.h"
static bool name_byte(unsigned char c) { return !script_space(c) && c != '/' && c != '>' && c != '=' && c != '<' && c != 0; }
static size_t html_find_end(strview page, size_t from, const char *needle) {
 const size_t length = strlen(needle);
 if(from > page.size || length > page.size - from) return page.size;
 while(from <= page.size - length) {
  const char *next = memchr(page.data + from, needle[0], page.size - length - from + 1U);
  if(!next) break;
  from = (size_t)(next - page.data);
  if(text_is_ci((strview){next, length}, needle)) return from;
  ++from;
 }
 return page.size;
}
static bool tag_end(strview page, size_t *pos, bool *inline_script) {
 size_t i = *pos;
 while(i < page.size) {
  while(i < page.size && (script_space((unsigned char)page.data[i]) || page.data[i] == '/')) ++i;
  if(i == page.size) return false;
  if(page.data[i] == '>') {
   *pos = i + 1;
   return true;
  }
  const size_t start = i;
  while(i < page.size && name_byte((unsigned char)page.data[i])) ++i;
  if(i == start) return false;
  const strview key = {page.data + start, i - start};
  while(i < page.size && script_space((unsigned char)page.data[i])) ++i;
  strview value = {};
  if(i < page.size && page.data[i] == '=') {
   ++i;
   while(i < page.size && script_space((unsigned char)page.data[i])) ++i;
   if(i == page.size) return false;
   if(page.data[i] == '"' || page.data[i] == '\'') {
    const char quote = page.data[i++];
    const size_t begin = i;
    while(i < page.size && page.data[i] != quote) ++i;
    if(i == page.size) return false;
    value = (strview){page.data + begin, i - begin};
    ++i;
   } else {
    const size_t begin = i;
    while(i < page.size && !script_space((unsigned char)page.data[i]) && page.data[i] != '>') ++i;
    value = (strview){page.data + begin, i - begin};
   }
  }
  if(inline_script && (text_is_ci(key, "src") || (text_is_ci(key, "type") && value.size && !text_is_ci(value, "module") && !text_is_ci(value, "text/javascript") &&
                                                  !text_is_ci(value, "application/javascript"))))
   *inline_script = false;
 }
 return false;
}
yyjson_doc *yt_extract_page(sources_host *host, strview page, const char *marker) {
 size_t i = 0;
 unsigned templates = 0;
 while(i < page.size) {
  if(sources_cancelled(host)) return nullptr;
  const char *next = memchr(page.data + i, '<', page.size - i);
  if(!next) break;
  i = (size_t)(next - page.data) + 1U;
  if(page.size - i >= 3 && !memcmp(page.data + i, "!--", 3)) {
   i = html_find_end(page, i + 3U, "-->");
   if(i == page.size) break;
   i += 3;
   continue;
  }
  bool closing = i < page.size && page.data[i] == '/';
  if(closing) ++i;
  if(i == page.size) break;
  if(page.data[i] == '!' || page.data[i] == '?') {
   i = html_find_end(page, i, ">");
   if(i < page.size) ++i;
   continue;
  }
  if(ascii_lower((unsigned char)page.data[i]) < 'a' || ascii_lower((unsigned char)page.data[i]) > 'z') continue;
  const size_t begin = i;
  while(i < page.size && name_byte((unsigned char)page.data[i])) ++i;
  const strview name = {page.data + begin, i - begin};
  const bool script = text_is_ci(name, "script");
  bool inline_script = script;
  if(!tag_end(page, &i, script ? &inline_script : nullptr)) return nullptr;
  if(text_is_ci(name, "template")) {
   if(!closing) {
    if(++templates > 64) return nullptr;
   } else if(templates) --templates;
  }
  if(closing) continue;
  const char *raw = script                                       ? "</script"
                    : text_is_ci(name, "style")                  ? "</style"
                      : text_is_ci(name, "textarea")             ? "</textarea"
                        : text_is_ci(name, "title")              ? "</title"
                          : text_is_ci(name, "noscript")         ? "</noscript"
                            : text_is_ci(name, "iframe")         ? "</iframe"
                              : text_is_ci(name, "xmp")          ? "</xmp"
                                : text_is_ci(name, "noembed")    ? "</noembed"
                                  : text_is_ci(name, "noframes") ? "</noframes"
                                                                 : nullptr;
  if(!raw) continue;
  const size_t length = strlen(raw);
  size_t end = i;
  for(;;) {
   end = html_find_end(page, end, raw);
   if(end == page.size) return nullptr;
   const size_t after = end + length;
   if(after < page.size && (script_space((unsigned char)page.data[after]) || page.data[after] == '>' || page.data[after] == '/')) break;
   end += length;
  }
  if(inline_script && !templates) {
   yyjson_doc *doc = embedded((strview){page.data + i, end - i}, marker);
   if(doc) return doc;
  }
  i = end + length;
  if(!tag_end(page, &i, nullptr)) return nullptr;
 }
 return nullptr;
}
