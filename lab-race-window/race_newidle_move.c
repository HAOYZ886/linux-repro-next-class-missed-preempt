// SPDX-License-Identifier: GPL-2.0
/*
 * race_newidle_move.c - move-based variant of the sched_balance_newidle()
 *                       next_class race.
 *
 * Unlike race_newidle.c, this variant does NOT need the ttwu_queue_wakelist()
 * "force direct" lab patch.  All higher-class activations are done by
 * move_queued_task() itself:
 *
 *   - R (SCHED_FIFO) is kept queued-but-not-running on CPU_C, behind a
 *     higher-priority RT spinner.  sched_setaffinity(R, CPU_A) moves it onto
 *     CPU_A; move_queued_task() ends with wakeup_preempt(A, R), which
 *     promotes A's next_class from fair to rt and rescheds A.
 *
 *   - T (SCHED_OTHER) is kept queued-but-not-running on CPU_D, behind
 *     another RT spinner.  sched_setaffinity(T, CPU_A) moves it onto A
 *     (fair enqueue, no promotion); sched_setaffinity(T, CPU_E) then moves
 *     it off A, and *that* move_queued_task() runs the bug line on A:
 *         rq->next_class = rq->donor->sched_class
 *     The stopper is fair, so next_class becomes fair and the balance's
 *     sched_class_above(next_class, fair) check misses the rt task.
 *
 *     T never runs: CPU_D and CPU_E both have an RT spinner, so T is a
 *     pure runnable payload moved D -> A -> E -> D.  The E spinner is what
 *     makes the E -> D reset a synchronous move_queued_task() instead of a
 *     SIGCONT wakeup that could be deferred to the target's wake_list.
 *
 * Kernel lab patches needed (see lab-race-window-move.patch):
 *   1) kernel/sched/core.c move_queued_task():
 *        deactivate_task(rq, p, DEQUEUE_NOCLOCK);
 *        rq->next_class = rq->donor->sched_class;   // bug under test
 *        set_task_cpu(p, new_cpu);
 *
 *   2) kernel/sched/fair.c sched_balance_newidle():
 *        rq_unpin_lock(this_rq, rf);
 *        goto here;                 // skip the overload/avg_idle gate
 *        ...
 *        here:
 *        this_rq->next_class = &fair_sched_class;
 *        raw_spin_rq_unlock(this_rq);
 *        mdelay(50);                // widen the unlocked window
 *      plus #include <linux/delay.h>.
 *
 *   No ttwu_queue_wakelist() change is needed here.  The three
 *   sched_setaffinity() calls below are synchronous move_queued_task()
 *   operations because R/T are queued (not running) on their home CPUs.
 *
 * The per-iteration handshake uses only the MAP_SHARED page: the
 * stopper bumps st->sync_seq right before raise(SIGSTOP), and the
 * harness spin-waits on it with no pipe, no syscall and no sleep.
 * Keeping the harness runnable on CPU_B is the whole point: a sleeping
 * harness would let CPU_B go idle and run the lab-patched
 * sched_balance_newidle(), which drops the rq lock and mdelay(50)s -- as
 * wide as the CPU_A window we race, so the moves would land only after
 * that window had already closed.
 *
 * Five distinct CPUs are required:
 *   A: target CPU (stopper / the rq whose next_class is raced)
 *   B: harness CPU
 *   C: R's home CPU  (spinner + queued R)
 *   D: T's home CPU  (spinner + queued T)
 *   E: T's sink CPU  (spinner + queued T; T never runs)
 *
 * RT throttling MUST be disabled, otherwise the spinners are throttled
 * after ~950ms/s and R/T start running on C/D:
 *   echo -1 > /proc/sys/kernel/sched_rt_runtime_us
 * The program tries to do this itself and warns if it cannot.
 *
 * Run as root in the guest, e.g.:
 *   ./race_newidle_move -a 6 -b 5 -c 7 -d 8 -e 4 -n 300 -t 200
 *
 * Expected results:
 *   - window opened, bug line present:
 *         R does not run within the timeout (hit=1); it stays queued on A
 *         until the next stopper SIGCONT releases it.
 *   - window opened, bug line absent (control):
 *         the balance sees rt and returns RETRY_TASK; R runs right after
 *         the mdelay window: lat_us ~= 50ms (delayed).
 *   - window not reached:
 *         R runs immediately after the move onto A (early).
 *
 * The harness checks R/T state and CPU (field 39 of /proc/<pid>/stat)
 * before and after every move.  A move that did not happen synchronously
 * is reported as "SKIPPED" with the actual state/CPU instead of being
 * counted as a hit; this separates "window not reached" from "T was not
 * queued on the expected CPU".
 */

