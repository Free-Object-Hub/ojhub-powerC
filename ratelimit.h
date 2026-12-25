#ifndef OJ_RATELIMIT_H
#define OJ_RATELIMIT_H
#include <time.h>
/* Лимит частоты. Отдельно от кэша: кэш может
 * терять записи, лимит - нет. */
int rl_limited(long long key,
               time_t now); /* 1 если key ещё в
                               окне запрета */
void rl_mark(
    long long key, time_t now,
    long ttl); /* запретить key на ttl секунд */
#endif
