#include "comms.h"
#include "cache.h"
#include "db.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void cache_key(char *k, size_t sz,
                      long long ch,
                      long long where) {
  snprintf(k, sz, "comms:%lld:%lld", ch, where);
}

/* Один комментарий в формате CommResp: [ID, name,
 * text, userId, priority, [likes, disls], date,
 * 0] */
static void render(Buf *b, const Comm *c) {
  const char *name =
      (c->uNickname && *c->uNickname)
          ? c->uNickname
      : (c->uUsername && *c->uUsername)
          ? c->uUsername
          : "???";
  unsigned char *txt = NULL;
  size_t tl = 0;
  if (c->text)
    (void)b64_decode(
        c->text, &txt,
        &tl); /* при ошибке txt остаётся NULL
                 -> "" */

  buf_addc(b, '[');
  buf_addll(b, c->id);
  buf_addc(b, ',');
  buf_add_json_str(b, name, strlen(name));
  buf_addc(b, ',');
  buf_add_json_str(
      b, txt ? (const char *)txt : "", tl);
  buf_addc(b, ',');
  buf_addll(b, c->userId);
  buf_addc(b, ',');
  buf_addll(b, c->uPriority);
  buf_addc(b, ',');
  buf_addc(b, '[');
  buf_addll(b, c->likes);
  buf_addc(b, ',');
  buf_addll(b, c->disls);
  buf_addc(b, ']');
  buf_addc(b, ',');
  buf_addll(b, c->date);
  buf_adds(b, ",0]");
  free(txt);
}

char *comms_get_json(long long channel,
                     long long whereIz,
                     long long page, int *err) {
  *err = 0;
  if (page < 0)
    page = 0;
  if (page > COMMS_MAX_PAGE)
    return strdup("[]");

  char key[96];
  cache_key(key, sizeof key, channel, whereIz);
  if (page == 0) {
    char *hit = NULL;
    if (cache_get(key, &hit) == 1)
      return hit;
  }

  Comm *rows = NULL;
  int n = 0;
  /* 11 строк: 11-я нужна только как маркер
   * "есть ещё" */
  if (db_comm_page(channel, whereIz,
                   page * COMMS_PAGE_SIZE,
                   COMMS_PAGE_SIZE + 1, &rows,
                   &n) != 0) {
    *err = 1;
    return NULL;
  }

  Buf b;
  buf_init(&b);
  buf_addc(&b, '[');
  for (int i = 0; i < n; i++) {
    if (i)
      buf_addc(&b, ',');
    if (i == COMMS_PAGE_SIZE) {
      buf_adds(&b, "0");
      continue;
    }
    render(&b, &rows[i]);
  }
  buf_addc(&b, ']');
  db_comm_rows_free(rows, n);

  char *out = buf_take(&b);
  if (page == 0)
    cache_set(key, out, 600);
  return out;
}

int comms_add(long long userId, long long whereIz,
              const char *textB64, long long date,
              long long channel) {
  int rc = db_comm_insert(userId, whereIz,
                          textB64, date, channel);
  if (rc == 0)
    comms_cache_drop(channel, whereIz);
  return rc;
}

void comms_cache_drop(long long channel,
                      long long whereIz) {
  char key[96];
  cache_key(key, sizeof key, channel, whereIz);
  cache_del(key);
}

long long comms_channel_normalize(long long c) {
  switch (c) {
  case 0:
  case 2:
  case 3:
  case 4:
  case 5:
    return c;
  default:
    return 0;
  }
}

long long comms_like_channel(long long channel) {
  /* Значения из openGo legacy.go. В протоколе
     V133 для guides/news они другие (6 и 5),
     здесь сохранено поведение openGo, чтобы
     удаление лайков совпадало с прод-данными.
   */
  switch (channel) {
  case 0:
    return 1;
  case 1:
    return 4;
  case 2:
    return 5;
  case 3:
    return 4;
  case 4:
    return 10;
  case 5:
    return 12;
  default:
    return 0;
  }
}
