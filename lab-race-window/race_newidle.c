// SPDX-License-Identifier: GPL-2.0
/*
 * race_newidle.c - try to reproduce the sched_balance_newidle()/next_class
 *                  race discussed for puzzle 002.
 *
 * Kernel side (bad tree 704069649b5b) needs FOUR lab-only changes:
 *
 *   1) kernel/sched/core.c  move_queued_task()
 *        deactivate_task(rq, p, DEQUEUE_NOCLOCK);
 *        rq->next_class = rq->donor->sched_class;   // bug under test
 *        set_task_cpu(p, new_cpu);
 *
 *   2) kernel/sched/core.c  ttwu_queue_wakelist()
 *        if (0 && sched_feat(TTWU_QUEUE) && ttwu_queue_cond(p, cpu)) ...
 *      Force direct remote enqueue.  Without this, a wakeup aimed at an
 *      empty rq goes through the wake_list and is activated by the target
 *      CPU's IPI handler *after* __schedule() re-enables IRQs, i.e. after
 *      the race window has already closed.
 *
 *   3) kernel/sched/fair.c  sched_balance_newidle(): force the window
 *        rq_unpin_lock(this_rq, rf);
 *        goto here;                 // LAB: skip the early-exit gate
 *        ...
 *        here:                      // LAB: label before blocked-averages
 *      The unlocked window only exists when the function passes
 *          get_rd_overloaded(rd) && avg_idle >= sd->max_newidle_lb_cost
 *      (the bail condition is "!get_rd_overloaded(rd) || avg_idle < cost"),
 *      otherwise it does "goto out" before raw_spin_rq_unlock().  The lab
 *      trace shows rd_overloaded=1 but avg_idle=995609 <
 *      sd_max_newidle_lb_cost=35526708, so the gate bailed.  Caution: that
 *      cost is inflated by our own mdelay(50): t0 is taken before the delay,
 *      so the first domain_cost includes it and update_newidle_cost()
 *      records it as the new max.  A clean kernel measures the real balance
 *      cost; do not conclude from this trace that the natural window never
 *      exists.  The bypass is for reproducibility only, never part of the
 *      real fix.
 *
 *   4) kernel/sched/fair.c  sched_balance_newidle(): widen the window
 *        this_rq->next_class = &fair_sched_class;
 *        raw_spin_rq_unlock(this_rq);
 *        mdelay(50);                                // widen the window
 *      plus #include <linux/delay.h>.
 *
 * Timing note: usleep() overshoots in the guest; the harness uses
 * busy_wait_ns() so the R wake and T's move stay ~200us apart and both land
 * inside the 50ms window.  SIGSTOP/SIGCONT are used for R/T/stopper because
 * TASK_STOPPED is a special state: DEQUEUE_SPECIAL makes the dequeue real,
 * so DELAY_DEQUEUE cannot leave them on CPU_A as sched_delayed entities.
 *
 * The harness uses three child processes, all pinned to CPU_A:
 *
 *   - stopper: SCHED_OTHER. write(sync) then raise(SIGSTOP).  TASK_STOPPED
 *     is a "special" state, so dequeue_entity() takes DEQUEUE_SPECIAL and
 *     really dequeues: cfs_rq->nr_queued and rq->nr_running drop to 0 and
 *     the stopper's schedule takes the fast path -> pick_task_fair() ->
 *     idle -> sched_balance_newidle() with the rq lock dropped.
 *
 *   - R: SCHED_FIFO. raise(SIGSTOP); on SIGCONT it records a timestamp and
 *     stops again.  Its SIGCONT is sent while the window is open, so
 *     wakeup_preempt() runs on CPU_A's rq and promotes next_class fair->rt.
 *
 *   - T: SCHED_OTHER. raise(SIGSTOP); on SIGCONT it is woken on CPU_A and
 *     then the parent immediately moves it to CPU_C.  That move takes the
 *     move_queued_task() path and (with lab patch 1) writes
 *     next_class = rq->donor->sched_class (fair).
 *
 * Expected results:
 *
 *   - window not reached (wake landed after the check, or the early
 *     ttwu_pending/cpu_active return fired):
 *         lat_us ~= 0..few hundred us, hit=0
 *   - window opened, lab patch 1 absent (control):
 *         sched_balance_newidle()'s sched_class_above(next_class, fair)
 *         sees rt, returns -1, the class chain is re-walked and R runs
 *         right after the mdelay window: lat_us ~= window size (50 ms)
 *   - window opened, lab patch 1 present (bug):
 *         T's move lowered next_class to fair, the check misses rt,
 *         fast path picks idle and clears need_resched; R stays queued
 *         until the next iteration's stopper SIGCONT: hit=1
 *
 * Captured trace landmarks (see puzzle.md):
 *   wup rq_cpu=A next_before=fair -> rt          (R promotion)
 *   wup rq_cpu=A next_before=rt proc_class=fair  (T enqueue)
 *   sched_migrate_task A -> C                    (T move; bug line on A)
 *   ~50ms later: pntf_ret retval=0 next_class=fair on A  (miss)
 *   reschedule_entry vector=253 after the switch (pending IPI is a no-op)
 *   R only runs after the next stopper SIGCONT
 *
 * Run as root in the guest, e.g.:
 *   ./race_newidle -a 6 -b 5 -c 7 -n 300 -t 200
 *
 * Exit status: 0 if the program ran, 2 on setup errors.
 */

