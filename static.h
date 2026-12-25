#ifndef OJ_STATIC_H
#define OJ_STATIC_H
#include <event2/http.h>

/* Монтирует IMGS (/imgs/) и VERS_DIR (/cli/,
 * /sw.js). Без путей или при ошибке — выход, как
 * log.Fatal в openGo. */
void static_init(const char *imgs_dir,
                 const char *vers_dir);

/* generic-обработчик libevent: всё, что не
 * совпало с API, попадает сюда */
void h_static(struct evhttp_request *req,
              void *ctx);
#endif
