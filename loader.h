#ifndef OJ_LOADER_H
#define OJ_LOADER_H
#include <event2/http.h>
#include <stddef.h>

/* Ассет версии, путь относительно ./cli/<ver>/ */
typedef struct {
  const char *href;
  const char *query;
  int defer;
} Asset;

typedef struct {
  const char *ver;
  const char *date;
  const char *desc;
  const char *lifecycle;
  const char *state;
  const Asset *css;
  size_t ncss;
  const Asset *js;
  size_t njs;
} ClientVer;

/* NULL, если такой версии нет в загрузчике */
const ClientVer *loader_find(const char *ver);
/* CLI_VER из окружения, иначе 0.99.2 */
const ClientVer *loader_default(void);
int loader_working(const ClientVer *v);

/* Значение cookie по имени. 1 если найдено,
 * значение в out. */
int cookie_get(struct evhttp_request *req,
               const char *name, char *out,
               size_t sz);

/* GET /loader: страница выбора версии и ?ver=...
 */
void h_loader(struct evhttp_request *req,
              void *ctx);
#endif
