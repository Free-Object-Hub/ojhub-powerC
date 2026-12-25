#ifndef OJ_INDEX_H
#define OJ_INDEX_H
#include <event2/http.h>

/* GET /: og-теги по ?route и HTML с ассетами
 * версии */
void h_index(struct evhttp_request *req,
             void *ctx);
#endif
