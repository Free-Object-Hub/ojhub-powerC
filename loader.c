#include "loader.h"
#include "util.h"
#include <event2/buffer.h>
#include <event2/keyvalq_struct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define DEFAULT_VER "0.99.2"
#define STABLE_MARK "0.97.7"
#define COOKIE_AGE 31536000 /* 60*60*24*365 */

static const Asset CSS_099[] = {
    {"main.css", "?ver=24", 0},
};
static const Asset JS_099[] = {
    {"core.min.js", "?ver=42", 1},
};
static const Asset CSS_096[] = {
    {"main.css", "?ver=18", 0},
    {"window.css", "?ver=18", 0},
};
static const Asset JS_096[] = {
    {"ojhub.js", "?ver=19&helper", 1},
};

/* Только две версии, новые сверху, как в openGo
 */
static const ClientVer VERSIONS[] = {
    {"0.99.2", "?? ??? 2026", "", "dev",
     "working", CSS_099, NELEM(CSS_099), JS_099,
     NELEM(JS_099)},
    {"0.96.3", "12 Sep 2025", "wiki isnt working",
     "archived", "working", CSS_096,
     NELEM(CSS_096), JS_096, NELEM(JS_096)},
};

const ClientVer *loader_find(const char *ver) {
  if (!ver)
    return NULL;
  for (size_t i = 0; i < NELEM(VERSIONS); i++)
    if (strcmp(VERSIONS[i].ver, ver) == 0)
      return &VERSIONS[i];
  return NULL;
}

const ClientVer *loader_default(void) {
  const ClientVer *v =
      loader_find(getenv("CLI_VER"));
  return v ? v : loader_find(DEFAULT_VER);
}

int loader_working(const ClientVer *v) {
  return strcmp(v->state, "working") == 0;
}

int cookie_get(struct evhttp_request *req,
               const char *name, char *out,
               size_t sz) {
  const char *h = evhttp_find_header(
      evhttp_request_get_input_headers(req),
      "Cookie");
  if (!h)
    return 0;
  size_t n = strlen(name);
  while (*h) {
    while (*h == ' ' || *h == ';')
      h++;
    if (strncmp(h, name, n) == 0 && h[n] == '=') {
      const char *v = h + n + 1;
      const char *e = strchr(v, ';');
      size_t len =
          e ? (size_t)(e - v) : strlen(v);
      if (len >= sz)
        return 0;
      memcpy(out, v, len);
      out[len] = 0;
      return 1;
    }
    const char *semi = strchr(h, ';');
    if (!semi)
      break;
    h = semi + 1;
  }
  return 0;
}

static int hex_nib(unsigned char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static void add_esc_n(Buf *b, const char *s,
                      size_t n) {
  Buf e = html_escape(s, n);
  buf_add(b, e.p, e.len);
  buf_free(&e);
}

static void add_esc(Buf *b, const char *s) {
  add_esc_n(b, s, strlen(s));
}

/* Одна строка таблицы; рабочая версия — кнопка с
 * cookie */
static void render_row(Buf *b, const ClientVer *v,
                       const char *mark) {
  buf_adds(b, "<tr");
  if (mark && strcmp(v->ver, mark) == 0)
    buf_adds(b, " class=frameprofile");
  buf_adds(b, "><td>");
  if (loader_working(v)) {
    buf_adds(b,
             "<button class=loginbtn onclick=\""
             "(document.cookie='cli_ver=");
    add_esc(b, v->ver);
    buf_adds(b, ";path=/;max-age=31536000');"
                "location.pathname=''\">");
    add_esc(b, v->ver);
    buf_adds(b, "</button>");
  } else {
    add_esc(b, v->ver);
  }
  buf_adds(b, "</td><td>");
  add_esc(b, v->lifecycle);
  buf_adds(b, " / ");
  add_esc(b, v->state);
  buf_adds(b, "</td><td>");
  add_esc(b, v->date);
  buf_adds(b, "</td><td>");
  add_esc(b, v->desc);
  buf_adds(b, "</td></tr>");
}

static int key_is_ver(const char *k, size_t n) {
  char d[4];
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    char c = k[i];
    if (c == '%') {
      if (i + 2 >= n)
        return 0;
      int h = hex_nib((unsigned char)k[i + 1]);
      int l = hex_nib((unsigned char)k[i + 2]);
      if (h < 0 || l < 0)
        return 0;
      c = (char)((h << 4) | l);
      i += 2;
    } else if (c == '+') {
      c = ' ';
    }
    if (o >= sizeof d)
      return 0;
    d[o++] = c;
  }
  return o == 3 && memcmp(d, "ver", 3) == 0;
}

