// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../sources.h"
typedef struct song {
 strview id, title, author, artwork;
 int64_t length_ms, position_ms;
 bool music;
 char titletext[1024], authortext[1024];
} song;
typedef enum ytclient { ytweb, ytremix, ytembedded } ytclient;
bool ytconfigure(strview clients, const char *token);
bool ytclients(strview list);
[[nodiscard]] char *ytlogin(void);
bool ytauth(src *s, char header[tokenmax]);
[[nodiscard]] yyjson_doc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video);
[[nodiscard]] yyjson_doc *ytplayer(src *s, strview id);
bool ytisid(strview id);
strview yttext(yyjson_val *node, char out[1024]);
strview ytbullet(strview *rest);
strview ytimage(yyjson_val *node);
int64_t ytclock(strview text);
bool ytfinite(yyjson_val *node);
bool ytvideo(yyjson_val *node, song *t);
bool ytlockup(yyjson_val *node, song *t);
bool ytadd(src *s, const song *t);
yyjson_val *ytfind(yyjson_val *node, const char *key);
yyjson_val *yttab(yyjson_val *tabs);
bool ytrow(yyjson_val *node, song *t);
strview ytartists(yyjson_val *runs, char out[1024]);
bool ytplaylist(src *s, strview id, strview video, int64_t position_ms);
bool ytalbum(src *s, strview id);
bool ytartist(src *s, strview channel, bool radio);
bool ytrelated(src *s, strview video);
size_t ytoptions(yyjson_val *root, trackopt options[32]);
