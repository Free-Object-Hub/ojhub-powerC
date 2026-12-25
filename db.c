#include "db.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sqlite3 *g_db;

/* Минимальные таблицы. Если база общая с openGo,
 * IF NOT EXISTS оставит их как есть. */
static const char *SCHEMA =
    "PRAGMA journal_mode=WAL;"
    "PRAGMA synchronous=NORMAL;"
    "PRAGMA temp_store=MEMORY;"
    "PRAGMA cache_size=-16000;" /* ~16 МБ
                                   страничного
                                   кэша */
    "CREATE TABLE IF NOT EXISTS users ("
    " userId INTEGER PRIMARY KEY, username TEXT, "
    "nickname TEXT,"
    " priority INTEGER NOT NULL DEFAULT 0, "
    "activated INTEGER NOT NULL DEFAULT 0,"
    " token TEXT NOT NULL DEFAULT '',"
    " resume TEXT NOT NULL DEFAULT '');"
    "CREATE INDEX IF NOT EXISTS users_token ON "
    "users(token);"
    "CREATE TABLE IF NOT EXISTS devices ("
    " userId INTEGER NOT NULL, staticFp TEXT NOT "
    "NULL DEFAULT '');"
    "CREATE INDEX IF NOT EXISTS devices_fp ON "
    "devices(staticFp, userId);"
    "CREATE TABLE IF NOT EXISTS comments ("
    " ID INTEGER PRIMARY KEY AUTOINCREMENT, text "
    "TEXT NOT NULL DEFAULT '',"
    " whereIz INTEGER NOT NULL, userId INTEGER "
    "NOT NULL, date INTEGER NOT NULL,"
    " likes INTEGER NOT NULL DEFAULT 0, disls "
    "INTEGER NOT NULL DEFAULT 0,"
    " channel INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX IF NOT EXISTS comments_where "
    "ON comments(channel, whereIz, ID);"
    "CREATE TABLE IF NOT EXISTS likes ("
    " ID INTEGER PRIMARY KEY AUTOINCREMENT, "
    "whereIz INTEGER NOT NULL,"
    " userId INTEGER NOT NULL, channel INTEGER "
    "NOT NULL, type INTEGER NOT NULL DEFAULT 0);"
    "CREATE INDEX IF NOT EXISTS likes_where ON "
    "likes(whereIz, channel);";

#define COMM_SELECT                              \
  "SELECT c.ID, c.text, c.whereIz, c.userId, "   \
  "c.date, c.likes, c.disls, c.channel,"         \
  " u.username, u.nickname, u.priority"          \
  " FROM comments c LEFT JOIN users u ON "       \
  "u.userId = c.userId "

/* Все запросы готовятся один раз в db_open и
 * живут до db_close. */
enum {
  Q_USER,
  Q_COMM_BY_ID,
  Q_COMM_PAGE,
  Q_COMM_INSERT,
  Q_COMM_UPDATE,
  Q_COMM_DEL,
  Q_LIKES_DEL,
  Q_USER_META,
  Q_N
};

static const char *QSQL[Q_N] = {
    [Q_USER_META] =
        "SELECT username, nickname, resume "
        "FROM users WHERE userId = ?",
    [Q_USER] =
        "SELECT u.userId, u.username, "
        "u.nickname, u.priority, u.activated"
        " FROM users u INNER JOIN devices d ON "
        "d.userId = u.userId"
        " WHERE u.token = ? AND d.staticFp = ? "
        "LIMIT 1",
    [Q_COMM_BY_ID] = COMM_SELECT "WHERE c.ID = ?",
    [Q_COMM_PAGE] = COMM_SELECT
    "WHERE c.whereIz = ? AND c.channel = ?"
    " ORDER BY c.ID DESC LIMIT ? OFFSET ?",
    [Q_COMM_INSERT] =
        "INSERT INTO comments (userId, whereIz, "
        "text, date, channel) VALUES (?,?,?,?,?)",
    [Q_COMM_UPDATE] = "UPDATE comments SET text "
                      "= ? WHERE ID = ?",
    [Q_COMM_DEL] =
        "DELETE FROM comments WHERE ID = ?",
    [Q_LIKES_DEL] = "DELETE FROM likes WHERE "
                    "whereIz = ? AND channel = ?",
};

static sqlite3_stmt *qs[Q_N];

