// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "codec/demux.h"
#include "webcurl.h"
#define webfields "User-Agent: " useragent "\r\nAccept: */*\r\nAccept-Encoding: identity\r\n"
mstatus weberror(mstatus stop, webrc rc);
webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check);
mstatus openhttp(strview url, mediain **out);
mstatus wrapstrip(mediain **io, strview id, const char *master);
mstatus hlsstart(strview url, mediain **out);
