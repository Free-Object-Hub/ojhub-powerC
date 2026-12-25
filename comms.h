#ifndef OJ_COMMS_H
#define OJ_COMMS_H

#define COMMS_PAGE_SIZE 10
/* дальше пусто: защита page*10 от переполнения */
#define COMMS_MAX_PAGE 1000000

/* Аналог GetComms: JSON-массив страницы (malloc),
 * NULL при ошибке (*err = 1). */
char *comms_get_json(long long channel,
                     long long whereIz,
                     long long page, int *err);
int comms_add(long long userId, long long whereIz,
              const char *textB64, long long date,
              long long channel);
void comms_cache_drop(long long channel,
                      long long whereIz);

/* Канал из запроса на отправку: неизвестный или 1
 * (мёртвый) -> 0, по протоколу V133. */
long long comms_channel_normalize(long long c);
/* Канал лайков для удаления комментария, значения
 * как в openGo (CommLikeTypes). */
long long comms_like_channel(long long channel);
#endif