static int prepare_all(void) {
  for (int i = 0; i < Q_N; i++) {
    if (sqlite3_prepare_v3(
            g_db, QSQL[i], -1,
            SQLITE_PREPARE_PERSISTENT, &qs[i],
            NULL) != SQLITE_OK) {
      fprintf(stderr, "prepare #%d: %s\n", i,
              sqlite3_errmsg(g_db));
      return -1;
    }
  }
  return 0;
}

/* Возвращает запрос в чистое состояние. Парная
   функция done() обязательна: незавершённый
   SELECT держит read-snapshot и мешает чекпоинту
   WAL. */
static sqlite3_stmt *q(int i) {
  sqlite3_reset(qs[i]);
  sqlite3_clear_bindings(qs[i]);
  return qs[i];
}

static void done(int i) {
  sqlite3_reset(qs[i]);
}

int db_open(const char *path) {
  /* NOMUTEX: соединение используется из одного
   * потока (libevent-цикл) */
  if (sqlite3_open_v2(path, &g_db,
                      SQLITE_OPEN_READWRITE |
                          SQLITE_OPEN_CREATE |
                          SQLITE_OPEN_NOMUTEX,
                      NULL) != SQLITE_OK) {
    fprintf(stderr, "sqlite open: %s\n",
            sqlite3_errmsg(g_db));
    return -1;
  }
  sqlite3_busy_timeout(
      g_db, 2000); /* цикл один: чужая
                      блокировка стоит всем */
  char *err = NULL;
  if (sqlite3_exec(g_db, SCHEMA, NULL, NULL,
                   &err) != SQLITE_OK) {
    fprintf(stderr, "schema: %s\n", err);
    sqlite3_free(err);
    return -1;
  }
  return prepare_all();
}

void db_close(void) {
  for (int i = 0; i < Q_N; i++) {
    sqlite3_finalize(qs[i]);
    qs[i] = NULL;
  }
  sqlite3_close(g_db);
  g_db = NULL;
}

/* strdup сразу: указатели из sqlite3_column_text
 * живут только до следующего step/reset */
static char *col_dup(sqlite3_stmt *s, int i) {
  const unsigned char *t =
      sqlite3_column_text(s, i);
  return t ? strdup((const char *)t) : NULL;
}

void user_free(User *u) {
  free(u->username);
  free(u->nickname);
  memset(u, 0, sizeof *u);
}

void comm_free(Comm *c) {
  free(c->text);
  free(c->uUsername);
  free(c->uNickname);
  memset(c, 0, sizeof *c);
}

void db_comm_rows_free(Comm *rows, int n) {
  for (int i = 0; i < n; i++)
    comm_free(&rows[i]);
  free(rows);
}

static void comm_from_row(sqlite3_stmt *s,
                          Comm *c) {
  c->id = sqlite3_column_int64(s, 0);
  c->text = col_dup(s, 1);
  c->whereIz = sqlite3_column_int64(s, 2);
  c->userId = sqlite3_column_int64(s, 3);
  c->date = sqlite3_column_int64(s, 4);
  c->likes = sqlite3_column_int64(s, 5);
  c->disls = sqlite3_column_int64(s, 6);
  c->channel = sqlite3_column_int64(s, 7);
  c->uUsername = col_dup(s, 8);
  c->uNickname = col_dup(s, 9);
  c->uPriority = sqlite3_column_int64(s, 10);
}

/* 1 найден (nick: никнейм, иначе логин; resume),
   0 нет, -1 ошибка. Строки освобождает
   вызывающий. */
int db_user_meta(long long id, char **nick,
                 char **resume) {
  *nick = NULL;
  *resume = NULL;
  sqlite3_stmt *s = q(Q_USER_META);
  sqlite3_bind_int64(s, 1, id);
  int rc = sqlite3_step(s), ret;
  if (rc == SQLITE_ROW) {
    char *uname = col_dup(s, 0);
    char *nn = col_dup(s, 1);
    *resume = col_dup(s, 2);
    if (nn && *nn) {
      *nick = nn;
      free(uname);
    } else {
      *nick = uname;
      free(nn);
    }
    ret = 1;
  } else {
    ret = (rc == SQLITE_DONE) ? 0 : -1;
  }
  done(Q_USER_META);
  return ret;
}

