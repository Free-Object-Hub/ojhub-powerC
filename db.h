#ifndef OJ_DB_H
#define OJ_DB_H

typedef struct {
  long long id;
  char *username; /* NULL если не задан */
  char *nickname;
  long long priority;
  long long activated;
} User;

typedef struct {
  long long id;
  char *text; /* base64, как в БД */
  long long whereIz, userId, date, likes, disls,
      channel;
  char *uUsername; /* NULL если автора нет (LEFT
                      JOIN) */
  char *uNickname;
  long long uPriority;
} Comm;

int db_open(const char *path);
void db_close(void);

void user_free(User *u);
void comm_free(Comm *c);
void db_comm_rows_free(Comm *rows, int n);

/* одиночные выборки: 1 найдено, 0 нет, -1 ошибка;
 * u/c всегда обнулены */
/* Никнейм (или логин) и resume пользователя.
 * 1/0/-1 */
int db_user_meta(long long id, char **nick,
                 char **resume);
int db_user_by_token_device(const char *token,
                            const char *staticFp,
                            User *u);
int db_comm_by_id(long long id, Comm *c);

/* 0 ok, -1 ошибка */
int db_comm_page(long long channel,
                 long long whereIz,
                 long long offset, int limit,
                 Comm **rows, int *n);
int db_comm_insert(long long userId,
                   long long whereIz,
                   const char *textB64,
                   long long date,
                   long long channel);
int db_comm_update_text(long long id,
                        const char *textB64);
int db_comm_delete(
    long long id,
    long long
        likeChannel); /* комментарий и его лайки,
                         в транзакции */
#endif
