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
[[nodiscard]] jdoc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video);
[[nodiscard]] jdoc *ytplayer(src *s, strview id);
bool ytisid(strview id);
strview yttext(jval *node, char out[1024]);
strview ytbullet(strview *rest);
strview ytimage(jval *node);
int64_t ytclock(strview text);
bool ytfinite(jval *node);
bool ytvideo(jval *node, song *t);
bool ytlockup(jval *node, song *t);
void ytadd(src *s, const song *t);
jval *ytfind(jval *node, const char *key);
jval *yttab(jval *tabs);
bool ytrow(jval *node, song *t);
strview ytartists(jval *runs, char out[1024]);
bool ytplaylist(src *s, strview id, strview video, int64_t position_ms);
bool ytalbum(src *s, strview id);
bool ytartist(src *s, strview channel, bool radio);
bool ytrelated(src *s, strview video);
size_t ytoptions(jval *root, trackopt options[32]);
