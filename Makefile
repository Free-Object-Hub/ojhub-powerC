CC ?= cc
CFLAGS ?= -O2
CFLAGS += -std=c11 -Wall -Wextra \
	-Wformat-security \
	-Werror=implicit-function-declaration \
	-D_POSIX_C_SOURCE=200809L
CFLAGS += -fstack-protector-strong -fPIE \
	-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2
CPPFLAGS += -I/usr/local/include
LDFLAGS += -L/usr/local/lib -pie \
	-Wl,-z,relro,-z,now
LDLIBS += -levent -lsqlite3
SRC = main.c util.c db.c cache.c comms.c \
	handlers.c static.c ratelimit.c \
	index.c loader.c
HDR = util.h db.h cache.h comms.h handlers.h \
	static.h ratelimit.h index.h loader.h

ojhub-powerc: $(SRC) $(HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) \
		-o $@ $(SRC) $(LDLIBS)

clean:
	rm -f ojhub-powerc
