#include "handlers.h"
#include "cache.h"
#include "comms.h"
#include "db.h"
#include "ratelimit.h"
#include "util.h"
#include <event2/buffer.h>
#include <event2/http.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static size_t g_max_comm = 8192;

void handlers_init(size_t max_comm) {
  if (max_comm)
    g_max_comm = max_comm;
}

/* Параметры: тело POST и query. Тело важнее
 * query, как r.FormValue в Go. */
typedef struct {
  KVs body, query;
} Args;

static void args_load(struct evhttp_request *req,
                      Args *a) {
  memset(a, 0, sizeof *a);
  const struct evhttp_uri *uri =
      evhttp_request_get_evhttp_uri(req);
  const char *q =
      uri ? evhttp_uri_get_query(uri) : NULL;
  if (q)
    kvs_parse(&a->query, q);

  struct evbuffer *in =
      evhttp_request_get_input_buffer(req);
  size_t n = evbuffer_get_length(in);
  if (n) {
    char *s = malloc(n + 1);
    if (!s)
      abort();
    evbuffer_copyout(in, s, n);
    s[n] = 0;
    kvs_parse(&a->body, s);
    free(s);
  }
}

static void args_free(Args *a) {
  kvs_free(&a->body);
  kvs_free(&a->query);
}

static const char *nz(const char *s) {
  return s ? s : "";
}

static const char *arg_any(const Args *a,
                           const char *k) {
  const char *v = kvs_get(&a->body, k);
  return v ? v : kvs_get(&a->query, k);
}

static const char *arg_query(const Args *a,
                             const char *k) {
  return kvs_get(&a->query, k);
}

/* Отсутствующее или нечисловое значение -> 0 (как
 * Atoi с дефолтом 0 в openGo). */
static long long ll_or0(const char *s) {
  long long v = 0;
  (void)parse_int(s, &v);
  return v;
}

static void reply(struct evhttp_request *req,
                  int code, const char *body,
                  size_t len) {
  /* Явный text/plain: libevent по умолчанию
   * ставит text/html, а commentModify отдаёт
   * сырой текст. */
  struct evkeyvalq *oh =
      evhttp_request_get_output_headers(req);
  evhttp_add_header(oh, "Content-Type",
                    "text/plain; charset=utf-8");
  evhttp_add_header(oh, "X-Content-Type-Options",
                    "nosniff");
  struct evbuffer *b = evbuffer_new();
  evbuffer_add(b, body, len);
  evhttp_send_reply(
      req, code, code == 200 ? "OK" : "Error", b);
  evbuffer_free(b);
}

static void reply_s(struct evhttp_request *req,
                    int code, const char *s) {
  reply(req, code, s, strlen(s));
}

static void cors(struct evhttp_request *req) {
  evhttp_add_header(
      evhttp_request_get_output_headers(req),
      "Access-Control-Allow-Origin", "*");
}

static int method_is(struct evhttp_request *req,
                     enum evhttp_cmd_type m) {
  if (evhttp_request_get_command(req) == m)
    return 1;
  reply_s(req, 405, "Method Not Allowed");
  return 0;
}

static const char *
user_token(struct evhttp_request *req,
           const Args *a) {
  const char *h = evhttp_find_header(
      evhttp_request_get_input_headers(req),
      "User-Token");
  return (h && *h) ? h : nz(arg_any(a, "token"));
}

static const char *
device_token(struct evhttp_request *req,
             const Args *a) {
  const char *h = evhttp_find_header(
      evhttp_request_get_input_headers(req),
      "Device-Static");
  return (h && *h) ? h : nz(arg_any(a, "device"));
}

/* RequireDevice: при успехе u заполнен,
 * освобождает вызывающий код. */
static int
require_device(struct evhttp_request *req,
               const Args *a, User *u) {
  const char *token = user_token(req, a);
  const char *dev = device_token(req, a);
  int rc = -1;
  if (*token && *dev)
    rc = db_user_by_token_device(token, dev, u);
  if (rc == 1 && u->activated)
    return 1;
  reply_s(req, 200, "Access denied");
  return 0;
}

