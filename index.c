#include "index.h"
#include "db.h"
#include "loader.h"
#include "util.h"
#include <event2/buffer.h>
#include <event2/keyvalq_struct.h>
#include <stdlib.h>
#include <string.h>

#define DEF_TITLE "Object hub"
#define DEF_DESC                                 \
  "A convenient service for finding and "        \
  "hosting your object shows and camps!"
#define DEF_IMG                                  \
  "https://objecthub.xyz/imgs/hubbig.png"
#define MAXSEG 6
#define OG_URL "https://objecthub.xyz/?"

typedef struct {
  char *title, *desc, *image;
} Meta;

typedef struct {
  char *buf; /* владеет сегментами */
  char *seg[MAXSEG]; /* первые MAXSEG сегментов */
  size_t n; /* всего, как len(segs) в Go */
  char *value;
} Route;

static int hex_nib(unsigned char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

static char *sdup(const char *s) {
  char *p = strdup(s);
  if (!p)
    abort();
  return p;
}

/* Перезаписывает только непустые поля, как
 * meta.set в Go */
static void meta_set(Meta *m, const char *t,
                     const char *d,
                     const char *img) {
  if (t && *t) {
    free(m->title);
    m->title = sdup(t);
  }
  if (d && *d) {
    free(m->desc);
    m->desc = sdup(d);
  }
  if (img && *img) {
    free(m->image);
    m->image = sdup(img);
  }
}

static void meta_free(Meta *m) {
  free(m->title);
  free(m->desc);
  free(m->image);
}

static void add_esc_n(Buf *b, const char *s,
                      size_t n) {
  Buf e = html_escape(s, n);
  buf_add(b, e.p, e.len);
  buf_free(&e);
}

static int is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' ||
         c == '\r' || c == '\v' || c == '\f';
}

/* Декодирование %XX (и '+' -> пробел, если plus).
   Ошибка при неверной последовательности или %00.
 */
static int unescape(const char *s, size_t n,
                    int plus, Buf *out) {
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == '%') {
      if (i + 2 >= n)
        return -1;
      int h = hex_nib((unsigned char)s[i + 1]);
      int l = hex_nib((unsigned char)s[i + 2]);
      if (h < 0 || l < 0)
        return -1;
      c = (char)((h << 4) | l);
      if (c == 0)
        return -1;
      i += 2;
    } else if (plus && c == '+') {
      c = ' ';
    }
    buf_addc(out, c);
  }
  return 0;
}

/* Разбор как parseRoute в Go:
   ?seg1/seg2/...=value&cmd */
static void parse_route(const char *rawq,
                        Route *r) {
  memset(r, 0, sizeof *r);
  size_t cut = strcspn(rawq, "&");
  Buf raw, val, dec;
  buf_init(&raw);
  buf_init(&val);
  buf_init(&dec);
  buf_add(&raw, rawq, cut);

  char *eq = memchr(raw.p, '=', raw.len);
  if (eq) {
    size_t i = (size_t)(eq - raw.p);
    if (unescape(eq + 1, raw.len - i - 1, 1,
                 &val) != 0) {
      buf_free(&val);
      buf_init(&val);
    }
    raw.len = i;
    raw.p[i] = 0;
  }
  r->value = sdup(val.p);

  const char *src = raw.p;
  size_t sl = raw.len;
  if (unescape(raw.p, raw.len, 0, &dec) == 0) {
    src = dec.p;
    sl = dec.len;
  }
  r->buf = malloc(sl + 1);
  if (!r->buf)
    abort();
  memcpy(r->buf, src, sl);
  r->buf[sl] = 0;

  size_t n = 0;
  char *s = r->buf;
  for (;;) {
    char *slash = strchr(s, '/');
    if (n < MAXSEG)
      r->seg[n] = s;
    n++;
    if (!slash)
      break;
    *slash = 0;
    s = slash + 1;
  }
  r->n = n;

  buf_free(&raw);
  buf_free(&val);
  buf_free(&dec);
}

