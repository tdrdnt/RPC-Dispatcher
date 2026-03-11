#ifndef UTILS_H
#define UTILS_H

#include <stddef.h>
#include <sys/types.h>

int create_fifo(const char *pathname);
int open_fifo(const char *pathname, int flags);
ssize_t read_exact(int fd, void *buf, size_t count);
ssize_t write_exact(int fd, const void *buf, size_t count);

#endif
