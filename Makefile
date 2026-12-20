CC=gcc
CFLAGS=-std=c11 -O2 -Wall -Wextra -D_GNU_SOURCE
LIBS=-lsqlite3 -lpthread
all: campusflow
campusflow: server.c
	$(CC) $(CFLAGS) server.c -o campusflow $(LIBS)
clean:
	rm -f campusflow students.db students.db-shm students.db-wal
