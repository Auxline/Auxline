// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
#define app "client_id=861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com"
#define secret "&client_secret=SboVhoG9s0rNafixCSGGKXAT"
const char *yttoken= "";
static jdoc *knock(src *s, const char *url, const char *form) {
 const strview headers[]= {textfrom("Content-Type: application/x-www-form-urlencoded")};
 long code;
 return jsontake(pull(s, (fetchreq){.url= textfrom(url), .body= textfrom(form), .headers= headers, .nheads= 1}, &code));
}
const char *ytlogin(void) {
 const char *why= "device login unavailable";
 src s= {.until= i64max, .why= &why};
 char form[2048];
 const char *token= nullptr;
 jdoc *doc= knock(&s, "https://oauth2.googleapis.com/device/code", app "&scope=http%3A%2F%2Fgdata.youtube.com%20https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fyoutube");
 jval *root= jroot(doc);
 const strview device= jsonfield(root, "device_code"), code= jsonfield(root, "user_code"), url= jsonfield(root, "verification_url");
 i64 interval= jsonint(root, "interval"), left= jsonint(root, "expires_in");
 snprintf(form, sizeof(form), app secret "&device_code=%.*s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code", (int)device.size, device.data);
 if(device.size) logline(loginfo, "youtube", "sign in at %.*s · %.*s", (int)url.size, url.data, (int)code.size, code.data);
 jfree(doc);
 for(bool wait= device.size; wait && left > 0; left-= interval) {
  nap(&(struct timespec){.sec= interval}, nullptr);
  doc= knock(&s, "https://oauth2.googleapis.com/token", form);
  root= jroot(doc);
  const strview found= jsonfield(root, "refresh_token"), reason= jsonfield(root, "error");
  const bool slow= textis(reason, "slow_down");
  if(found.size) token= textcopyz(malloc(found.size + 1), found).data;
  interval+= slow ? 5 : 0;
  wait= !token && (slow || textis(reason, "authorization_pending"));
  if(reason.size) why= wait ? "code expired" : "denied";
  jfree(doc);
 }
 if(!token) logline(logerror, "youtube", "login failed · %s", why);
 return token;
}
static bool ytauth(src *s, char header[tokenmax]) {
 static mutex lock;
 static char bearer[tokenmax];
 static i64 until;
 if(!*yttoken) return false;
 mlock(&lock);
 const i64 now= monoms();
 if(now >= until) {
  char form[2048];
  snprintf(form, sizeof(form), app secret "&refresh_token=%s&grant_type=refresh_token", yttoken);
  jdoc *doc= knock(s, "https://oauth2.googleapis.com/token", form);
  jval *root= jroot(doc);
  const strview access= jsonfield(root, "access_token"), reason= jsonfield(root, "error");
  if(access.size) {
   snprintf(bearer, sizeof(bearer), "Authorization: Bearer %.*s", (int)access.size, access.data);
   until= now + (jsonint(root, "expires_in") - 60) * 1000;
  } else {
   logline(logwarn, "youtube", "token refresh failed · %.*s · %s", (int)reason.size, reason.data, logms(monoms() - now).text);
  }
  jfree(doc);
 }
 const bool ok= now < until;
 memcpy(header, bearer, ok ? strlen(bearer) + 1 : 0);
 munlock(&lock);
 return ok || lose(s, noaccess, "token refresh failed");
}
#define safari "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15"
#define vision \
 "\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"hl\":\"en\",\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26." \
 "5.23O471\"" \
 ",\"userAgent\":\"" safari "\""
