// puzzle-002: missed wakeup reproducer
// Derived from a minimal reproducer posted in the upstream bug thread.
// Uses a pipe + poll instead of sem_open so it works in a minimal initramfs
// without /dev/shm.
//
// Parent: fork a child, wait for the child's "ready" byte with a 1s poll.
// Child: create a busy thread pinned to the child's current CPU, then write
//        the ready byte and join the busy thread.
// If the parent's wakeup is missed, poll() returns 0 after the full timeout.

#define _GNU_SOURCE
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ITERS 512
#define TIMEOUT_MS 1000

struct ready_msg {
	int child_cpu;
	int child_pid;
};

static void *busy_loop(void *arg)
{
	for (;;)
		;
	return NULL;
}

static long now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000L + ts.tv_nsec / 1000;
}

static void child_run(int wfd)
{
	pthread_t thread;
	cpu_set_t cpuset;
	struct ready_msg msg = {
		.child_cpu = sched_getcpu(),
		.child_pid = getpid(),
	};

	CPU_ZERO(&cpuset);
	CPU_SET(msg.child_cpu, &cpuset);
	if (pthread_create(&thread, NULL, busy_loop, NULL))
		_exit(2);
	if (pthread_setaffinity_np(thread, sizeof(cpuset), &cpuset))
		_exit(3);
	if (write(wfd, &msg, sizeof(msg)) != (ssize_t)sizeof(msg))
		_exit(4);
	pthread_join(thread, NULL);
	_exit(5);
}

int main(void)
{
	long t0 = now_us();
	int timeouts = 0;
	int i;

	setvbuf(stdout, NULL, _IONBF, 0);
	printf("repro: iters=%d timeout_ms=%d\n", ITERS, TIMEOUT_MS);

	for (i = 0; i < ITERS; i++) {
		int pfd[2];
		pid_t pid;
		struct pollfd p;
		struct ready_msg msg = { -1, -1 };
		long start, wait_us;
		int r, timed_out, parent_cpu;

		if (pipe(pfd)) {
			perror("pipe");
			return 2;
		}
		pid = fork();
		if (pid < 0) {
			perror("fork");
			return 2;
		}
		if (pid == 0) {
			close(pfd[0]);
			child_run(pfd[1]);
		}
		close(pfd[1]);

		p.fd = pfd[0];
		p.events = POLLIN;
		p.revents = 0;
		parent_cpu = sched_getcpu();
		start = now_us();
		r = poll(&p, 1, TIMEOUT_MS);
		wait_us = now_us() - start;
		timed_out = (r == 0);
		if (timed_out)
			timeouts++;
		if (r > 0) {
			ssize_t n = read(pfd[0], &msg, sizeof(msg));
			(void)n;
		}
		close(pfd[0]);

		printf("iter=%d parent_cpu=%d child_cpu=%d child_pid=%d wait_us=%ld timeout=%d\n",
		       i, parent_cpu, msg.child_cpu, msg.child_pid,
		       wait_us, timed_out);

		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}

	printf("summary: iters=%d timeouts=%d total_ms=%.3f\n",
	       ITERS, timeouts, (now_us() - t0) / 1000.0);
	return timeouts ? 1 : 0;
}