static void route_free(Route *r) {
  free(r->buf);
  free(r->value);
}

static int seg_is(const Route *r, size_t i,
                  const char *s) {
  return i < r->n && i < MAXSEG &&
         strcmp(r->seg[i], s) == 0;
}

/* Значение из fromUser: nick (+ " - portfolio") и
 * resume */
static void meta_user(Meta *m, const char *idstr,
                      int portfolio) {
  long long id;
  if (parse_int(idstr, &id) != 0)
    return;
  char *nick = NULL, *resume = NULL;
  if (db_user_meta(id, &nick, &resume) != 1)
    return;

  Buf title, body;
  buf_init(&title);
  buf_init(&body);
  buf_adds(&title, nick ? nick : "");
  if (portfolio)
    buf_adds(&title, " - portfolio");

  /* в БД хранятся литералы \n и \r */
  const char *p = resume ? resume : "";
  for (; *p; p++) {
    if (p[0] == '\\' && p[1] == 'n') {
      buf_addc(&body, '\n');
      p++;
    } else if (p[0] == '\\' && p[1] == 'r') {
      buf_addc(&body, '\r');
      p++;
    } else
      buf_addc(&body, *p);
  }
  meta_set(m, title.p, body.p, NULL);
  buf_free(&title);
  buf_free(&body);
  free(nick);
  free(resume);
}

/* Схлопывает пробелы и режет по maxr символам
 * (рунам) */
static void clip(const char *s, size_t maxr,
                 Buf *out) {
  Buf j;
  buf_init(&j);
  int pending = 0;
  for (const char *p = s; *p; p++) {
    if (is_ws(*p)) {
      pending = 1;
      continue;
    }
    if (pending && j.len)
      buf_addc(&j, ' ');
    pending = 0;
    buf_addc(&j, *p);
  }
  size_t cnt = 0, cut = j.len;
  for (size_t i = 0; i < j.len; i++) {
    if (((unsigned char)j.p[i] & 0xC0) == 0x80)
      continue;
    if (cnt == maxr) {
      cut = i;
      break;
    }
    cnt++;
  }
  buf_add(out, j.p, cut);
  if (cut < j.len)
    buf_adds(out, "\xe2\x80\xa6");
  buf_free(&j);
}

static void build_meta(Meta *m, const Route *r) {
  if (seg_is(r, 0, "user") && r->n >= 2) {
    meta_user(m, r->seg[1],
              r->n >= 3 &&
                  seg_is(r, 2, "portfolio"));
  } else if (seg_is(r, 0, "profiles")) {
    meta_user(m, r->value,
              r->n >= 2 &&
                  seg_is(r, 1, "portfolio"));
  } else if (seg_is(r, 0, "Wikis") ||
             seg_is(r, 0, "wikis")) {
    meta_set(m, "Object Hub Wiki",
             "Object Hub Wiki - not Mediawiki! "
             "welcome to our wiki engine!",
             NULL);
  }
  /* gdps, wiki, news, VacsC: таблиц этих
     сущностей в проекте пока нет. Поведение как у
     openGo при ненайденной записи: остаются
     значения по умолчанию. */
}

static void add_asset(Buf *b, const ClientVer *v,
                      const Asset *a, int is_js) {
  if (is_js) {
    buf_adds(b, "<script ");
    if (a->defer)
      buf_adds(b, "defer ");
    buf_adds(b, "src=\"./cli/");
  } else {
    buf_adds(b, "<link href=\"./cli/");
  }
  add_esc_n(b, v->ver, strlen(v->ver));
  buf_addc(b, '/');
  add_esc_n(b, a->href, strlen(a->href));
  add_esc_n(b, a->query, strlen(a->query));
  if (is_js)
    buf_adds(b, "\"></script>\n\t\t");
  else
    buf_adds(b, "\" rel=stylesheet>\n\t\t");
}