enum { visionos, tv, cast };
static const char *const names[]= {[visionos]= "visionos", [tv]= "tv", [cast]= "cast"};
static uz clients[3], nclients;
static const char aged[]= "age restricted";
static jdoc *post(src *s, const char *url, strview body, const strview *extra) {
 const strview headers[]= {textfrom("Content-Type: application/json"), textfrom("X-YouTube-Client-Name: 101"), textfrom("X-YouTube-Client-Version: 1.02"),
                           extra ? *extra : (strview){}};
 return pulljson(s, (fetchreq){.url= textfrom(url), .agent= textfrom(safari), .body= body, .headers= headers, .nheads= extra ? 4 : 3}, nullptr);
}
static bool visitor(src *s, bool renew, char out[tokenmax + 1]) {
 static token saved;
 static i64 until;
 static int uses;
 mlock(&saved.lock);
 defer munlock(&saved.lock);
 if(monoms() >= until || uses >= 500 || (renew && !strcmp(out, saved.text))) {
  jdoc *doc= post(s, "https://youtubei.googleapis.com/youtubei/v1/visitor_id?prettyPrint=false", textfrom("{\"context\":{\"client\":{" vision "}}}"), nullptr);
  if(!doc) return false;
  textcopyz(saved.text, jsonfield(dig(jroot(doc), "responseContext"), "visitorData"));
  jfree(doc);
  until= monoms() + 3000000;
  uses= 0;
 }
 ++uses;
 memcpy(out, saved.text, strlen(saved.text) + 1);
 return true;
}
static jdoc *ask(src *s, strview id, bool renew, char who[tokenmax + 1]) {
 char header[tokenmax + 32];
 json b= {};
 if(!visitor(s, renew, who)) return nullptr;
 snprintf(header, sizeof(header), "X-Goog-Visitor-Id: %s", who);
 add(&b, "{\"videoId\":");
 quote(&b, id);
 add(&b, ",\"context\":{\"client\":{" vision ",\"visitorData\":\"%s\"}}}", who);
 const strview extra= textfrom(header);
 jdoc *doc= post(s, "https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false", jsonview(&b), &extra);
 free(b.data);
 if(!doc || textis(jsonfield(dig(jroot(doc), "playabilityStatus"), "status"), "OK")) return doc;
 lose(s, noaccess, htmlfind(jsonfield(dig(jroot(doc), "playabilityStatus"), "reason"), "your age") ? aged : "player denied");
 jfree(doc);
 return nullptr;
}
jdoc *ytplayer(src *s, strview id) {
 char who[tokenmax + 1]= "";
 return ask(s, id, false, who);
}
static u64 rankof(jval *f) {
 const u64 itag= juintv(jget(f, "itag"));
 return (itag == 251 || itag == 140) && !jistrue(jget(f, "isDrc")) ? itag : 0;
}
static u64 direct(jval *f) { return jsonfield(f, "url").size && jsonfield(f, "contentLength").size ? rankof(f) : 0; }
uz ytoptions(jval *root, trackopt options[32]) {
 uz count= 0, i, n;
 jval *f;
 jarreach(dig(root, "streamingData", "adaptiveFormats"), i, n, f) {
  jval *audio= jget(f, "audioTrack");
  const strview id= jsonfield(audio, "id"), name= jsonfield(audio, "displayName");
  uz j= 0;
  while(j < count && !textequal(options[j].id, id)) ++j;
  if(j < count || count == 32 || !id.size || !name.size || !direct(f)) continue;
  options[count++]= (trackopt){.id= id, .name= name, .main= jistrue(jget(audio, "audioIsDefault")), .dubbed= jistrue(jget(audio, "isAutoDubbed"))};
 }
 return count > 1 ? count : 0;
}
static strview maintrack(jval *formats) {
 strview wanted= {};
 uz i, n;
 jval *f;
 jarreach(formats, i, n, f) {
  jval *audio= jget(f, "audioTrack");
  if(!wanted.size || jistrue(jget(audio, "audioIsDefault"))) wanted= jsonfield(audio, "id");
 }
 return wanted;
}
static bool fromvision(src *s, strview id, strview wanted) {
 char who[tokenmax + 1]= "";
 jdoc *doc= ask(s, id, false, who);
 defer jfree(doc);
 for(bool renew= false;; renew= true) {
  jval *formats= dig(jroot(doc), "streamingData", "adaptiveFormats"), *f;
  strview url= jsonfield(jfirst(formats), "url");
  if(!doc) return false;
  if(htmlfind(url, "52227522")) {
   if(renew) return lose(s, noaccess, "visitor in limited experiment");
   jfree(doc);
   doc= ask(s, id, true, who);
   continue;
  }
  if(!wanted.size) wanted= maintrack(formats);
  u64 top= 0;
  uz i, n;
  url= (strview){};
  jarreach(formats, i, n, f) {
   const u64 rank= direct(f);
   if(rank <= top || (wanted.size && !textequal(jsonfield(jget(f, "audioTrack"), "id"), wanted))) continue;
   top= rank;
   url= jsonfield(f, "url");
  }
  return publish(s, url, false);
 }
}
static bool cipher(src *s, const char *action, json *body, char *out, uz cap, const char *key) {
 const strview headers[]= {textfrom("Content-Type: application/json")};
 char url[64];
 snprintf(url, sizeof(url), "https://cipher.kikkia.dev/%s", action);
 jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url), .agent= textfrom(useragent), .body= jsonview(body), .headers= headers, .nheads= 1}, nullptr);
 free(body->data);
 if(!doc) return false;
 jval *value= jget(jroot(doc), key);
 const char *text= jstrv(value);
 if(text) snprintf(out, cap, "%s", text);
 else snprintf(out, cap, "%lu", juintv(value));
 jfree(doc);
 return strlen(out) > 1 || refused(s, "cipher service failed");
}
static strview field(strview form, const char *key, char *out, uz cap) {
 uz size;
 return urldecode(param(form, key), out, cap, &size, true) ? (strview){out, size} : (strview){};
}
static bool fromtv(src *s, strview id, uz client, strview wanted) {
 static const struct {
  const char *name, *version, *agent;
 } kinds[]= {
 [tv]= {"TVHTML5", "5.20260707", "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version"},
 [cast]= {"TVHTML5_CAST", "7.20190924", "Mozilla/5.0 (Linux; Android) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36 CrKey/1.54.248666"},
 };
 char bearer[tokenmax]= "", url[8192], name[64], script[128], sts[32], version[64], sig[1024], key[32];
 if(client == tv && !ytauth(s, bearer)) return false;
 snprintf(url, sizeof(url), "https://www.youtube.com/embed/%.*s", (int)id.size, id.data);
 if(!scrape(s, url, "\"jsUrl\":\"/s/player/", "/", name, sizeof(name))) return false;
 snprintf(script, sizeof(script), "https://www.youtube.com/s/player/%s/player_ias_tcl.vflset/en_US/base.js", name);
 json b= {};
 add(&b, "{\"player_url\":\"%s\"}", script);
 if(!cipher(s, "get_sts", &b, sts, sizeof(sts), "sts")) return false;
 b= (json){};
 add(&b,
     "{\"videoId\":\"%.*s\",\"playbackContext\":{\"contentPlaybackContext\":{\"signatureTimestamp\":%s}},\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\","
     "\"userAgent\":\"%s\",\"hl\":\"en\",\"gl\":\"US\"},"
     "\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true}}}",
     (int)id.size, id.data, sts, kinds[client].name, kinds[client].version, kinds[client].agent);
 snprintf(version, sizeof(version), "X-YouTube-Client-Version: %s", kinds[client].version);
 const strview headers[]= {textfrom("Content-Type: application/json"), textfrom("X-YouTube-Client-Name: 7"), textfrom(version), textfrom(bearer)};
 jdoc *doc= pulljson(s,
                     (fetchreq){.url= textfrom("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"),
                                .agent= textfrom(kinds[client].agent),
                                .body= jsonview(&b),
                                .headers= headers,
                                .nheads= *bearer ? 4 : 3},
                     nullptr);
 free(b.data);
 defer jfree(doc);
 jval *root= jroot(doc), *formats= dig(root, "streamingData", "adaptiveFormats"), *f, *best= nullptr;
 if(!doc) return false;
 if(!textis(jsonfield(jget(root, "playabilityStatus"), "status"), "OK")) return lose(s, noaccess, "player denied");
 if(!wanted.size) wanted= maintrack(formats);
 uz i, n;
 jarreach(formats, i, n, f) if(rankof(f) == 251 && (!wanted.size || textequal(jsonfield(jget(f, "audioTrack"), "id"), wanted))) best= f;
 strview link= jsonfield(best, "url"), form= jsonfield(best, "signatureCipher");
 if(!form.size) form= jsonfield(best, "cipher");
 if(!form.size && !htmlfind(link, "?n=") && !htmlfind(link, "&n=")) return publish(s, link, false);
 if(form.size) link= field(form, "url", url, sizeof(url));
 b= (json){};
 add(&b, "{\"player_url\":\"%s\",\"stream_url\":", script);
 quote(&b, link);
 if(form.size) {
  const strview nameof= field(form, "sp", key, sizeof(key));
  pair(&b, "encrypted_signature", field(form, "s", sig, sizeof(sig)));
  pair(&b, "signature_key", nameof.size ? nameof : textfrom("sig"));
 }
 add(&b, "}");
 return cipher(s, "resolve_url", &b, url, sizeof(url), "resolved_url") && publish(s, textfrom(url), false);
}
bool ytmedia(src *s, strview id, u32 attempt, strview wanted) {
 bool ok= unsupported(s, "no youtube client for this attempt"), old= false;
 for(uz i= 0; i < nclients; ++i) {
  const i64 begun= monoms();
  if(attempt && clients[i] != visionos) continue;
  ok= clients[i] == visionos ? fromvision(s, id, wanted) : fromtv(s, id, clients[i], wanted);
  const bool stop= ok || gaveup(s->cancel) || monoms() >= s->until, last= attempt || i + 1 == nclients;
  logline(logdebug, "youtube", "%s · %.*s%s%s · %s%s%s", names[clients[i]], (int)id.size, id.data, ok ? "" : " · ", ok ? "" : *s->why, logms(monoms() - begun).text,
          stop || last ? "" : " · trying ", stop || last ? "" : names[clients[i + 1]]);
  old|= !ok && *s->why == aged;
  if(stop) break;
 }
 return ok || (old && lose(s, noaccess, aged));
}
bool ytclients(strview list) {
 for(nclients= 0; list.size && nclients < countof(clients); ++nclients) {
  const strview name= texttrim(textsplit(&list, ','));
  uz i= 0;
  while(i < countof(names) && !textis(name, names[i])) ++i;
  if(i == countof(names)) return false;
  clients[nclients]= i;
 }
 return true;
}