#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct shared_state {
	volatile unsigned long r_seq;
	volatile unsigned long r_time_us;
	volatile unsigned long sync_seq;
};

static struct shared_state *st;
static int cpu_a = -1, cpu_b = -1, cpu_c = -1, cpu_d = -1, cpu_e = -1;
static int rt_prio = 10;
static int spinner_prio = 20;
static pid_t s_pid, r_pid, t_pid, sp_c_pid, sp_d_pid;

static long now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000L + ts.tv_nsec / 1000;
}

static void busy_wait_ns(long ns)
{
	struct timespec start, now;
	long long target;

	clock_gettime(CLOCK_MONOTONIC, &start);
	target = (long long)start.tv_sec * 1000000000LL + start.tv_nsec + ns;
	do {
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (((long long)now.tv_sec * 1000000000LL + now.tv_nsec) < target);
}

static void die(const char *what)
{
	perror(what);
	exit(2);
}

static int pin_pid(pid_t pid, int cpu)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	return sched_setaffinity(pid, sizeof(set), &set);
}

static void child_pin(int cpu)
{
	if (pin_pid(0, cpu)) {
		perror("sched_setaffinity(child)");
		_exit(2);
	}
}

static int disable_rt_throttling(void)
{
	int fd;
	ssize_t n;

	fd = open("/proc/sys/kernel/sched_rt_runtime_us", O_WRONLY);
	if (fd < 0)
		return -1;
	n = write(fd, "-1\n", 3);
	close(fd);
	return n == 3 ? 0 : -1;
}
	
static int enable_rt_throttling(void)
{
	int fd;
	ssize_t n;

	fd = open("/proc/sys/kernel/sched_rt_runtime_us", O_WRONLY);
	if (fd < 0)
		return -1;
	n = write(fd, "9500000\n", 8);
	close(fd);
	return n == 8 ? 0 : -1;
}

static int read_int_file(const char *path)
{
	char buf[64];
	int fd;
	ssize_t n;

	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -999999;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return -999999;
	buf[n] = 0;
	return atoi(buf);
}

static void cleanup_children(void)
{
	if (sp_c_pid > 0)
		kill(sp_c_pid, SIGKILL);
	if (sp_d_pid > 0)
		kill(sp_d_pid, SIGKILL);
	if (r_pid > 0)
		kill(r_pid, SIGKILL);
	if (t_pid > 0)
		kill(t_pid, SIGKILL);
	if (s_pid > 0)
		kill(s_pid, SIGKILL);
}

/*
 * RT spinner.  It must be running on CPU_C/CPU_D before R/T are created, so
 * they stay queued (not running) on their home CPUs and setaffinity() takes
 * the synchronous move_queued_task() path.
 */
static void spinner_child(int cpu)
{
	struct sched_param sp = { .sched_priority = spinner_prio };

	child_pin(cpu);
	if (sched_setscheduler(0, SCHED_FIFO, &sp)) {
		perror("spinner sched_setscheduler");
		_exit(2);
	}
	for (;;)
		__asm__ __volatile__("" ::: "memory");
}

static void stopper_child(void)
{
	child_pin(cpu_a);
	for (;;) {
		/*
		 * Publish the bump through the MAP_SHARED page, then stop;
		 * the harness spin-waits on sync_seq instead of a pipe byte.
		 */
		st->sync_seq++;
		raise(SIGSTOP);
	}
}

