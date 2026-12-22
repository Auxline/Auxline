// SPDX-License-Identifier: Apache-2.0
#include "form.h"
#include "log.h"
#include "youtube.h"
#include <stddefer.h>
#include <stdio.h>
#define safari "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15"
#define vision \
 "\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"hl\":\"en\",\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26." \
 "5.23O471\"" \
 ",\"userAgent\":\"" safari "\""
enum { visionos, tv, cast };
static const char *const names[] = {[visionos] = "visionos", [tv] = "tv", [cast] = "cast"};
static size_t clients[3], clientcount;
static const char aged[] = "age restricted";
static yyjson_doc *post(src *s, const char *url, strview body, const strview *extra) {
 const strview headers[] = {textfrom("Content-Type: application/json"), textfrom("X-YouTube-Client-Name: 101"), textfrom("X-YouTube-Client-Version: 1.02"),
                            extra ? *extra : (strview){}};
 return pulljson(s, (fetchreq){.url = textfrom(url), .agent = textfrom(safari), .body = body, .headers = headers, .headercount = extra ? 4 : 3}, nullptr);
}
static bool visitor(src *s, bool renew, char out[tokenmax + 1]) {
 static token saved;
 static int64_t until;
 static int uses;
 mtx_lock(&saved.lock);
 defer mtx_unlock(&saved.lock);
 if(mono_ms() >= until || uses >= 500 || (renew && !strcmp(out, saved.text))) {
  yyjson_doc *doc = post(s, "https://youtubei.googleapis.com/youtubei/v1/visitor_id?prettyPrint=false", textfrom("{\"context\":{\"client\":{" vision "}}}"), nullptr);
  if(!doc) return false;
  const strview id = jsonfield(dig(yyjson_doc_get_root(doc), "responseContext"), "visitorData");
  const bool ok = id.size && id.size <= tokenmax;
  if(ok) textcopyz(saved.text, id);
  yyjson_doc_free(doc);
  if(!ok) return refused(s, "visitor id unavailable");
  until = mono_ms() + 60000;
  uses = 0;
 }
 ++uses;
 memcpy(out, saved.text, strlen(saved.text) + 1);
 return true;
}
static yyjson_doc *ask(src *s, strview id, bool renew, char who[tokenmax + 1]) {
 char header[tokenmax + 32];
 json b = {};
 if(!visitor(s, renew, who)) return nullptr;
 snprintf(header, sizeof(header), "X-Goog-Visitor-Id: %s", who);
 add(&b, "{\"videoId\":");
 quote(&b, id);
 add(&b, ",\"context\":{\"client\":{" vision ",\"visitorData\":\"%s\"}}}", who);
 const strview extra = textfrom(header);
 yyjson_doc *doc = post(s, "https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false", jsonview(&b), &extra);
 free(b.data);
 if(!doc || textis(jsonfield(dig(yyjson_doc_get_root(doc), "playabilityStatus"), "status"), "OK")) return doc;
 lose(s, noaccess, htmlfind(jsonfield(dig(yyjson_doc_get_root(doc), "playabilityStatus"), "reason"), "your age") ? aged : "player denied");
 yyjson_doc_free(doc);
 return nullptr;
}
yyjson_doc *ytplayer(src *s, strview id) {
 char who[tokenmax + 1] = "";
 return ask(s, id, false, who);
}
static uint64_t rankof(yyjson_val *f) {
 const strview mime = jsonfield(f, "mimeType");
 const bool opus = textis(mime, "audio/webm; codecs=\"opus\"");
 if((!opus && !textis(mime, "audio/mp4; codecs=\"mp4a.40.2\"")) || yyjson_is_true(yyjson_obj_get(f, "isDrc"))) return 0;
 return (uint64_t)opus << 32 | yyjson_get_uint(yyjson_obj_get(f, "bitrate"));
}
static bool direct(yyjson_val *f) { return rankof(f) && jsonfield(f, "url").size && jsonfield(f, "contentLength").size; }
size_t ytoptions(yyjson_val *root, trackopt options[32]) {
 size_t count = 0, i, n;
 yyjson_val *f;
 yyjson_arr_foreach(dig(root, "streamingData", "adaptiveFormats"), i, n, f) {
  yyjson_val *audio = yyjson_obj_get(f, "audioTrack");
  const strview id = jsonfield(audio, "id"), name = jsonfield(audio, "displayName");
  size_t j = 0;
  while(j < count && !textequal(options[j].id, id)) ++j;
  if(j < count || count == 32 || !id.size || !name.size || !direct(f)) continue;
  options[count++] =
  (trackopt){.id = id, .name = name, .main = yyjson_is_true(yyjson_obj_get(audio, "audioIsDefault")), .dubbed = yyjson_is_true(yyjson_obj_get(audio, "isAutoDubbed"))};
 }
 return count > 1 ? count : 0;
}
static strview maintrack(yyjson_val *formats) {
 strview wanted = {};
 size_t i, n;
 yyjson_val *f;
 yyjson_arr_foreach(formats, i, n, f) {
  yyjson_val *audio = yyjson_obj_get(f, "audioTrack");
  if(!wanted.size || yyjson_is_true(yyjson_obj_get(audio, "audioIsDefault"))) wanted = jsonfield(audio, "id");
 }
 return wanted;
}
static bool fromvision(src *s, strview id, uint32_t attempt, strview wanted) {
 char who[tokenmax + 1] = "";
 yyjson_doc *doc = ask(s, id, false, who);
 defer yyjson_doc_free(doc);
 for(bool renew = false;; renew = true) {
  yyjson_val *formats = dig(yyjson_doc_get_root(doc), "streamingData", "adaptiveFormats"), *f;
  strview url = jsonfield(yyjson_arr_get_first(formats), "url");
  if(!doc) return false;
  if(htmlfind(url, "52227522")) {
   if(renew) return lose(s, noaccess, "visitor in limited experiment");
   yyjson_doc_free(doc);
   doc = ask(s, id, true, who);
   continue;
  }
  if(!wanted.size) wanted = maintrack(formats);
  uint64_t cap = UINT64_MAX;
  for(uint32_t k = 0; k <= attempt; ++k) {
   uint64_t top = 0;
   size_t i, n;
   url = (strview){};
   yyjson_arr_foreach(formats, i, n, f) {
    const uint64_t rank = direct(f) ? rankof(f) : 0;
    if(rank <= top || rank >= cap || (wanted.size && !textequal(jsonfield(yyjson_obj_get(f, "audioTrack"), "id"), wanted))) continue;
    top = rank;
    url = jsonfield(f, "url");
   }
   cap = top;
  }
  return publish(s, url, false);
 }
}
static bool cipher(src *s, const char *action, json *body, char *out, size_t cap, const char *key) {
 const strview headers[] = {textfrom("Content-Type: application/json")};
 char url[64];
 snprintf(url, sizeof(url), "https://cipher.kikkia.dev/%s", action);
 yyjson_doc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .agent = textfrom(useragent), .body = jsonview(body), .headers = headers, .headercount = 1}, nullptr);
 free(body->data);
 if(!doc) return false;
 yyjson_val *value = yyjson_obj_get(yyjson_doc_get_root(doc), key);
 const char *text = yyjson_get_str(value);
 if(text) snprintf(out, cap, "%s", text);
 else snprintf(out, cap, "%" PRIu64, yyjson_get_uint(value));
 yyjson_doc_free(doc);
 return strlen(out) > 1 || refused(s, "cipher service failed");
}
static strview field(strview form, const char *key, char *out, size_t cap) {
 while(form.size) {
  strview value = textsplit(&form, '&');
  size_t size;
  if(textis(textsplit(&value, '='), key) && urldecode(value, out, cap, &size, true)) return (strview){out, size};
 }
 return (strview){};
}
static bool fromtv(src *s, strview id, size_t client, strview wanted) {
 static const struct {
  const char *name, *version, *agent;
 } kinds[] = {
 [tv] = {"TVHTML5", "5.20260707", "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version"},
 [cast] = {"TVHTML5_CAST", "7.20190924", "Mozilla/5.0 (Linux; Android) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36 CrKey/1.54.248666"},
 };
 char bearer[tokenmax] = "", url[8192], name[64], script[128], sts[32], version[64], sig[1024], key[32];
 if(client == tv && !ytauth(s, bearer)) return false;
 snprintf(url, sizeof(url), "https://www.youtube.com/embed/%.*s", (int)id.size, id.data);
 if(!scrape(s, url, "\"jsUrl\":\"/s/player/", "/", name, sizeof(name))) return false;
 snprintf(script, sizeof(script), "https://www.youtube.com/s/player/%s/player_ias_tcl.vflset/en_US/base.js", name);
 json b = {};
 add(&b, "{\"player_url\":\"%s\"}", script);
 if(!cipher(s, "get_sts", &b, sts, sizeof(sts), "sts")) return false;
 b = (json){};
 add(&b,
     "{\"videoId\":\"%.*s\",\"playbackContext\":{\"contentPlaybackContext\":{\"signatureTimestamp\":%s}},\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\","
     "\"userAgent\":\"%s\",\"hl\":\"en\",\"gl\":\"US\"},"
     "\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true}}}",
     (int)id.size, id.data, sts, kinds[client].name, kinds[client].version, kinds[client].agent);
 snprintf(version, sizeof(version), "X-YouTube-Client-Version: %s", kinds[client].version);
 const strview headers[] = {textfrom("Content-Type: application/json"), textfrom("X-YouTube-Client-Name: 7"), textfrom(version), textfrom(bearer)};
 yyjson_doc *doc = pulljson(s,
                            (fetchreq){.url = textfrom("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"),
                                       .agent = textfrom(kinds[client].agent),
                                       .body = jsonview(&b),
                                       .headers = headers,
                                       .headercount = *bearer ? 4 : 3},
                            nullptr);
 free(b.data);
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc), *formats = dig(root, "streamingData", "adaptiveFormats"), *f, *best = nullptr;
 if(!doc) return false;
 if(!textis(jsonfield(yyjson_obj_get(root, "playabilityStatus"), "status"), "OK")) return lose(s, noaccess, "player denied");
 if(!wanted.size) wanted = maintrack(formats);
 size_t i, n;
 yyjson_arr_foreach(formats, i, n, f) if(yyjson_get_uint(yyjson_obj_get(f, "itag")) == 251 && rankof(f) &&
                                         (!wanted.size || textequal(jsonfield(yyjson_obj_get(f, "audioTrack"), "id"), wanted))) best = f;
 strview link = jsonfield(best, "url"), form = jsonfield(best, "signatureCipher");
 if(!form.size) form = jsonfield(best, "cipher");
 if(!form.size && !htmlfind(link, "?n=") && !htmlfind(link, "&n=")) return publish(s, link, false);
 if(form.size) link = field(form, "url", url, sizeof(url));
 b = (json){};
 add(&b, "{\"player_url\":\"%s\",\"stream_url\":", script);
 quote(&b, link);
 if(form.size) {
  const strview nameof = field(form, "sp", key, sizeof(key));
  add(&b, ",\"encrypted_signature\":");
  quote(&b, field(form, "s", sig, sizeof(sig)));
  add(&b, ",\"signature_key\":");
  quote(&b, nameof.size ? nameof : textfrom("sig"));
 }
 add(&b, "}");
 return cipher(s, "resolve_url", &b, url, sizeof(url), "resolved_url") && publish(s, textfrom(url), false);
}
bool ytmedia(src *s, strview id, uint32_t attempt, strview wanted) {
 bool ok = unsupported(s, "no youtube client for this attempt"), old = false;
 for(size_t i = 0; i < clientcount; ++i) {
  const int64_t begun = mono_ms();
  if(attempt && clients[i] != visionos) continue;
  ok = clients[i] == visionos ? fromvision(s, id, attempt, wanted) : fromtv(s, id, clients[i], wanted);
  const bool stop = ok || gaveup(s->cancel) || mono_ms() >= s->until, last = attempt || i + 1 == clientcount;
  logline(logdebug, "youtube", "%s · %.*s%s%s · %s%s%s", names[clients[i]], (int)id.size, id.data, ok ? "" : " · ", ok ? "" : *s->why, log_ms(mono_ms() - begun).text,
          stop || last ? "" : " · trying ", stop || last ? "" : names[clients[i + 1]]);
  old |= !ok && *s->why == aged;
  if(stop) break;
 }
 return ok || (old && lose(s, noaccess, aged));
}
bool ytclients(strview list) {
 for(clientcount = 0; list.size && clientcount < _Countof(clients); ++clientcount) {
  const strview name = texttrim(textsplit(&list, ','));
  size_t i = 0;
  while(i < _Countof(names) && !textis(name, names[i])) ++i;
  if(i == _Countof(names)) return false;
  clients[clientcount] = i;
 }
 return true;
}
