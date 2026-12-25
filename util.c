#include "util.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void buf_init(Buf *b) {
  b->cap = 64;
  b->p = malloc(b->cap);
  if (!b->p)
    abort();
  b->p[0] = 0;
  b->len = 0;
}

void buf_free(Buf *b) {
  free(b->p);
  b->p = NULL;
  b->len = b->cap = 0;
}

char *buf_take(Buf *b) {
  char *p = b->p;
  b->p = NULL;
  b->len = b->cap = 0;
  return p;
}

static void buf_reserve(Buf *b, size_t extra) {
  size_t need = b->len + extra + 1;
  if (need <= b->cap)
    return;
  size_t nc = b->cap * 2;
  while (nc < need)
    nc *= 2;
  char *np = realloc(b->p, nc);
  if (!np)
    abort();
  b->p = np;
  b->cap = nc;
}

void buf_add(Buf *b, const char *s, size_t n) {
  buf_reserve(b, n);
  memcpy(b->p + b->len, s, n);
  b->len += n;
  b->p[b->len] = 0;
}

void buf_adds(Buf *b, const char *s) {
  buf_add(b, s, strlen(s));
}
void buf_addc(Buf *b, char c) {
  buf_add(b, &c, 1);
}

void buf_addll(Buf *b, long long v) {
  char t[32];
  snprintf(t, sizeof t, "%lld", v);
  buf_adds(b, t);
}

/* длина валидной UTF-8 последовательности в
 * начале s или 0 */
static int utf8_len(const unsigned char *s,
                    size_t n, unsigned *cp) {
  unsigned char c = s[0];
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  if (c >= 0xC2 && c <= 0xDF && n >= 2 &&
      (s[1] & 0xC0) == 0x80) {
    *cp = ((c & 0x1Fu) << 6) | (s[1] & 0x3Fu);
    return 2;
  }
  if (c >= 0xE0 && c <= 0xEF && n >= 3 &&
      (s[1] & 0xC0) == 0x80 &&
      (s[2] & 0xC0) == 0x80) {
    unsigned v = ((c & 0x0Fu) << 12) |
                 ((s[1] & 0x3Fu) << 6) |
                 (s[2] & 0x3Fu);
    if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF))
      return 0;
    *cp = v;
    return 3;
  }
  if (c >= 0xF0 && c <= 0xF4 && n >= 4 &&
      (s[1] & 0xC0) == 0x80 &&
      (s[2] & 0xC0) == 0x80 &&
      (s[3] & 0xC0) == 0x80) {
    unsigned v = ((c & 0x07u) << 18) |
                 ((s[1] & 0x3Fu) << 12) |
                 ((s[2] & 0x3Fu) << 6) |
                 (s[3] & 0x3Fu);
    if (v < 0x10000 || v > 0x10FFFF)
      return 0;
    *cp = v;
    return 4;
  }
  return 0;
}

void buf_add_json_str(Buf *b, const char *s,
                      size_t n) {
  static const char hex[] = "0123456789abcdef";
  buf_addc(b, '"');
  for (size_t i = 0; i < n;) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) {
      switch (c) {
      case '"':
        buf_adds(b, "\\\"");
        break;
      case '\\':
        buf_adds(b, "\\\\");
        break;
      case '\n':
        buf_adds(b, "\\n");
        break;
      case '\r':
        buf_adds(b, "\\r");
        break;
      case '\t':
        buf_adds(b, "\\t");
        break;
      default:
        if (c < 0x20 || c == '<' || c == '>' ||
            c == '&') {
          char t[7] = {
              '\\',        'u',         '0', '0',
              hex[c >> 4], hex[c & 15], 0};
          buf_add(b, t, 6);
        } else {
          buf_addc(b, (char)c);
        }
      }
      i++;
      continue;
    }
    unsigned cp = 0;
    int l = utf8_len((const unsigned char *)s + i,
                     n - i, &cp);
    if (!l) {
      buf_adds(b, "\\ufffd");
      i++;
      continue;
    } /* невалидный байт, как Go */
    if (cp == 0x2028)
      buf_adds(b, "\\u2028");
    else if (cp == 0x2029)
      buf_adds(b, "\\u2029");
    else
      buf_add(b, s + i, (size_t)l);
    i += (size_t)l;
  }
  buf_addc(b, '"');
}

static int b64val(unsigned char c) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