#define _GNU_SOURCE
#include <errno.h>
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
};

static struct shared_state *st;
static int sync_pipe[2];
static int cpu_a = -1, cpu_b = -1, cpu_c = -1;
static int rt_prio = 10;
static pid_t r_pid, t_pid, s_pid;

static long now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000L + ts.tv_nsec / 1000;
}

void busy_wait_ns(long nanoseconds) {
	struct timespec start, now;
	// 获取起始时间
	clock_gettime(CLOCK_MONOTONIC, &start);
	
	long long target_ns = (long long)start.tv_sec * 1000000000LL + start.tv_nsec + nanoseconds;
	
	// 循环直到达到目标时间
	do {
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while ( ( (long long)now.tv_sec * 1000000000LL + now.tv_nsec ) < target_ns );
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

/*
 * SCHED_FIFO wakee.  SIGSTOP is its "block": TASK_STOPPED is a special
 * state, so it leaves the rq for real.  SIGCONT wakes it on CPU_A; after
 * it is actually scheduled it records the timestamp and stops again.
 */
static void rt_child(void)
{
	struct sched_param sp = { .sched_priority = rt_prio };

	child_pin(cpu_a);
	if (sched_setscheduler(0, SCHED_FIFO, &sp)) {
		perror("sched_setscheduler(SCHED_FIFO)");
		_exit(2);
	}

	for (;;) {
		raise(SIGSTOP);
		st->r_time_us = now_us();
		__sync_synchronize();
		st->r_seq++;
	}
}

/* Fair wakee: woken on CPU_A, then migrated away by the parent. */
static void fair_child(void)
{
	child_pin(cpu_a);
	for (;;)
		raise(SIGSTOP);
}

/*
 * Stopper: tell the parent, then stop.  TASK_STOPPED sets DEQUEUE_SPECIAL,
 * so this is a real dequeue and the rq really becomes empty.
 */
static void stopper_child(void)
{
	int i = 0;

	child_pin(cpu_a);
	for (;;) {
		i = !i;
		if (write(sync_pipe[1], i ? "S" : "s", 1) != 1)
			_exit(0);
		raise(SIGSTOP);
	}
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"usage: %s -a CPU_A -b CPU_B [-c CPU_C] [-n ITERS] [-t TIMEOUT_MS] [-p RT_PRIO]\n"
		"  CPU_A: target CPU (stopper/R/T), CPU_B: harness CPU, CPU_C: T's destination\n"
		"  default: n=200 timeout=200ms rt_prio=10\n",
		prog);
}

static int pick_default_cpu_c(void)
{
	long n = sysconf(_SC_NPROCESSORS_ONLN);
	int i;

	for (i = 0; i < n; i++) {
		if (i != cpu_a && i != cpu_b)
			return i;
	}
	return -1;
}

int main(int argc, char **argv)
{
	int iters = 200, timeout_ms = 200;
	int i, hits = 0, delayed = 0, early = 0;
	int opt;

	while ((opt = getopt(argc, argv, "a:b:c:n:t:p:h")) != -1) {
		switch (opt) {
		case 'a': cpu_a = atoi(optarg); break;
		case 'b': cpu_b = atoi(optarg); break;
		case 'c': cpu_c = atoi(optarg); break;
		case 'n': iters = atoi(optarg); break;
		case 't': timeout_ms = atoi(optarg); break;
		case 'p': rt_prio = atoi(optarg); break;
		case 'h':
		default:
			usage(argv[0]);
			return 2;
		}
	}

	if (cpu_a < 0 || cpu_b < 0) {
		usage(argv[0]);
		return 2;
	}
	if (cpu_c < 0) {
		cpu_c = pick_default_cpu_c();
		if (cpu_c < 0) {
			fprintf(stderr, "need at least 3 CPUs\n");
			return 2;
		}
	}
	if (cpu_a == cpu_b || cpu_a == cpu_c || cpu_b == cpu_c) {
		fprintf(stderr, "CPU_A/CPU_B/CPU_C must be distinct\n");
		return 2;
	}

	if (pin_pid(0, cpu_b))
		die("pin harness to CPU_B");

	st = mmap(NULL, sizeof(*st), PROT_READ | PROT_WRITE,
		  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (st == MAP_FAILED)
		die("mmap");
	memset(st, 0, sizeof(*st));

	if (pipe(sync_pipe))
		die("pipe");

	printf("race_newidle: A=%d B=%d C=%d iters=%d timeout=%dms rt_prio=%d\n",
	       cpu_a, cpu_b, cpu_c, iters, timeout_ms, rt_prio);
	printf("kernel must have the 3 lab patches (see top of this file)\n");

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

	s_pid = fork();
	if (s_pid < 0)
		die("fork S");
	if (!s_pid)
		stopper_child();

	/* Let R/T stop and the stopper reach its first raise(SIGSTOP). */
	usleep(100000);

	for (i = 0; i < iters; i++) {
		char c;
		unsigned long seq0;
		long t0, lat = -1;
		int hit = 1;

		/*
		 * Resume the stopper from the previous iteration.  It writes
		 * sync and stops again.  If R was left queued by a missed
		 * wakeup, this SIGCONT also releases it first (R is RT and
		 * runs before the stopper), and R stops itself again.
		 */
		if (i > 0 && kill(s_pid, SIGCONT))
			die("SIGCONT stopper");

		if (read(sync_pipe[0], &c, 1) != 1) {
			fprintf(stderr, "sync pipe closed\n");
			break;
		}

		/*
		 * The stopper has written sync and is entering
		 * __schedule(); the lab mdelay keeps the rq lock dropped.
		 */
		busy_wait_ns(1000000);

		/* T is stopped after the previous iteration; put it on A. */
		if (pin_pid(t_pid, cpu_a))
			die("setaffinity T->A");

		seq0 = st->r_seq;
		t0 = now_us();

		/* Wake R on A: direct enqueue -> wakeup_preempt() promotion. */
		if (kill(r_pid, SIGCONT))
			die("SIGCONT R");

		busy_wait_ns(200000);

		/* Wake T on A, then move it off A (move_queued_task). */
		if (kill(t_pid, SIGCONT))
			die("SIGCONT T");
		if (pin_pid(t_pid, cpu_c))
			die("setaffinity T->C");

		while (now_us() - t0 < timeout_ms * 1000L) {
			if (st->r_seq != seq0) {
				hit = 0;
				break;
			}
			busy_wait_ns(50000);
		}

		if (hit) {
			hits++;
		} else {
			lat = (long)st->r_time_us - t0;
			if (lat >= 5000)
				delayed++;
			else
				early++;
		}

		printf("iter=%3d(%c) seq0=%3lu lat_us=%8ld hit=%d %s\n",
		       i, c, seq0, lat, hit,
		       hit ? "(R not scheduled)" :
		       lat >= 5000 ? "(ran after window)" : "(no window?)");
		fflush(stdout);
	}

	kill(s_pid, SIGCONT);
	kill(r_pid, SIGKILL);
	kill(t_pid, SIGKILL);
	kill(s_pid, SIGKILL);
	waitpid(r_pid, NULL, 0);
	waitpid(t_pid, NULL, 0);
	waitpid(s_pid, NULL, 0);

	printf("summary: iters=%d hits=%d delayed=%d early=%d (r_pid=%d t_pid=%d s_pid=%d)\n",
	       iters, hits, delayed, early, r_pid, t_pid, s_pid);
	printf("  hits    : R was not scheduled within the timeout (bug reproduced)\n");
	printf("  delayed : R ran after the balance window (window opened, no bug)\n");
	printf("  early   : R ran immediately (window likely did not open)\n");

	return 0;
}
