# Ojhub PowerC
Порт openGo бекенда на sqlite3 + libevent  
с использованием чистого языка C  

## Кодстайл!
Проект был создан на телефоне  
и все ещё там развивается  
отсюда у меня есть очень строгое ограничение:  
до 50 символов на строку  

## Чё тут будет?
Федеральный протокол и полная совместимость с  
Legacy PHP

## Архитектура?
Чистый вайбкод без доли понимания хоть чего то  
Но я надеюсь что я достаточно хорошо обматерю  
своих нейросетей и они объяснят мне всё как надо

## Что уже работает?
Комментарии, и пока всё

## Когда будет прод?
Ебало завали нахуй  

## гайд по запуске

### Зависимости и сборка
```
# Debian/Ubuntu
apt install build-essential libevent-dev libsqlite3-dev

# Alpine
apk add build-base libevent-dev sqlite-dev

# FreeBSD
pkg install libevent sqlite3

# Termux
pkg install clang make libevent sqlite

# дальше везде одинаково
make
```

# запуск
```
# я вам рекомендую использовать run.sh
IMGS=/path/to/imgs \
VERS_DIR=/path/to/versions \
OJHUB_DB=ojhub.db \
OJHUB_PORT=80 \
./ojhub-powerc
```
