/* SPDX-License-Identifier: BSD-3-Clause */

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <assert.h>
#include <sys/stat.h>

#include "utils.h"

#define TEST_PIPE "test_pipe"

int main(void)
{
	/* Test create_fifo */
	assert(create_fifo(TEST_PIPE) == 0);
	assert(access(TEST_PIPE, F_OK) == 0);

	/* Fork to test read/write */
	pid_t pid = fork();
	assert(pid >= 0);

	if (pid == 0) {
		// child process writes to the FIFO
		int fd = open_fifo(TEST_PIPE, O_WRONLY);

		// check that the FIFO was opened successfully
		assert(fd >= 0);
		const char *msg = "Hello";

		// check that the full message was written
		// if write_exact returns a different length, something is wrong
		assert(write_exact(fd, msg, strlen(msg)) == (ssize_t)strlen(msg));
		close(fd);
		return 0;
	} else {
		// parent process reads from the FIFO
		int fd = open_fifo(TEST_PIPE, O_RDONLY);

		// check that the FIFO was opened successfully
		assert(fd >= 0);
		char buf[10];
		memset(buf, 0, sizeof(buf));

		// check that the expected number of bytes were read
		assert(read_exact(fd, buf, 5) == 5);

		// check that the content matches the expected message
		assert(memcmp(buf, "Hello", 5) == 0);
		close(fd);
		
		unlink(TEST_PIPE);
	}

	printf("Utils verification passed!\n");
	return 0;
}
