#include "static.h"
#include <errno.h>
#include <event2/buffer.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CACHE_LONG                               \
  "public, no-transform, max-age=2592000"
#define CSP_IMGS                                 \
  "default-src 'none'; style-src "               \
  "'unsafe-inline'; sandbox"
#define GZIP_MIN 2048

typedef struct {
  char root[PATH_MAX]; /* realpath корня,
                          считается один раз при
                          старте */
  size_t rootlen;
  const char *csp; /* NULL = без CSP */
} Mount;

static Mount MNT_IMGS = {"", 0, CSP_IMGS};
static Mount MNT_CLI = {"", 0, NULL};

static void mount_init(Mount *m, const char *dir,
                       const char *env) {
  if (!dir || !*dir) {
    fprintf(stderr, "%s is not set\n", env);
    exit(1);
  }
  if (!realpath(dir, m->root)) {
    fprintf(stderr, "%s=%s: %s\n", env, dir,
            strerror(errno));
    exit(1);
  }
  m->rootlen = strlen(m->root);
}

void static_init(const char *imgs,
                 const char *vers) {
  mount_init(&MNT_IMGS, imgs, "IMGS");
  mount_init(&MNT_CLI, vers, "VERS_DIR");
}

/* real лежит внутри корня m (с учётом границы
 * сегмента: /var/www не должен пускать /var/www2)
 */
static int inside(const Mount *m,
                  const char *real) {
  if (strncmp(real, m->root, m->rootlen) != 0)
    return 0;
  if (m->rootlen == 1)
    return 1;
  return real[m->rootlen] == '/' ||
         real[m->rootlen] == '\0';
}

static const struct {
  const char *ext, *type;
} MIME[] = {
    {".html", "text/html; charset=utf-8"},
    {".htm", "text/html; charset=utf-8"},
    {".css", "text/css; charset=utf-8"},
    {".js",
     "application/javascript; charset=utf-8"},
    {".mjs",
     "application/javascript; charset=utf-8"},
    {".json", "application/json; charset=utf-8"},
    {".map", "application/json; charset=utf-8"},
    {".txt", "text/plain; charset=utf-8"},
    {".xml", "application/xml; charset=utf-8"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".gif", "image/gif"},
    {".webp", "image/webp"},
    {".svg", "image/svg+xml"},
    {".ico", "image/x-icon"},
    {".woff2", "font/woff2"},
    {".wasm", "application/wasm"},
    {".webm", "video/webm"},
    {".mp4", "video/mp4"},
};

static const char *mime_for(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot)
    return "application/octet-stream";
  for (size_t i = 0;
       i < sizeof MIME / sizeof MIME[0]; i++)
    if (strcasecmp(dot, MIME[i].ext) == 0)
      return MIME[i].type;
  return "application/octet-stream";
}

/* те же типы, что gzipTypes в openGo */
static int gzip_type(const char *ct) {
  static const char *T[] = {
      "text/plain",
      "text/css",
      "application/json",
      "application/javascript",
      "text/xml",
      "application/xml",
      "text/javascript",
  };
  size_t n = strcspn(ct, "; ");
  for (size_t i = 0; i < sizeof T / sizeof T[0];
       i++)
    if (strlen(T[i]) == n &&
        strncmp(ct, T[i], n) == 0)
      return 1;
  return 0;
}

static int hexv(unsigned char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

/* Декодирует URL-путь и проверяет его.
   0 ok; -1 плохой запрос (400); -2 запрещённый
   путь (404) */
static int decode_path(const char *in, char *out,
                       size_t sz) {
  if (in[0] != '/')
    return -1;
  size_t o = 0;
  for (const char *p = in; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '%') {
      int h = hexv((unsigned char)p[1]);
      int l =
          h < 0 ? -1 : hexv((unsigned char)p[2]);
      if (h < 0 || l < 0)
        return -1;
      c = (unsigned char)((h << 4) | l);
      p += 2;
      if (c == 0)
        return -1;
    }
    if (c == '\\')
      return -2;
    if (o + 2 >= sz)
      return -2;
    out[o++] = (char)c;
  }
  out[o] = 0;

  /* сегмент ".." целиком; realpath ниже всё
   * равно не даст уйти из корня */
  for (const char *s = out;;) {
    const char *e = strchr(s, '/');
    size_t n = e ? (size_t)(e - s) : strlen(s);
    if (n == 2 && s[0] == '.' && s[1] == '.')
      return -2;
    if (!e)
      break;
    s = e + 1;
  }
  /* как openGo: /\.(ht|git) */
  if (strstr(out, "/.ht") || strstr(out, "/.git"))
    return -2;
  return 0;
}