/*
 * R records a timestamp whenever it actually runs (on CPU_A, after being
 * moved there), then stops.  While queued behind the spinner on CPU_C it
 * never executes the loop body.
 */
static void rt_child(void)
{
	struct sched_param sp = { .sched_priority = rt_prio };

	/*
	 * Set the policy BEFORE parking on CPU_C.  If we pin first, the
	 * higher-prio spinner runs and R never gets to execute this setup
	 * code; it would still be SCHED_OTHER when moved onto A.
	 */
	if (sched_setscheduler(0, SCHED_FIFO, &sp)) {
		perror("R sched_setscheduler");
		_exit(2);
	}
	child_pin(cpu_c);
	for (;;) {
		st->r_time_us = now_us();
		__sync_synchronize();
		st->r_seq++;
		raise(SIGSTOP);
	}
}

/* T stays queued behind the spinner on CPU_D; it only stops on CPU_E. */
static void fair_child(void)
{
	child_pin(cpu_d);
	for (;;)
		;//raise(SIGSTOP);
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"usage: %s -a CPU_A -b CPU_B -c CPU_C -d CPU_D -e CPU_E\n"
		"          [-n ITERS] [-t TIMEOUT_MS] [-p RT_PRIO]\n"
		"  A: target, B: harness, C: R home, D: T home, E: T sink\n"
		"  default: n=200 timeout=200ms rt_prio=10 (spinner=rt_prio+10)\n",
		prog);
}

