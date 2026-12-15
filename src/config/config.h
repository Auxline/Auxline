// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../log/log.h"
#include <stddef.h>
#include <stdint.h>
typedef struct config {
 uint16_t port;
 bool listen_all;
 char *password;
 char **sources;
 size_t source_count;
 char **clients;
 size_t client_count;
 bool oauth;
 bool lyrics;
 char *token;
 loglevel log_level;
 unsigned int search_limit;
 unsigned int playlist_limit;
 unsigned int opus_bitrate;
 unsigned int filter_ramp_ms;
 unsigned int seek_ramp_ms;
 unsigned int pause_ramp_ms;
 uint16_t filters;
} config;
bool config_load(config **out, const char **error);
bool config_set_token(config *config, char *token, const char **error);
void config_free(config *config);