/* Как strip в Go: режет ver=..., остальное
   сохраняет. Результат: "?rest" или пусто. */
static void strip_ver(const char *raw, Buf *out) {
  Buf rest;
  buf_init(&rest);
  const char *p = raw;
  int first = 1;
  for (;;) {
    const char *amp = strchr(p, '&');
    size_t n =
        amp ? (size_t)(amp - p) : strlen(p);
    const char *eq = memchr(p, '=', n);
    size_t kn = eq ? (size_t)(eq - p) : n;
    if (!key_is_ver(p, kn)) {
      if (!first)
        buf_addc(&rest, '&');
      buf_add(&rest, p, n);
      first = 0;
    }
    if (!amp)
      break;
    p = amp + 1;
  }
  if (rest.len) {
    buf_addc(out, '?');
    buf_add(out, rest.p, rest.len);
  }
  buf_free(&rest);
}

static void send_html(struct evhttp_request *req,
                      int code, Buf *page) {
  struct evkeyvalq *o =
      evhttp_request_get_output_headers(req);
  evhttp_add_header(o, "Content-Type",
                    "text/html; charset=utf-8");
  evhttp_add_header(o, "X-Content-Type-Options",
                    "nosniff");
  struct evbuffer *b = evbuffer_new();
  evbuffer_add(b, page->p, page->len);
  evhttp_send_reply(
      req, code, code == 200 ? "OK" : "Error", b);
  evbuffer_free(b);
  buf_free(page);
}

static const char *LOADER_CSS =
    ":root{--def-font:16px;--def-btn-size:16px;"
    "--def-border:8px;--def-border-large:16px;"
    "--def-border-small:4px;--def-text-indent:"
    "8px;"
    "--color-bg:#090609;--color-main:#612a9d;"
    "--color-light:#8200ff;--color-white:#DFD3EB}"
    "html,body{margin:0}"
    "body{background:var(--color-bg);"
    "color:var(--color-white);"
    "font-family:system-ui,sans-serif;"
    "font-size:var(--def-font)}"
    "h1,h2{font-family:system-ui,sans-serif;"
    "font-weight:bold;margin:.5em "
    "0;text-align:center}"
    "h1{font-size:calc(var(--def-font)*2)}"
    "h2{font-size:calc(var(--def-font)*1.5)}"
    "p{font-size:var(--def-font);"
    "margin:var(--def-text-indent) 0;"
    "color:var(--color-white)}"
    "table{border-collapse:collapse}"
    "th,td{font-size:var(--def-font);"
    "color:var(--color-white);padding:4px 8px;"
    "text-align:left;vertical-align:top;"
    "overflow-wrap:anywhere}"
    "th{font-weight:bold}"
    ".loginbtn{padding:calc(var(--def-btn-size)*."
    "5)"
    " calc(var(--def-btn-size)*.75);border:none;"
    "border-radius:calc(var(--def-btn-size)*.5);"
    "background:var(--color-main);"
    "color:var(--color-white);"
    "font-size:var(--def-font);cursor:pointer}"
    ".loginbtn:hover{background:var(--color-"
    "light)}";