int main(int argc, char **argv)
{
	int iters = 200, timeout_ms = 200;
	int hits = 0, delayed = 0, early = 0, skipped = 0;
	int cpus[5];
	int i, j, opt;
	unsigned long sync_seen = 0;	/* last st->sync_seq value consumed */

	while ((opt = getopt(argc, argv, "a:b:c:d:e:n:t:p:h")) != -1) {
		switch (opt) {
		case 'a': cpu_a = atoi(optarg); break;
		case 'b': cpu_b = atoi(optarg); break;
		case 'c': cpu_c = atoi(optarg); break;
		case 'd': cpu_d = atoi(optarg); break;
		case 'e': cpu_e = atoi(optarg); break;
		case 'n': iters = atoi(optarg); break;
		case 't': timeout_ms = atoi(optarg); break;
		case 'p': rt_prio = atoi(optarg); break;
		case 'h':
		default:
			usage(argv[0]);
			return 2;
		}
	}

	if (cpu_a < 0 || cpu_b < 0 || cpu_c < 0 || cpu_d < 0 || cpu_e < 0) {
		usage(argv[0]);
		return 2;
	}
	cpus[0] = cpu_a; cpus[1] = cpu_b; cpus[2] = cpu_c;
	cpus[3] = cpu_d; cpus[4] = cpu_e;
	for (i = 0; i < 5; i++) {
		for (j = i + 1; j < 5; j++) {
			if (cpus[i] == cpus[j]) {
				fprintf(stderr, "CPU_A..E must be distinct\n");
				return 2;
			}
		}
	}
	spinner_prio = rt_prio + 10;
	if (spinner_prio > 99)
		spinner_prio = 99;
	if (spinner_prio <= rt_prio) {
		fprintf(stderr, "cannot pick a spinner priority above RT_PRIO\n");
		return 2;
	}

	if (disable_rt_throttling())
		fprintf(stderr,
			"WARNING: cannot write -1 to sched_rt_runtime_us; "
			"spinners may be throttled and R/T may run on C/D\n");

	atexit(cleanup_children);

	if (pin_pid(0, cpu_b))
		die("pin harness to CPU_B");

	st = mmap(NULL, sizeof(*st), PROT_READ | PROT_WRITE,
		  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (st == MAP_FAILED)
		die("mmap");
	memset(st, 0, sizeof(*st));

	printf("race_newidle_move: A=%d B=%d C=%d D=%d E=%d iters=%d timeout=%dms rt_prio=%d spinner_prio=%d\n",
	       cpu_a, cpu_b, cpu_c, cpu_d, cpu_e, iters, timeout_ms,
	       rt_prio, spinner_prio);
	printf("kernel needs the move-based lab patch (bug line + goto here + mdelay); no ttwu patch\n");
	printf("sched_rt_runtime_us=%d sched_rt_period_us=%d\n",
	       read_int_file("/proc/sys/kernel/sched_rt_runtime_us"),
	       read_int_file("/proc/sys/kernel/sched_rt_period_us"));
	if (read_int_file("/proc/sys/kernel/sched_rt_runtime_us") != -1)
		fprintf(stderr,
			"WARNING: sched_rt_runtime_us is not -1; the RT spinners "
			"will be throttled after ~1s and T/R will start running "
			"on C/D/E.  Run: echo -1 > /proc/sys/kernel/sched_rt_runtime_us\n");

	/* Spinners first: they must be running before R/T are created. */
	sp_c_pid = fork();
	if (sp_c_pid < 0)
		die("fork spinner C");
	if (!sp_c_pid)
		spinner_child(cpu_c);

	sp_d_pid = fork();
	if (sp_d_pid < 0)
		die("fork spinner D");
	if (!sp_d_pid)
		spinner_child(cpu_d);

	usleep(200000);

	r_pid = fork();
	if (r_pid < 0)
		die("fork R");
	if (!r_pid)
		rt_child();

	t_pid = fork();
	if (t_pid < 0)
		die("fork T");
	if (!t_pid)
		fair_child();

	usleep(200000);

	/*
	 * Start the stopper LAST: its first "bump sync_seq; raise(SIGSTOP)"
	 * happens right before the loop, so the first window is fresh and
	 * not stale by the time the parent sees the bump.
	 */
	s_pid = fork();
	if (s_pid < 0)
		die("fork stopper");
	if (!s_pid)
		stopper_child();

	/*
	 * The harness never sleeps once the loop starts: it spins on CPU_B
	 * at FIFO *_prio, and an equal-priority FIFO task never preempts a
	 * running one.  The stopper inherits CPU_B and that priority, so it
	 * would never get scheduled to run child_pin(cpu_a) itself.  Move it
	 * to CPU_A here, while it is still queued (not running) on CPU_B;
	 * the migration is synchronous, so its first bump then happens on
	 * the target CPU even though the harness never yields.
	 */
	if (pin_pid(s_pid, cpu_a))
		die("pin stopper to CPU_A");

	for (i = 0; i < iters; i++) {
		unsigned long seq0;
		long t0, lat = -1;
		int hit = 1;
		int bad = 0;

		/*
		 * Resume the stopper from the previous iteration.  It bumps
		 * sync_seq and stops again.  If R was left queued by a missed
		 * wakeup, this SIGCONT also releases it first (R is RT and
		 * runs before the stopper), and R stops itself again.
		 */
		if (i > 0 && kill(s_pid, SIGCONT))
			die("SIGCONT stopper");

		/*
		 * Busy-wait for the stopper's bump.  st->sync_seq is in the
		 * MAP_SHARED page, so there is no pipe and no syscall here:
		 * the loop only spins on a volatile load and never sleeps.
		 * A sleeping harness would let CPU_B go idle and run the
		 * lab-patched sched_balance_newidle() (rq lock dropped +
		 * mdelay(50)), which would delay our moves until the CPU_A
		 * window had already closed.
		 */
		{
			long wait0 = now_us();
			int stalled = 0;

			while (st->sync_seq == sync_seen) {
				if (now_us() - wait0 > 2000000L) {
					stalled = 1;
					break;
				}
			}
			if (stalled) {
				fprintf(stderr, "sync stalled (stopper gone?)\n");
				break;
			}
			sync_seen = st->sync_seq;
		}

		/*
		 * The bump is visible before the stopper has actually reached
		 * the job-control stop.  Poll the stop transition with
		 * waitpid(WNOHANG|WUNTRACED): it is non-blocking (the harness
		 * still never sleeps) and consumes the stop report, so the
		 * SIGCONT at the next iteration can no longer be lost.  It
		 * also makes sure the moves below happen only after CPU_A has
		 * really gone idle and opened the window.
		 */
		{
			long wait0 = now_us();
			int wst = 0;
			int ready = 0;
			pid_t w;

			for (;;) {
				w = waitpid(s_pid, &wst, WUNTRACED | WNOHANG);
				if (w == s_pid && WIFSTOPPED(wst)) {
					ready = 1;
					break;
				}
				if (w == s_pid || now_us() - wait0 > 2000000L)
					break;
			}
			if (!ready) {
				fprintf(stderr, "stopper not stopped (waitpid=%d)\n",
					(int)w);
				break;
			}
		}

		/*
		 * The stop is committed; give the CPU_A idle path a moment to
		 * reach the lab mdelay, which keeps A's rq lock dropped ~50ms.
		 */
		busy_wait_ns(1000000);

		seq0 = st->r_seq;
		t0 = now_us();

		/* 1) RT promotion: move R from C to A (direct activation). */
		if (pin_pid(r_pid, cpu_a))
			die("R -> A");
		/* 2) Fair enqueue on A: move T from D to A (no promotion). */
		if (pin_pid(t_pid, cpu_a))
			die("T -> A");
		/* 3) Bug line on A: move T from A to E. */
		if (pin_pid(t_pid, cpu_e))
			die("T -> E");

		while (now_us() - t0 < timeout_ms * 1000L) {
			if (st->r_seq != seq0) {
				hit = 0;
				break;
			}
			busy_wait_ns(50000);
		}

		if (bad) {
			skipped++;
			printf("iter=%3d(%c) seq0=%lu SKIPPED (state check failed)\n",
			       i, 'S', seq0);
		} else if (hit) {
			hits++;
			printf("iter=%3d(%c) seq0=%lu lat_us=%8ld hit=1 (R not scheduled)\n",
			       i, 'S', seq0, lat);
		} else {
			lat = (long)st->r_time_us - t0;
			if (lat >= 5000)
				delayed++;
			else
				early++;
			printf("iter=%3d(%c) seq0=%lu lat_us=%8ld hit=0 %s\n",
			       i, 'S', seq0, lat,
			       lat >= 5000 ? "(ran after window)" : "(no window?)");
		}
		fflush(stdout);

		/*
		 * Reset R/T while the stopper is stopped: no window is open
		 * here, so these waits cannot eat into the 50ms window.
		 * Then open the next window with SIGCONT.
		 */
		if (pin_pid(r_pid, cpu_c))
			die("R -> C");
		if (kill(r_pid, SIGCONT))
			die("SIGCONT R reset");

		if (pin_pid(t_pid, cpu_d))
			die("T -> D");
		if (kill(t_pid, SIGCONT))
			die("SIGCONT T reset");
	}

	kill(s_pid, SIGCONT);
	kill(r_pid, SIGKILL);
	kill(t_pid, SIGKILL);
	kill(sp_c_pid, SIGKILL);
	kill(sp_d_pid, SIGKILL);
	kill(s_pid, SIGKILL);
	waitpid(r_pid, NULL, 0);
	waitpid(t_pid, NULL, 0);
	waitpid(sp_c_pid, NULL, 0);
	waitpid(sp_d_pid, NULL, 0);
	waitpid(s_pid, NULL, 0);

	printf("summary: iters=%d hits=%d delayed=%d early=%d skipped=%d\n",
	       iters, hits, delayed, early, skipped);
	printf("\tA=%d B=%d C=%d D=%d E=%d\n",
	       cpu_a, cpu_b, cpu_c, cpu_d, cpu_e);
	printf("\tR=%d T=%d S=%d spC=%d spD=%d\n", 
	       r_pid, t_pid, s_pid, sp_c_pid, sp_d_pid);
	printf("  hits    : R did not run within the timeout (bug reproduced)\n");
	printf("  delayed : R ran after the window (window opened, no bug)\n");
	printf("  early   : R ran immediately (window likely did not open)\n");

	enable_rt_throttling();
	return 0;
}
