#include "utils.h"

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>

int create_fifo(const char *pathname)
{
	// check if FIFO already exists
	if (access(pathname, F_OK) == 0) {
		// remove existing FIFO so we can recreate a clean one
		if (unlink(pathname) != 0)
			return -1;
	}

	// create new FIFO with read/write permissions
	if (mkfifo(pathname, 0666) != 0)
		return -1;

	return 0;
}

int open_fifo(const char *pathname, int flags)
{
	// open FIFO and return its file descriptor
	int fd = open(pathname, flags);
	return fd;
}

ssize_t read_exact(int fd, void *buf, size_t count)
{
	size_t bytes_read = 0;
	ssize_t result;
	char *ptr = (char *)buf;

	// read until exactly count bytes are read or EOF/error occurs
	while (bytes_read < count) {
		result = read(fd, ptr + bytes_read, count - bytes_read);

		if (result < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		} else if (result == 0) {
			break;
		}

		bytes_read += result;
	}

	return bytes_read;
}

ssize_t write_exact(int fd, const void *buf, size_t count)
{
	size_t bytes_written = 0;
	ssize_t result;
	const char *ptr = (const char *)buf;

	// write until exactly count bytes are written or an error occurs
	while (bytes_written < count) {
		result = write(fd, ptr + bytes_written, count - bytes_written);

		if (result < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}

		bytes_written += result;
	}

	return bytes_written;
}
