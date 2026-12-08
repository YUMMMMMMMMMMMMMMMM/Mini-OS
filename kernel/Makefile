CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -Wpedantic -O2
CPUS    ?= 1
TARGET  := sched_test.exe

all: $(TARGET)

$(TARGET): scheduler.c sched_test.c pcb.h
	$(CC) $(CFLAGS) -DNUM_CPUS=$(CPUS) scheduler.c sched_test.c -o $(TARGET)

clean:
	if exist "$(TARGET)" del /f /q "$(TARGET)"