char *b64_encode(const unsigned char *in,
                 size_t n) {
  static const char T[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmn"
      "opqrstuvwxyz0123456789+/";
  char *out = malloc(4 * ((n + 2) / 3) + 1);
  if (!out)
    abort();
  size_t o = 0, i = 0;
  for (; i + 2 < n; i += 3) {
    unsigned v = (in[i] << 16) |
                 (in[i + 1] << 8) | in[i + 2];
    out[o++] = T[v >> 18];
    out[o++] = T[(v >> 12) & 63];
    out[o++] = T[(v >> 6) & 63];
    out[o++] = T[v & 63];
  }
  if (n - i == 1) {
    unsigned v = in[i] << 16;
    out[o++] = T[v >> 18];
    out[o++] = T[(v >> 12) & 63];
    out[o++] = '=';
    out[o++] = '=';
  } else if (n - i == 2) {
    unsigned v = (in[i] << 16) | (in[i + 1] << 8);
    out[o++] = T[v >> 18];
    out[o++] = T[(v >> 12) & 63];
    out[o++] = T[(v >> 6) & 63];
    out[o++] = '=';
  }
  out[o] = 0;
  return out;
}

int b64_decode(const char *in,
               unsigned char **out,
               size_t *outlen) {
  size_t n = strlen(in);
  if (n % 4)
    return -1;
  unsigned char *o = malloc(n / 4 * 3 + 1);
  if (!o)
    abort();
  size_t k = 0;
  for (size_t i = 0; i < n; i += 4) {
    int last = (i + 4 == n);
    int a = b64val((unsigned char)in[i]);
    int b = b64val((unsigned char)in[i + 1]);
    int c =
        in[i + 2] == '='
            ? -2
            : b64val((unsigned char)in[i + 2]);
    int d =
        in[i + 3] == '='
            ? -2
            : b64val((unsigned char)in[i + 3]);
    if (a < 0 || b < 0)
      goto fail;
    if (c == -2) {
      if (!last || d != -2)
        goto fail;
      o[k++] =
          (unsigned char)((a << 2) | (b >> 4));
    } else if (c < 0) {
      goto fail;
    } else if (d == -2) {
      if (!last)
        goto fail;
      o[k++] =
          (unsigned char)((a << 2) | (b >> 4));
      o[k++] = (unsigned char)(((b & 15) << 4) |
                               (c >> 2));
    } else if (d < 0) {
      goto fail;
    } else {
      o[k++] =
          (unsigned char)((a << 2) | (b >> 4));
      o[k++] = (unsigned char)(((b & 15) << 4) |
                               (c >> 2));
      o[k++] =
          (unsigned char)(((c & 3) << 6) | d);
    }
  }
  o[k] = 0;
  *out = o;
  *outlen = k;
  return 0;
fail:
  free(o);
  return -1;
}

Buf html_escape(const char *s, size_t n) {
  Buf b;
  buf_init(&b);
  for (size_t i = 0; i < n; i++) {
    switch (s[i]) {
    case '<':
      buf_adds(&b, "&lt;");
      break;
    case '>':
      buf_adds(&b, "&gt;");
      break;
    case '&':
      buf_adds(&b, "&amp;");
      break;
    case '\'':
      buf_adds(&b, "&#39;");
      break;
    case '"':
      buf_adds(&b, "&#34;");
      break;
    default:
      buf_addc(&b, s[i]);
    }
  }
  return b;
}

int parse_int(const char *s, long long *out) {
  if (!s || !*s)
    return -1;
  char *end;
  errno = 0;
  long long v = strtoll(s, &end, 10);
  if (*end || errno)
    return -1;
  *out = v;
  return 0;
}

static int hexnib(unsigned char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

/* %XX и '+' -> пробел; %00 и битые пары -> ошибка
 */
static int unesc_form(const char *s, size_t n,
                      Buf *out) {
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == '%') {
      if (i + 2 >= n)
        return -1;
      int h = hexnib((unsigned char)s[i + 1]);
      int l = hexnib((unsigned char)s[i + 2]);
      if (h < 0 || l < 0)
        return -1;
      c = (char)((h << 4) | l);
      if (c == 0)
        return -1;
      i += 2;
    } else if (c == '+') {
      c = ' ';
    }
    buf_addc(out, c);
  }
  return 0;
}

static void kvs_push(KVs *kv, Buf *k, Buf *v) {
  if (kv->n == kv->cap) {
    kv->cap = kv->cap ? kv->cap * 2 : 8;
    KV *p = realloc(kv->a, kv->cap * sizeof *p);
    if (!p)
      abort();
    kv->a = p;
  }
  kv->a[kv->n].k = buf_take(k);
  kv->a[kv->n].v = buf_take(v);
  kv->n++;
}

void kvs_parse(KVs *kv, const char *s) {
  const char *p = s;
  for (;;) {
    const char *amp = strchr(p, '&');
    size_t n =
        amp ? (size_t)(amp - p) : strlen(p);
    const char *eq = n ? memchr(p, '=', n) : NULL;
    size_t kn = eq ? (size_t)(eq - p) : n;
    if (kn && !memchr(p, ';', kn)) {
      const char *v = eq ? eq + 1 : p + n;
      size_t vn = eq ? n - kn - 1 : 0;
      Buf kb, vb;
      buf_init(&kb);
      buf_init(&vb);
      if (unesc_form(p, kn, &kb) == 0 &&
          unesc_form(v, vn, &vb) == 0) {
        kvs_push(kv, &kb, &vb);
      } else {
        buf_free(&kb);
        buf_free(&vb);
      }
    }
    if (!amp)
      break;
    p = amp + 1;
  }
}

const char *kvs_get(const KVs *kv,
                    const char *key) {
  for (size_t i = 0; i < kv->n; i++)
    if (strcmp(kv->a[i].k, key) == 0)
      return kv->a[i].v;
  return NULL;
}

void kvs_free(KVs *kv) {
  for (size_t i = 0; i < kv->n; i++) {
    free(kv->a[i].k);
    free(kv->a[i].v);
  }
  free(kv->a);
  memset(kv, 0, sizeof *kv);
}
