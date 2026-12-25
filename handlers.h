#ifndef OJ_HANDLERS_H
#define OJ_HANDLERS_H
#include <event2/http.h>
#include <stddef.h>

/* max_comm: максимум байт текста до экранирования
 * (0 = по умолчанию 8192) */
void handlers_init(size_t max_comm);

void h_comment_send(struct evhttp_request *req,
                    void *ctx);
void h_comment_modify(struct evhttp_request *req,
                      void *ctx);
void h_comment_delete(struct evhttp_request *req,
                      void *ctx);
void h_fetch_comms(struct evhttp_request *req,
                   void *ctx);
#endif