void h_index(struct evhttp_request *req,
             void *ctx) {
  (void)ctx;
  const struct evhttp_uri *uri =
      evhttp_request_get_evhttp_uri(req);
  const char *rawq =
      uri ? evhttp_uri_get_query(uri) : NULL;
  if (!rawq)
    rawq = "";

  Meta m = {sdup(DEF_TITLE), sdup(DEF_DESC),
            sdup(DEF_IMG)};
  Route r;
  parse_route(rawq, &r);
  build_meta(&m, &r);
  route_free(&r);

  Buf ogm;
  buf_init(&ogm);
  Buf t, d;
  buf_init(&t);
  buf_init(&d);
  clip(m.title, 90, &t);
  clip(m.desc, 200, &d);
  size_t cut = strcspn(rawq, "&");

  buf_adds(&ogm,
           "<meta property=\"og:type\" "
           "content=\"website\">\n"
           "\t\t<meta property=\"og:site_name\" "
           "content=\"Object Hub\">\n"
           "\t\t<meta property=\"og:url\" "
           "content=\"" OG_URL);
  add_esc_n(&ogm, rawq, cut);
  buf_adds(&ogm,
           "\">\n\t\t<meta property=\"og:title\" "
           "content=\"");
  add_esc_n(&ogm, t.p, t.len);
  buf_adds(&ogm, "\">\n\t\t<meta "
                 "property=\"og:description\" "
                 "content=\"");
  add_esc_n(&ogm, d.p, d.len);
  buf_adds(&ogm,
           "\">\n\t\t<meta property=\"og:image\" "
           "content=\"");
  add_esc_n(&ogm, m.image, strlen(m.image));
  buf_adds(&ogm,
           "\">\n\t\t<meta name=\"twitter:card\" "
           "content=\"summary_large_image\">");

  /* версия: cookie, иначе CLI_VER, иначе 0.99.2
   */
  char ckv[32];
  const ClientVer *cv = NULL;
  if (cookie_get(req, "cli_ver", ckv, sizeof ckv))
    cv = loader_find(ckv);
  if (!cv)
    cv = loader_default();

  Buf assets;
  buf_init(&assets);
  for (size_t i = 0; i < cv->ncss; i++)
    add_asset(&assets, cv, &cv->css[i], 0);
  for (size_t i = 0; i < cv->njs; i++)
    add_asset(&assets, cv, &cv->js[i], 1);

  Buf page;
  buf_init(&page);
  buf_adds(&page,
           "<!DOCTYPE html>\n<html>\n\t<head>\n"
           "\t\t<meta name=viewport content="
           "\"width=device-width,initial-scale=1."
           "0\">\n"
           "\t\t<meta charset=UTF-8>\n\t\t");
  buf_add(&page, ogm.p, ogm.len);
  buf_adds(&page,
           "\n\t\t<title>Object Hub</title>\n"
           "\t\t<link rel=icon>\n\t\t");
  buf_add(&page, assets.p, assets.len);
  buf_adds(
      &page,
      "\n\t\t<style id=wikiStyle></style>\n"
      "\t</head>\n"
      "\t<body style=\"background-color:"
      "var(--color-bg)\">\n"
      "\t\t<div id=1st></div>\n"
      "\t\t<div id=windowsXP>\n"
      "\t\t\t<div id=Professional "
      "class=hider></div>\n"
      "\t\t</div>\n"
      "\t\t<div id=alerts class=alerts></div>\n"
      "\t</body>\n</html>");

  struct evkeyvalq *o =
      evhttp_request_get_output_headers(req);
  evhttp_add_header(o, "Content-Type",
                    "text/html; charset=utf-8");
  evhttp_add_header(o, "X-Content-Type-Options",
                    "nosniff");
  struct evbuffer *eb = evbuffer_new();
  evbuffer_add(eb, page.p, page.len);
  evhttp_send_reply(req, 200, "OK", eb);
  evbuffer_free(eb);

  buf_free(&page);
  buf_free(&assets);
  buf_free(&ogm);
  buf_free(&t);
  buf_free(&d);
  meta_free(&m);
}
