// SPDX-License-Identifier: Apache-2.0
#include "close-policy.h"
bool close_stops_retry(uint16_t code) { return code == 4004 || code == 4014 || code == 4021 || code == 4022; }
const char *voice_close_reason(uint16_t code) {
 switch(code) {
 case 4001: return "unknown opcode";
 case 4002: return "failed to decode payload";
 case 4003: return "not authenticated";
 case 4004: return "authentication failed";
 case 4005: return "already authenticated";
 case 4006: return "session no longer valid";
 case 4009: return "session timeout";
 case 4011: return "server not found";
 case 4012: return "unknown protocol";
 case 4014: return "disconnected from channel";
 case 4015: return "voice server crashed";
 case 4016: return "unknown encryption mode";
 case 4017: return "dave protocol required";
 case 4020: return "bad request";
 case 4021: return "rate limited";
 case 4022: return "call terminated";
 }
 return "closed";
}
