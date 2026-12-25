#include "db.h"
#include "handlers.h"
#include "index.h"
#include "loader.h"
#include "static.h"
#include <event2/event.h>
#include <event2/http.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

static const char *env_or(const char *k,
                          const char *d) {
  const char *v = getenv(k);
  return (v && *v) ? v : d;
}

static void on_stop(evutil_socket_t sig,
                    short what, void *arg) {
  (void)sig;
  (void)what;
  event_base_loopbreak((struct event_base *)arg);
}

int main(void) {
  const char *dbpath =
      env_or("OJHUB_DB", "ojhub.db");
  const char *addr =
      env_or("OJHUB_ADDR", "127.0.0.1");
  int port = atoi(env_or("OJHUB_PORT", "8080"));
  long maxc =
      atol(env_or("OJHUB_MAX_COMM", "8192"));

  /* Go игнорирует SIGPIPE сам. В C запись в
   * закрытый сокет убьёт процесс на
   * BSD/bionic/musl. */
  signal(SIGPIPE, SIG_IGN);

  handlers_init(maxc > 0 ? (size_t)maxc : 0);
  if (db_open(dbpath) != 0)
    return 1;
  static_init(getenv("IMGS"), getenv("VERS_DIR"));

  struct event_base *base = event_base_new();
  struct evhttp *http =
      base ? evhttp_new(base) : NULL;
  if (!http) {
    fprintf(stderr, "libevent init failed\n");
    return 1;
  }

  /* Значения по умолчанию в libevent слишком
   * щедрые: 6 МБ тела принималось без вопросов.
   */
  evhttp_set_max_body_size(http, 128 * 1024);
  evhttp_set_max_headers_size(http, 16 * 1024);
  evhttp_set_timeout(http, 15);

  if (evhttp_bind_socket(
          http, addr, (ev_uint16_t)port) != 0) {
    fprintf(stderr, "bind %s:%d failed\n", addr,
            port);
    return 1;
  }

  evhttp_set_cb(http,
                "/server/133/send/comment.php",
                h_comment_send, NULL);
  evhttp_set_cb(
      http, "/server/133/send/commentModify.php",
      h_comment_modify, NULL);
  evhttp_set_cb(http,
                "/server/133/delete/comment.php",
                h_comment_delete, NULL);
  evhttp_set_cb(
      http, "/server/133/content/fetchComms.php",
      h_fetch_comms, NULL);
  evhttp_set_cb(http, "/", h_index, NULL);
  evhttp_set_cb(http, "/loader", h_loader, NULL);
  evhttp_set_gencb(
      http, h_static,
      NULL); /* статика: всё, что не API */

  struct event *si =
      evsignal_new(base, SIGINT, on_stop, base);
  struct event *st =
      evsignal_new(base, SIGTERM, on_stop, base);
  event_add(si, NULL);
  event_add(st, NULL);

  printf("> ojhub-powerC listening on %s:%d, "
         "db=%s\n",
         addr, port, dbpath);
  event_base_dispatch(base);

  event_free(si);
  event_free(st);
  evhttp_free(http);
  event_base_free(base);
  db_close();
  return 0;
}