int db_user_by_token_device(const char *token,
                            const char *staticFp,
                            User *u) {
  memset(u, 0, sizeof *u);
  sqlite3_stmt *s = q(Q_USER);
  sqlite3_bind_text(s, 1, token, -1,
                    SQLITE_TRANSIENT);
  sqlite3_bind_text(s, 2, staticFp, -1,
                    SQLITE_TRANSIENT);
  int rc = sqlite3_step(s), ret;
  if (rc == SQLITE_ROW) {
    u->id = sqlite3_column_int64(s, 0);
    u->username = col_dup(s, 1);
    u->nickname = col_dup(s, 2);
    u->priority = sqlite3_column_int64(s, 3);
    u->activated = sqlite3_column_int64(s, 4);
    ret = 1;
  } else {
    ret = (rc == SQLITE_DONE) ? 0 : -1;
  }
  done(Q_USER);
  return ret;
}

int db_comm_by_id(long long id, Comm *c) {
  memset(c, 0, sizeof *c);
  sqlite3_stmt *s = q(Q_COMM_BY_ID);
  sqlite3_bind_int64(s, 1, id);
  int rc = sqlite3_step(s), ret;
  if (rc == SQLITE_ROW) {
    comm_from_row(s, c);
    ret = 1;
  } else {
    ret = (rc == SQLITE_DONE) ? 0 : -1;
  }
  done(Q_COMM_BY_ID);
  return ret;
}

int db_comm_page(long long channel,
                 long long whereIz,
                 long long offset, int limit,
                 Comm **rows, int *n) {
  *rows = NULL;
  *n = 0;
  Comm *arr =
      calloc(limit > 0 ? limit : 1, sizeof *arr);
  if (!arr)
    return -1;

  sqlite3_stmt *s = q(Q_COMM_PAGE);
  sqlite3_bind_int64(s, 1, whereIz);
  sqlite3_bind_int64(s, 2, channel);
  sqlite3_bind_int(s, 3, limit);
  sqlite3_bind_int64(s, 4, offset);

  int cnt = 0, rc = SQLITE_DONE;
  while (cnt < limit &&
         (rc = sqlite3_step(s)) == SQLITE_ROW) {
    comm_from_row(s, &arr[cnt++]);
  }
  int ok = (cnt == limit) || (rc == SQLITE_DONE);
  done(Q_COMM_PAGE);

  if (!ok) {
    db_comm_rows_free(arr, cnt);
    return -1;
  }
  *rows = arr;
  *n = cnt;
  return 0;
}

int db_comm_insert(long long userId,
                   long long whereIz,
                   const char *textB64,
                   long long date,
                   long long channel) {
  sqlite3_stmt *s = q(Q_COMM_INSERT);
  sqlite3_bind_int64(s, 1, userId);
  sqlite3_bind_int64(s, 2, whereIz);
  sqlite3_bind_text(s, 3, textB64, -1,
                    SQLITE_TRANSIENT);
  sqlite3_bind_int64(s, 4, date);
  sqlite3_bind_int64(s, 5, channel);
  int rc = sqlite3_step(s);
  done(Q_COMM_INSERT);
  return rc == SQLITE_DONE ? 0 : -1;
}

int db_comm_update_text(long long id,
                        const char *textB64) {
  sqlite3_stmt *s = q(Q_COMM_UPDATE);
  sqlite3_bind_text(s, 1, textB64, -1,
                    SQLITE_TRANSIENT);
  sqlite3_bind_int64(s, 2, id);
  int rc = sqlite3_step(s);
  done(Q_COMM_UPDATE);
  return rc == SQLITE_DONE ? 0 : -1;
}

int db_comm_delete(long long id,
                   long long likeChannel) {
  if (sqlite3_exec(g_db, "BEGIN IMMEDIATE", NULL,
                   NULL, NULL) != SQLITE_OK)
    return -1;

  int ok = 0;
  sqlite3_stmt *s = q(Q_COMM_DEL);
  sqlite3_bind_int64(s, 1, id);
  ok = sqlite3_step(s) == SQLITE_DONE;
  done(Q_COMM_DEL);

  if (ok) {
    s = q(Q_LIKES_DEL);
    sqlite3_bind_int64(s, 1, id);
    sqlite3_bind_int64(s, 2, likeChannel);
    ok = sqlite3_step(s) == SQLITE_DONE;
    done(Q_LIKES_DEL);
  }

  if (!ok) {
    sqlite3_exec(g_db, "ROLLBACK", NULL, NULL,
                 NULL);
    return -1;
  }
  if (sqlite3_exec(g_db, "COMMIT", NULL, NULL,
                   NULL) != SQLITE_OK) {
    /* без отката транзакция осталась бы
     * открытой и ломала все следующие BEGIN
     */
    sqlite3_exec(g_db, "ROLLBACK", NULL, NULL,
                 NULL);
    return -1;
  }
  return 0;
}