/* rel начинается с '/'. real = канонический путь
 * файла внутри m. 0 ok, -1 нет или вне корня */
static int resolve(const Mount *m,
                   const char *rel, char *real) {
  char full[PATH_MAX];
  size_t rl = strlen(rel);
  int n = (rl == 0 || rel[rl - 1] == '/')
              ? snprintf(full, sizeof full,
                         "%s%sindex.html",
                         m->root, rel)
              : snprintf(full, sizeof full,
                         "%s%s", m->root, rel);
  if (n < 0 || (size_t)n >= sizeof full)
    return -1;
  if (!realpath(full, real))
    return -1;
  return inside(m, real) ? 0 : -1;
}

static const char *MON3[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/* дни от 1970-01-01 (Howard Hinnant), чтобы не
 * зависеть от timegm */
static long long days_from_civil(long long y,
                                 int m, int d) {
  y -= m <= 2;
  long long era = (y >= 0 ? y : y - 399) / 400;
  long long yoe = y - era * 400;
  long long doy =
      (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 +
      d - 1;
  long long doe =
      yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

/* "Sun, 06 Nov 1994 08:49:37 GMT" -> unix time */
/* до maxdigits цифр, без переполнения */
static int num(const char **pp, int maxdigits,
               long *out) {
  const char *p = *pp;
  while (*p == ' ')
    p++;
  long v = 0;
  int n = 0;
  while (*p >= '0' && *p <= '9' &&
         n < maxdigits) {
    v = v * 10 + (*p - '0');
    p++;
    n++;
  }
  if (n == 0)
    return -1;
  *pp = p;
  *out = v;
  return 0;
}

static int parse_http_date(const char *s,
                           long long *out) {
  const char *p = strchr(s, ',');
  long d, Y, H, M, S;
  if (!p)
    return -1;
  p++;
  if (num(&p, 2, &d) != 0)
    return -1;
  while (*p == ' ')
    p++;
  int mi = 0;
  for (int i = 0; i < 12; i++)
    if (strncmp(p, MON3[i], 3) == 0)
      mi = i + 1;
  if (!mi)
    return -1;
  p += 3;
  if (num(&p, 4, &Y) != 0 || num(&p, 2, &H) != 0)
    return -1;
  if (*p++ != ':' || num(&p, 2, &M) != 0)
    return -1;
  if (*p++ != ':' || num(&p, 2, &S) != 0)
    return -1;
  if (d < 1 || d > 31 || H > 23 || M > 59 ||
      S > 60)
    return -1;
  *out =
      days_from_civil(Y, mi, (int)d) * 86400LL +
      H * 3600LL + M * 60LL + S;
  return 0;
}

/* регистронезависимое вхождение, без strcasestr
 */
static int contains_ci(const char *hay,
                       const char *needle) {
  size_t n = strlen(needle);
  for (; *hay; hay++)
    if (strncasecmp(hay, needle, n) == 0)
      return 1;
  return 0;
}

static void fmt_date(time_t t, char *out,
                     size_t sz) {
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(out, sz, "%a, %d %b %Y %H:%M:%S GMT",
           &tm);
}

/* If-None-Match приоритетнее If-Modified-Since
 * (RFC 9110) */
static int
not_modified(const struct evkeyvalq *in,
             const char *etag, time_t mtime) {
  const char *inm =
      evhttp_find_header(in, "If-None-Match");
  if (inm)
    return strstr(inm, "*") != NULL ||
           strstr(inm, etag) != NULL;
  const char *ims =
      evhttp_find_header(in, "If-Modified-Since");
  long long t;
  if (!ims || parse_http_date(ims, &t) != 0)
    return 0;
  return t >= (long long)mtime;
}

/* Один диапазон bytes=a-b, bytes=a-, bytes=-N.
   0 диапазона нет (отдаём целиком), 1 ok, -1 не
   удовлетворяется (416) */
static int parse_range(const char *h,
                       long long size,
                       long long *start,
                       long long *len) {
  if (strncmp(h, "bytes=", 6) != 0)
    return 0;
  const char *s = h + 6;
  if (strchr(s, ','))
    return 0;
  const char *dash = strchr(s, '-');
  if (!dash)
    return -1;
  char *end;
  long long a, b;
  errno = 0;
  if (dash == s) {
    if (dash[1] == '\0' || size == 0)
      return -1;
    b = strtoll(dash + 1, &end, 10);
    if (*end || errno || b <= 0)
      return -1;
    if (b > size)
      b = size;
    *start = size - b;
    *len = b;
    return 1;
  }
  a = strtoll(s, &end, 10);
  if (end != dash || errno || a < 0)
    return -1;
  if (dash[1] == '\0') {
    b = size - 1;
  } else {
    b = strtoll(dash + 1, &end, 10);
    if (*end || errno)
      return -1;
  }
  if (a >= size)
    return -1;
  if (b >= size)
    b = size - 1;
  if (b < a)
    return -1;
  *start = a;
  *len = b - a + 1;
  return 1;
}

static void serve(struct evhttp_request *req,
                  const Mount *m, const char *rel,
                  const char *cache,
                  const char *ctype_force) {
  char real[PATH_MAX];
  if (resolve(m, rel, real) != 0) {
    evhttp_send_error(req, 404, "Not Found");
    return;
  }

  int fd = open(
      real, O_RDONLY | O_CLOEXEC |
                O_NONBLOCK); /* O_NONBLOCK: FIFO
                                не повесит цикл */
  struct stat st;
  if (fd < 0 || fstat(fd, &st) != 0 ||
      !S_ISREG(st.st_mode)) {
    if (fd >= 0)
      close(fd);
    evhttp_send_error(req, 404, "Not Found");
    return;
  }

  struct evkeyvalq *in =
      evhttp_request_get_input_headers(req);
  struct evkeyvalq *out =
      evhttp_request_get_output_headers(req);
  const char *ctype =
      ctype_force ? ctype_force : mime_for(real);
  int gz_type = gzip_type(ctype);
  int vary = gz_type && st.st_size >= GZIP_MIN;
  int encoded = 0;

  /* Вместо сжатия на каждый запрос отдаём
   * предсжатый <file>.gz рядом, если он есть */
  if (vary) {
    const char *ae =
        evhttp_find_header(in, "Accept-Encoding");
    if (ae && contains_ci(ae, "gzip")) {
      char gzp[PATH_MAX], gzr[PATH_MAX];
      if (snprintf(gzp, sizeof gzp, "%s.gz",
                   real) < (int)sizeof gzp &&
          realpath(gzp, gzr) && inside(m, gzr)) {
        int gfd = open(gzr, O_RDONLY | O_CLOEXEC |
                                O_NONBLOCK);
        struct stat gst;
        if (gfd >= 0 && fstat(gfd, &gst) == 0 &&
            S_ISREG(gst.st_mode)) {
          close(fd);
          fd = gfd;
          st = gst;
          encoded = 1;
        } else if (gfd >= 0) {
          close(gfd);
        }
      }
    }
  }

  char etag[64], lm[64];
  snprintf(etag, sizeof etag, "\"%lx-%llx\"",
           (unsigned long)st.st_mtime,
           (unsigned long long)st.st_size);
  fmt_date(st.st_mtime, lm, sizeof lm);

  evhttp_add_header(out, "Content-Type", ctype);
  evhttp_add_header(out, "Cache-Control", cache);
  evhttp_add_header(out, "X-Content-Type-Options",
                    "nosniff");
  if (m->csp)
    evhttp_add_header(
        out, "Content-Security-Policy", m->csp);
  evhttp_add_header(out, "ETag", etag);
  evhttp_add_header(out, "Last-Modified", lm);
  evhttp_add_header(out, "Accept-Ranges",
                    "bytes");
  if (vary)
    evhttp_add_header(out, "Vary",
                      "Accept-Encoding");
  if (encoded)
    evhttp_add_header(out, "Content-Encoding",
                      "gzip");

  if (not_modified(in, etag, st.st_mtime)) {
    evhttp_send_reply(req, 304, "Not Modified",
                      NULL);
    close(fd);
    return;
  }

  /* Range не применяем к gzip-представлению и
   * при If-Range (проще отдать целиком, это
   * корректно) */
  long long off = 0, len = (long long)st.st_size;
  int partial = 0;
  const char *rh =
      evhttp_find_header(in, "Range");
  if (rh && !encoded &&
      !evhttp_find_header(in, "If-Range")) {
    long long a = 0, l = 0;
    int r = parse_range(rh, (long long)st.st_size,
                        &a, &l);
    if (r < 0) {
      char cr[64];
      snprintf(cr, sizeof cr, "bytes */%lld",
               (long long)st.st_size);
      evhttp_add_header(out, "Content-Range", cr);
      evhttp_send_reply(req, 416,
                        "Range Not Satisfiable",
                        NULL);
      close(fd);
      return;
    }
    if (r > 0) {
      off = a;
      len = l;
      partial = 1;
    }
  }

  char clh[32];
  snprintf(clh, sizeof clh, "%lld", len);
  evhttp_add_header(out, "Content-Length", clh);
  if (partial) {
    char cr[96];
    snprintf(cr, sizeof cr,
             "bytes %lld-%lld/%lld", off,
             off + len - 1,
             (long long)st.st_size);
    evhttp_add_header(out, "Content-Range", cr);
  }

  struct evbuffer *b = evbuffer_new();
  int is_head = evhttp_request_get_command(req) ==
                EVHTTP_REQ_HEAD;
  if (is_head || len == 0) {
    close(fd);
  } else if (evbuffer_add_file(b, fd, off, len) !=
             0) {
    /* sendfile на уровне libevent; fd
     * принадлежит буферу только при успехе */
    close(fd);
    evbuffer_free(b);
    evhttp_clear_headers(out);
    evhttp_send_error(req, 500,
                      "Internal Server Error");
    return;
  }
  evhttp_send_reply(
      req, partial ? 206 : 200,
      partial ? "Partial Content" : "OK", b);
  evbuffer_free(b);
}

void h_static(struct evhttp_request *req,
              void *ctx) {
  (void)ctx;
  enum evhttp_cmd_type cmd =
      evhttp_request_get_command(req);
  if (cmd != EVHTTP_REQ_GET &&
      cmd != EVHTTP_REQ_HEAD) {
    evhttp_add_header(
        evhttp_request_get_output_headers(req),
        "Allow", "GET, HEAD");
    evhttp_send_error(req, 405,
                      "Method Not Allowed");
    return;
  }

  const struct evhttp_uri *uri =
      evhttp_request_get_evhttp_uri(req);
  const char *path =
      uri ? evhttp_uri_get_path(uri) : NULL;
  if (!path) {
    evhttp_send_error(req, 400, "Bad Request");
    return;
  }

  char rel[PATH_MAX];
  int d = decode_path(path, rel, sizeof rel);
  if (d == -1) {
    evhttp_send_error(req, 400, "Bad Request");
    return;
  }
  if (d == -2) {
    evhttp_send_error(req, 404, "Not Found");
    return;
  }

  if (strcmp(rel, "/sw.js") == 0) {
    serve(req, &MNT_CLI, rel, "no-cache",
          "application/javascript");
    return;
  }
  if (strncmp(rel, "/imgs/", 6) == 0) {
    serve(req, &MNT_IMGS, rel + 5, CACHE_LONG,
          NULL); /* "/imgs/x" -> "/x" */
    return;
  }
  if (strncmp(rel, "/cli/", 5) == 0) {
    serve(req, &MNT_CLI, rel + 4, CACHE_LONG,
          NULL); /* "/cli/x" -> "/x" */
    return;
  }
  evhttp_send_error(req, 404, "Not Found");
}
