// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
static constexpr int bad_socket = -1;
static constexpr size_t http_max_fields = 256;
static constexpr size_t http_max_head = 65536;
typedef struct {
 const uint8_t *data;
 size_t len;
} webcurl_bytes;
typedef struct {
 webcurl_bytes name;
 webcurl_bytes value;
} webcurl_field;
typedef enum : int {
 wc_more,
 wc_headers,
 wc_body,
 wc_done,
 wc_message,
 wc_ping,
 wc_pong,
 wc_close,
 wc_ok,
 wc_want_read,
 wc_want_write,
 wc_eof,
 wc_invalid,
 wc_limit,
 wc_nomem,
 wc_io_error,
 wc_tls_error,
 wc_timeout
} webcurl_result;
typedef struct webcurl_http webcurl_http;
typedef struct webcurl_http_head {
 bool request;
 webcurl_bytes method;
 webcurl_bytes target;
 unsigned status;
 unsigned minor_version;
 const webcurl_field *fields;
 size_t field_count;
 bool chunked;
 bool close_delimited;
 bool has_length;
 uint64_t content_length;
 bool icy;
} webcurl_http_head;
size_t webcurl_http_find(const webcurl_http_head *head, const char *name, webcurl_bytes *value);
bool http_has_token(webcurl_bytes value, const char *token);
typedef enum : int { wc_ws_client, wc_ws_server } webcurl_ws_role;
typedef struct webcurl_ws webcurl_ws;
typedef struct {
 uint8_t opcode;
 webcurl_bytes data;
} webcurl_ws_event;
typedef struct webcurl_stream webcurl_stream;
struct ssl_ctx_st;
[[nodiscard]] struct ssl_ctx_st *tls_client_ctx(void);
[[nodiscard]] webcurl_stream *stream_connect(const struct sockaddr *address, socklen_t address_len, struct ssl_ctx_st *ctx, const char *host, webcurl_result *result);
int listener_open(const struct sockaddr *address, socklen_t address_len, int backlog, webcurl_result *result);
[[nodiscard]] webcurl_stream *listener_accept(int listener, webcurl_result *result);
void stream_free(webcurl_stream *s);
void socket_close(int socket);
int webcurl_stream_fd(const webcurl_stream *s);
webcurl_result stream_progress(webcurl_stream *s);
webcurl_result webcurl_stream_read(webcurl_stream *s, uint8_t *buf, size_t cap, size_t *n);
webcurl_result webcurl_stream_write(webcurl_stream *s, webcurl_bytes data, size_t *n);
int64_t webcurl_now_ms(void);
webcurl_result webcurl_stream_wait(webcurl_stream *s, webcurl_result interest, int64_t deadline_ms);
typedef struct webcurl_loop webcurl_loop;
enum { wc_readable = 1, wc_writable = 2, wc_hangup = 4, wc_error = 8 };
typedef struct {
 uint64_t token;
 uint32_t flags;
} webcurl_event;
[[nodiscard]] webcurl_loop *webcurl_loop_create(void);
void webcurl_loop_free(webcurl_loop *loop);
webcurl_result webcurl_loop_add(webcurl_loop *loop, int fd, uint64_t token, uint32_t interest);
webcurl_result webcurl_loop_modify(webcurl_loop *loop, int fd, uint64_t token, uint32_t interest);
webcurl_result webcurl_loop_remove(webcurl_loop *loop, int fd);
webcurl_result webcurl_loop_wake(webcurl_loop *loop);
webcurl_result webcurl_loop_wait(webcurl_loop *loop, webcurl_event *out, size_t cap, size_t *count, int64_t deadline_ms);
typedef struct webcurl_http_client webcurl_http_client;
typedef struct {
 webcurl_bytes method, target, body;
 const webcurl_field *fields;
 size_t field_count;
} webcurl_request;
[[nodiscard]] webcurl_http_client *http_client_create(webcurl_stream *stream, size_t max_head, uint64_t max_body, size_t max_request, size_t read_capacity);
void http_client_free(webcurl_http_client *client);
webcurl_result client_allow_icy(webcurl_http_client *client);
webcurl_result http_client_begin(webcurl_http_client *client, const webcurl_request *request);
webcurl_result http_client_step(webcurl_http_client *client, webcurl_bytes *body);
[[nodiscard]] const webcurl_http_head *http_client_head(const webcurl_http_client *client);
bool http_client_reusable(const webcurl_http_client *client);
int http_client_fd(const webcurl_http_client *client);
typedef struct ws_link ws_link;
static inline bool ws_code_valid(uint16_t code) { return (code >= 1000 && code <= 1014 && code != 1004 && code != 1005 && code != 1006) || (code >= 3000 && code <= 4999); }
void gateway_ws_free(ws_link *connection);
webcurl_result ws_conn_send(ws_link *connection, uint8_t opcode, webcurl_bytes data);
webcurl_result ws_conn_flush(ws_link *connection);
webcurl_result ws_conn_recv(ws_link *connection, webcurl_ws_event *event);
size_t ws_conn_queued(const ws_link *connection);
typedef struct http_server_conn http_server_conn;
[[nodiscard]] http_server_conn *http_server_create(webcurl_stream *stream, size_t max_head, uint64_t max_body, size_t reply_cap, size_t read_capacity);
void http_server_free(http_server_conn *conn);
int http_server_fd(const http_server_conn *conn);
webcurl_result http_receive(http_server_conn *conn, webcurl_bytes *body);
[[nodiscard]] const webcurl_http_head *http_server_head(const http_server_conn *conn);
webcurl_result http_respond(http_server_conn *conn, unsigned status, webcurl_bytes reason, webcurl_bytes mime, webcurl_bytes body, bool close);
webcurl_result http_upgrade(http_server_conn *conn, webcurl_bytes protocol);
webcurl_result http_server_flush(http_server_conn *conn);
[[nodiscard]] ws_link *http_take_ws(http_server_conn *conn, size_t max_message, size_t queue_capacity, size_t read_capacity);
static constexpr size_t url_host_max = 253;
static constexpr size_t target_max = 8192;
typedef struct {
 char host[url_host_max + 1];
 char target[target_max + 1];
 uint16_t port;
 bool tls, ipv6;
} webcurl_url;
bool webcurl_url_parse(webcurl_bytes value, webcurl_url *out);
bool url_redirect(const webcurl_url *base, webcurl_bytes location, webcurl_url *out);
webcurl_result webcurl_url_authority(const webcurl_url *url, char *out, size_t capacity, size_t *written);
typedef struct {
 struct sockaddr_storage address;
 socklen_t length;
} webcurl_address;
typedef bool (*address_policy)(const webcurl_url *url, const webcurl_address *address);
webcurl_result webcurl_url_resolve(const webcurl_url *url, address_policy policy, webcurl_address *out, size_t capacity, size_t *count);
typedef struct ws_client_upgrade ws_client_upgrade;
[[nodiscard]] ws_client_upgrade *upgrade_create(webcurl_stream *stream, webcurl_bytes host, webcurl_bytes target, size_t head_capacity, size_t read_capacity);
void upgrade_free(ws_client_upgrade *upgrade);
int upgrade_fd(const ws_client_upgrade *upgrade);
webcurl_result upgrade_step(ws_client_upgrade *upgrade);
[[nodiscard]] ws_link *upgrade_take(ws_client_upgrade *upgrade, size_t max_message, size_t queue_capacity, size_t read_capacity);
bool http_reusable(const http_server_conn *conn);
