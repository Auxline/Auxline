// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "codec/input.h"
#include "webcurl.h"
#define webfields "User-Agent: " useragent "\r\nAccept: */*\r\nAccept-Encoding: identity\r\n"
mediastatus weberror(mediastatus stop, webrc rc);
webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check, int64_t wait);
mediastatus openhttp(strview url, mediain **out);
mediastatus wrapstripe(mediain **io, strview id, const char *master);
mediastatus hlsstart(strview url, mediain **out);
mediastatus openlive(strview url, stopflag *cancel, int64_t deadline_ns, mediain **out);
