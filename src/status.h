// SPDX-License-Identifier: Apache-2.0
#pragma once
static inline const char *httpreason(unsigned int status) {
 switch(status) {
 case 200: return "OK";
 case 204: return "No Content";
 case 400: return "Bad Request";
 case 401: return "Unauthorized";
 case 404: return "Not Found";
 case 409: return "Conflict";
 case 500: return "Internal Server Error";
 case 502: return "Bad Gateway";
 case 503: return "Service Unavailable";
 default: return "";
 }
}
