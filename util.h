#ifndef OJ_UTIL_H
#define OJ_UTIL_H
#include <stddef.h>

/* Динамический буфер: p всегда валидная
 * NUL-терминированная строка. */
typedef struct {
  char *p;
  size_t len, cap;
} Buf;

void buf_init(Buf *b);
void buf_free(Buf *b);
char *
buf_take(Buf *b); /* отдаёт владение строкой,
                     буфер сбрасывается */
void buf_add(Buf *b, const char *s, size_t n);
void buf_adds(Buf *b, const char *s);
void buf_addc(Buf *b, char c);
void buf_addll(Buf *b, long long v);
void buf_add_json_str(
    Buf *b, const char *s,
    size_t n); /* как json.Marshal в Go */

char *b64_encode(const unsigned char *in,
                 size_t n); /* malloc, стандартный
                               алфавит с '=' */
int b64_decode(
    const char *in, unsigned char **out,
    size_t *outlen); /* 0 ok, -1 ошибка */

Buf html_escape(
    const char *s,
    size_t n); /* как html.EscapeString */

/* Пары ключ/значение: разбор как url.ParseQuery в
   Go. Пустые сегменты, битые %XX и ключи с ';'
   пропускаются. libevent здесь не используем: он
   на "&&" теряет все пары. */
typedef struct {
  char *k, *v;
} KV;

typedef struct {
  KV *a;
  size_t n, cap;
} KVs;

void kvs_parse(KVs *kv, const char *s);
const char *kvs_get(const KVs *kv,
                    const char *key);
void kvs_free(KVs *kv);

int parse_int(
    const char *s,
    long long *out); /* 0 ok, -1 если не число
                        (out не трогается) */
#endif