void h_comment_send(struct evhttp_request *req,
                    void *ctx) {
  (void)ctx;
  Args a;
  User u;
  Buf esc;
  int limited = 0;

  memset(&u, 0, sizeof u);
  memset(&esc, 0, sizeof esc);
  if (!method_is(req, EVHTTP_REQ_POST))
    return;
  args_load(req, &a);

  if (!require_device(req, &a, &u))
    goto out;

  limited = rl_limited(u.id, time(NULL));

  long long channel = comms_channel_normalize(
      ll_or0(arg_any(&a, "type")));
  long long id = ll_or0(arg_any(&a, "ide"));
  if (id == 0) {
    reply_s(req, 400, "Invalid id");
    goto out;
  }

  const char *raw = nz(arg_any(&a, "text"));
  size_t rawlen = strlen(raw);
  if (rawlen > g_max_comm) {
    reply_s(req, 200, "-4");
    goto out;
  }
  esc = html_escape(raw, rawlen);
  if (esc.len < 10) {
    reply_s(req, 200, "-4");
    goto out;
  }

  if (!limited) {
    char *b64 = b64_encode(
        (const unsigned char *)esc.p, esc.len);
    int rc =
        comms_add(u.id, id, b64,
                  (long long)time(NULL), channel);
    free(b64);
    if (rc != 0) {
      reply_s(req, 500, "Failed to save comment");
      goto out;
    }
    rl_mark(u.id, time(NULL), 300);
  }

  int err = 0;
  char *json =
      comms_get_json(channel, id, 0, &err);
  if (!json)
    reply_s(req, 500, "Failed to get comments");
  else
    reply_s(req, 200, json);
  free(json);

out:
  buf_free(&esc);
  user_free(&u);
  args_free(&a);
}

void h_comment_modify(struct evhttp_request *req,
                      void *ctx) {
  (void)ctx;
  Args a;
  User u;
  Comm c;
  memset(&u, 0, sizeof u);
  memset(&c, 0, sizeof c);
  if (!method_is(req, EVHTTP_REQ_POST))
    return;
  args_load(req, &a);

  if (!require_device(req, &a, &u))
    goto out;
  cors(req);

  long long id = 0;
  if (parse_int(arg_any(&a, "id"), &id) != 0) {
    reply_s(req, 400, "Invalid id");
    goto out;
  }

  /* длина проверяется до экранирования, как в
   * openGo */
  const char *textPre = nz(arg_any(&a, "text"));
  size_t tl = strlen(textPre);
  if (tl < 10 || tl > g_max_comm) {
    reply_s(req, 200, "-4");
    goto out;
  }

  int rc = db_comm_by_id(id, &c);
  if (rc < 0) {
    reply_s(req, 500, "Failed to load comment");
    goto out;
  }
  if (rc == 0 ||
      (c.userId != u.id && u.priority == 0)) {
    reply_s(req, 200, "-3");
    goto out;
  }

  Buf esc = html_escape(textPre, tl);
  char *b64 = b64_encode(
      (const unsigned char *)esc.p, esc.len);
  int ok = db_comm_update_text(id, b64) == 0;
  free(b64);
  buf_free(&esc);
  if (!ok) {
    reply_s(req, 500, "Failed to update comment");
    goto out;
  }

  comms_cache_drop(c.channel, c.whereIz);
  reply(req, 200, textPre, tl);

out:
  comm_free(&c);
  user_free(&u);
  args_free(&a);
}

void h_comment_delete(struct evhttp_request *req,
                      void *ctx) {
  (void)ctx;
  Args a;
  User u;
  Comm c;
  memset(&u, 0, sizeof u);
  memset(&c, 0, sizeof c);
  args_load(req, &a);

  if (!require_device(req, &a, &u))
    goto out;
  cors(req);

  long long id = 0;
  if (parse_int(arg_query(&a, "ide"), &id) != 0) {
    reply_s(req, 400, "Invalid id");
    goto out;
  }

  int rc = db_comm_by_id(id, &c);
  if (rc < 0) {
    reply_s(req, 500, "Failed to load comment");
    goto out;
  }
  if (rc == 0 ||
      (c.userId != u.id && u.priority == 0)) {
    reply_s(req, 200, "-1");
    goto out;
  }

  /* канал берём из комментария, а не из
   * параметра type */
  if (db_comm_delete(id, comms_like_channel(
                             c.channel)) != 0) {
    reply_s(req, 500, "Failed to delete comment");
    goto out;
  }
  comms_cache_drop(c.channel, c.whereIz);

  char idbuf[32];
  snprintf(idbuf, sizeof idbuf, "%lld", id);
  reply_s(req, 200, idbuf);

out:
  comm_free(&c);
  user_free(&u);
  args_free(&a);
}

void h_fetch_comms(struct evhttp_request *req,
                   void *ctx) {
  (void)ctx;
  Args a;
  args_load(req, &a);

  long long channel =
      ll_or0(arg_query(&a, "type"));
  long long id = ll_or0(arg_query(&a, "id"));
  long long page = ll_or0(arg_query(&a, "page"));

  int err = 0;
  char *json =
      comms_get_json(channel, id, page, &err);
  if (!json)
    reply_s(req, 500,
            "Failed to get comments: "
            "database error");
  else
    reply_s(req, 200, json);
  free(json);
  args_free(&a);
}
