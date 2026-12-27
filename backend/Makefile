CC = gcc
CFLAGS = -O2 -Wall -Wextra -std=gnu99 -I. -Ithird_party

ifeq ($(OS),Windows_NT)
  TARGET = restaurant_server.exe
  MG_FLAGS = -D_WIN32_WINNT=0x0600 -DMG_TLS=MG_TLS_NONE -DMG_ENABLE_IPV6=1 -Dfseeko=fseek -Dalloca=__builtin_alloca
  LDFLAGS = -lws2_32 -ladvapi32 -lm
  RM = del /Q
  CLEAN_FILES = $(subst /,\,$(APP_OBJS) $(TP_OBJS) $(TARGET))
else
  TARGET = restaurant_server
  MG_FLAGS = -DMG_TLS=MG_TLS_NONE -DMG_ENABLE_IPV6=1
  LDFLAGS = -lpthread -ldl -lm
  RM = rm -f
  CLEAN_FILES = $(APP_OBJS) $(TP_OBJS) $(TARGET)
endif

APP_SRCS = main.c server.c database.c crypto_util.c auth.c categories.c \
           products.c inventory.c cart.c orders.c billing.c payments.c admin.c donations.c
APP_OBJS = $(APP_SRCS:.c=.o)

TP_OBJS = third_party/mongoose.o third_party/cJSON.o third_party/qrcodegen.o third_party/sqlite3.o

all: $(TARGET)

$(TARGET): $(APP_OBJS) $(TP_OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

%.o: %.c server.h database.h crypto_util.h
	$(CC) $(CFLAGS) $(MG_FLAGS) -c $< -o $@

third_party/mongoose.o: third_party/mongoose.c third_party/mongoose.h
	$(CC) -O2 $(MG_FLAGS) -c $< -o $@

third_party/cJSON.o: third_party/cJSON.c third_party/cJSON.h
	$(CC) -O2 -std=c99 -c $< -o $@

third_party/qrcodegen.o: third_party/qrcodegen.c third_party/qrcodegen.h
	$(CC) -O2 -std=c99 -c $< -o $@

third_party/sqlite3.o: third_party/sqlite3.c third_party/sqlite3.h
	$(CC) -O2 -DSQLITE_THREADSAFE=1 -c $< -o $@

clean:
	$(RM) $(CLEAN_FILES)

.PHONY: all clean