void h_loader(struct evhttp_request *req,
              void *ctx) {
  (void)ctx;
  const struct evhttp_uri *uri =
      evhttp_request_get_evhttp_uri(req);
  const char *rawq =
      uri ? evhttp_uri_get_query(uri) : NULL;
  if (!rawq)
    rawq = "";

  KVs q;
  memset(&q, 0, sizeof q);
  kvs_parse(&q, rawq);
  const char *ver = kvs_get(&q, "ver");
  const ClientVer *v =
      (ver && *ver) ? loader_find(ver) : NULL;
  kvs_free(&q);

  if (v && loader_working(v)) {
    Buf loc, rest;
    buf_init(&loc);
    buf_init(&rest);
    buf_addc(&loc, '/');
    strip_ver(rawq, &rest);
    buf_add(&loc, rest.p, rest.len);
    char ck[160];
    snprintf(ck, sizeof ck,
             "cli_ver=%s; Path=/; Max-Age=%d; "
             "SameSite=Lax",
             v->ver, COOKIE_AGE);
    struct evkeyvalq *o =
        evhttp_request_get_output_headers(req);
    evhttp_add_header(o, "Set-Cookie", ck);
    evhttp_add_header(o, "Location", loc.p);
    evhttp_send_reply(req, 302, "Found", NULL);
    buf_free(&loc);
    buf_free(&rest);
    return;
  }

  /* Текущая версия: cookie, иначе по умолчанию */
  char ckv[32];
  const ClientVer *cur = NULL;
  if (cookie_get(req, "cli_ver", ckv, sizeof ckv))
    cur = loader_find(ckv);
  if (!cur)
    cur = loader_default();

  const char *mark = getenv("CLI_VER");
  if (!mark || !*mark)
    mark = STABLE_MARK;
  const char *img = getenv("OJHUB_URL");
  if (!img || !*img)
    img = "https://objecthub.xyz";

  Buf alive, lost;
  buf_init(&alive);
  buf_init(&lost);
  for (size_t i = 0; i < NELEM(VERSIONS); i++) {
    const ClientVer *x = &VERSIONS[i];
    if (strcmp(x->state, "lostmedia") == 0)
      render_row(&lost, x, mark);
    else
      render_row(&alive, x, mark);
  }

  Buf page;
  buf_init(&page);
  buf_adds(
      &page,
      "<!DOCTYPE html>\n<html>\n<head>\n"
      "<meta charset=\"utf-8\">\n"
      "<meta property=\"og:title\" "
      "content=\"Object Hub Loader\">\n"
      "<meta property=\"og:description\" "
      "content=\"Open any historic version of "
      "our site!\">\n"
      "<meta property=\"og:image\" content=\"");
  add_esc(&page, img);
  buf_adds(&page, "/imgs/hubbig.png\">\n"
                  "<meta name=\"viewport\" "
                  "content=\"width=device-width,"
                  "initial-scale=1.0\">\n"
                  "<title>OJHUB LOADER "
                  "v1.40</title>\n<style>");
  buf_adds(&page, LOADER_CSS);
  buf_adds(&page, "</style>\n<link "
                  "rel=stylesheet href=\"./cli/");
  add_esc(&page, cur->ver);
  buf_adds(&page,
           "/main.css\">\n</head>\n"
           "<body "
           "style=\"display:flex;justify-content:"
           "center;align-items:center;min-height:"
           "100vh;"
           "flex-direction:column;background:"
           "var(--color-bg, #090609)\">\n"
           "<h1>OJHUB LOADER "
           "v1.40</h1>\n<p>selected: ");
  add_esc(&page, cur->ver);
  buf_adds(
      &page,
      "</p>\n\n<h2>Avaliable</h2>\n"
      "<table border=\"1\">\n"
      "<tr><th>ver</th><th>status</th>"
      "<th>date</th><th>desc</th></tr>\n"
      "<tr><td><button class=loginbtn "
      "onclick=\"(document.cookie='cli_ver=;"
      "path=/;max-age=0');location.pathname=''\">"
      "stable</button></td>"
      "<td></td><td></td><td></td></tr>\n");
  buf_add(&page, alive.p, alive.len);
  buf_adds(&page,
           "\n</table>\n\n<h2>Lost media</h2>\n"
           "<table border=\"1\">\n"
           "<tr><th>ver</th><th>status</th>"
           "<th>date</th><th>desc</th></tr>\n");
  buf_add(&page, lost.p, lost.len);
  buf_adds(&page, "\n</table>\n</body>\n</html>");

  buf_free(&alive);
  buf_free(&lost);
  send_html(req, 200, &page);
}
