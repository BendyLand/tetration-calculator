CC      := gcc
CFLAGS  := -O2 -Wall -Wextra -std=c11
LDFLAGS := -lgmp -lm
SRCS    := main.c tetration.c view.c tui.c utils.c
TARGET  := main

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRCS) tetration.h view.h tui.h utils.h
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

clean:
	rm -f $(TARGET)
