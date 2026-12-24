// SPDX-License-Identifier: Apache-2.0
#include "log.h"
#include "youtube.h"
#include <stdio.h>
#define app "client_id=861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com"
#define secret "&client_secret=SboVhoG9s0rNafixCSGGKXAT"
static char refresh[1024];
static yyjson_doc *post(src *s, const char *url, const char *form) {
 const strview headers[] = {textfrom("Content-Type: application/x-www-form-urlencoded")};
 long code;
 httpreply *reply = pull(s, (fetchreq){.url = textfrom(url), .body = textfrom(form), .headers = headers, .headercount = 1}, &code);
 return reply ? jsontake(reply) : nullptr;
}
char *ytlogin(void) {
 const char *why = "device login unavailable";
 src s = {.until = INT64_MAX, .why = &why};
 char form[2048], *token = nullptr;
 yyjson_doc *doc = post(&s, "https://oauth2.googleapis.com/device/code", app "&scope=http%3A%2F%2Fgdata.youtube.com%20https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fyoutube");
 yyjson_val *root = yyjson_doc_get_root(doc);
 const strview device = jsonfield(root, "device_code"), code = jsonfield(root, "user_code"), url = jsonfield(root, "verification_url");
 int64_t interval = jsonint(root, "interval"), left = jsonint(root, "expires_in");
 snprintf(form, sizeof(form), app secret "&device_code=%.*s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code", (int)device.size, device.data);
 if(device.size) logline(loginfo, "youtube", "sign in at %.*s · %.*s", (int)url.size, url.data, (int)code.size, code.data);
 yyjson_doc_free(doc);
 for(bool wait = device.size; wait && left > 0; left -= interval) {
  thrd_sleep(&(struct timespec){.tv_sec = interval}, nullptr);
  doc = post(&s, "https://oauth2.googleapis.com/token", form);
  root = yyjson_doc_get_root(doc);
  const strview found = jsonfield(root, "refresh_token"), reason = jsonfield(root, "error");
  const bool slow = textis(reason, "slow_down");
  if(found.size) token = strndup(found.data, found.size);
  interval += slow ? 5 : 0;
  wait = !token && (slow || textis(reason, "authorization_pending"));
  if(reason.size) why = wait ? "code expired" : "denied";
  yyjson_doc_free(doc);
 }
 if(!token) logline(logerror, "youtube", "login failed · %s", why);
 return token;
}
bool ytauth(src *s, char header[tokenmax]) {
 static mtx_t lock;
 static char bearer[tokenmax];
 static int64_t until;
 if(!*refresh) return false;
 mtx_lock(&lock);
 const int64_t now = mono_ms();
 if(now >= until) {
  char form[2048];
  snprintf(form, sizeof(form), app secret "&refresh_token=%s&grant_type=refresh_token", refresh);
  yyjson_doc *doc = post(s, "https://oauth2.googleapis.com/token", form);
  yyjson_val *root = yyjson_doc_get_root(doc);
  const strview access = jsonfield(root, "access_token"), reason = jsonfield(root, "error");
  if(access.size) {
   snprintf(bearer, sizeof(bearer), "Authorization: Bearer %.*s", (int)access.size, access.data);
   until = now + (jsonint(root, "expires_in") - 60) * 1000;
  } else {
   logline(logwarn, "youtube", "token refresh failed · %.*s · %s", (int)reason.size, reason.data, log_ms(mono_ms() - now).text);
  }
  yyjson_doc_free(doc);
 }
 const bool ok = now < until;
 memcpy(header, bearer, ok ? strlen(bearer) + 1 : 0);
 mtx_unlock(&lock);
 return ok || lose(s, noaccess, "token refresh failed");
}
bool ytconfigure(strview clients, const char *token) {
 snprintf(refresh, sizeof(refresh), "%s", token);
 return ytclients(clients);
}
