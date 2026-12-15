---
title: Linux - 深入分析因一次重构引起的调度器唤醒丢失的提交
date: 2026-11-16
updated: 2026-11-19
tags: 
	- Linux
	- Kernel
	- schedule
categories: 
	- 原理及实现
---

# 事件起因
在 2025-12-10 ，Peter Zijlstra 在 Linux 内核主线合并了一个提交 704069649b5b ("sched/core: Rework sched_class::wakeup_preempt() and rq_modified_*()") 。

随后，在 2026-02-12 ，Linux 邮件列表出现一封来自于 kernel test robot 的邮件（线程 Message-ID `202602122157.4e861298-lkp@intel.com`），以下是原文摘录：
```
we found the kernel-selftests.kvm.hardware_disable_test failed consistently upon
this commit but pass on parent. unfortunately, we didn't find many useful
information in dmesg. this report is just FYI what we observed in our tests.

kernel test robot noticed "kernel-selftests.kvm.hardware_disable_test.fail" on:

commit: 704069649b5bfb7bf1fe32c0281fe9036806a59a ("sched/core: Rework sched_class::wakeup_preempt() and rq_modified_*()")
https://git.kernel.org/cgit/linux/kernel/git/torvalds/linux.git master


# timeout set to 120
# selftests: kvm: hardware_disable_test
# Random seed: 0x6b8b4567
#
not ok 85 selftests: kvm: hardware_disable_test # TIMEOUT 120 seconds
```
报告只给了“测试超时”，没有根因。后续讨论中，Sean Christopherson 确认 **KVM 部分与失败无关**，并给出最小复现器：一个父进程 fork 子进程；子进程创建一个绑在同 CPU 的忙线程，然后通知父进程；父进程等这个通知。基于提交 704069649b5b 进行测试（后续称为坏树），通知偶尔要等满 1 秒才到；把该提交回退后（后续称为好树），不会出现这个情况。

> 完整信息在本仓库的 thread.md

# 亲自实践
## 复现测试
本文档所涉及的源码和配置都在这个仓库：

实验环境：qemu-X86 + Linux主线源码（v6.19版本，配置单在本仓库的 linux-v6.19/.config ）

在该仓库的目录 repro/ 中找到二进制文件 `repro` ，分别在好树和坏树中运行。
> 也可以在该仓库中找到源码 repro/busy.c ，使用命令编译 `gcc -O1 -static -pthread -o repro repro.c` 。

在好树中执行 `repro` ，结果如下：
```
lab:~# /mnt/host/puzzle-002/repro
repro: iters=512 timeout_ms=1000
iter=0 parent_cpu=4 child_cpu=5 child_pid=178 wait_us=1271 timeout=0
iter=1 parent_cpu=4 child_cpu=6 child_pid=180 wait_us=1137 timeout=0
iter=2 parent_cpu=4 child_cpu=7 child_pid=182 wait_us=2371 timeout=0
iter=3 parent_cpu=4 child_cpu=8 child_pid=184 wait_us=2191 timeout=0
iter=4 parent_cpu=4 child_cpu=9 child_pid=186 wait_us=2392 timeout=0
iter=5 parent_cpu=4 child_cpu=10 child_pid=188 wait_us=1398 timeout=0
iter=6 parent_cpu=4 child_cpu=12 child_pid=190 wait_us=1824 timeout=0
iter=7 parent_cpu=4 child_cpu=13 child_pid=192 wait_us=2396 timeout=0
iter=8 parent_cpu=4 child_cpu=14 child_pid=194 wait_us=2280 timeout=0
iter=9 parent_cpu=4 child_cpu=15 child_pid=196 wait_us=2393 timeout=0
iter=10 parent_cpu=4 child_cpu=0 child_pid=198 wait_us=2417 timeout=0
...
iter=505 parent_cpu=4 child_cpu=3 child_pid=1188 wait_us=1933 timeout=0
iter=506 parent_cpu=4 child_cpu=8 child_pid=1190 wait_us=1528 timeout=0
iter=507 parent_cpu=4 child_cpu=14 child_pid=1192 wait_us=1532 timeout=0
iter=508 parent_cpu=4 child_cpu=13 child_pid=1194 wait_us=1505 timeout=0
iter=509 parent_cpu=4 child_cpu=1 child_pid=1196 wait_us=1520 timeout=0
iter=510 parent_cpu=4 child_cpu=2 child_pid=1198 wait_us=508 timeout=0
iter=511 parent_cpu=4 child_cpu=5 child_pid=1200 wait_us=965 timeout=0
summary: iters=512 timeouts=0 total_ms=1115.347
```
> 详细日志看仓库的 repro/repro-test-in-good-tree.log 

接着，在坏树中再次执行 `repro` ，结果如下：
```
lab:~# /mnt/host/puzzle-002/repro
repro: iters=512 timeout_ms=1000
iter=0 parent_cpu=4 child_cpu=5 child_pid=184 wait_us=2145 timeout=0
iter=1 parent_cpu=4 child_cpu=7 child_pid=186 wait_us=1054 timeout=0
iter=2 parent_cpu=4 child_cpu=-1 child_pid=-1 wait_us=1001070 timeout=1
iter=3 parent_cpu=4 child_cpu=5 child_pid=189 wait_us=1603 timeout=0
iter=4 parent_cpu=4 child_cpu=7 child_pid=191 wait_us=2324 timeout=0
iter=5 parent_cpu=4 child_cpu=6 child_pid=193 wait_us=2364 timeout=0
iter=6 parent_cpu=4 child_cpu=9 child_pid=195 wait_us=496546 timeout=0
iter=7 parent_cpu=4 child_cpu=5 child_pid=197 wait_us=2135 timeout=0
iter=8 parent_cpu=4 child_cpu=7 child_pid=199 wait_us=2348 timeout=0
iter=9 parent_cpu=4 child_cpu=-1 child_pid=-1 wait_us=1001052 timeout=1
...
iter=505 parent_cpu=8 child_cpu=9 child_pid=1094 wait_us=2139 timeout=0
iter=506 parent_cpu=8 child_cpu=11 child_pid=1096 wait_us=1721 timeout=0
iter=507 parent_cpu=8 child_cpu=13 child_pid=1098 wait_us=497573 timeout=0
iter=508 parent_cpu=8 child_cpu=10 child_pid=1100 wait_us=2081 timeout=0
iter=509 parent_cpu=8 child_cpu=-1 child_pid=-1 wait_us=1001035 timeout=1
iter=510 parent_cpu=8 child_cpu=9 child_pid=1103 wait_us=1757 timeout=0
iter=511 parent_cpu=8 child_cpu=12 child_pid=1105 wait_us=384 timeout=0
summary: iters=512 timeouts=101 total_ms=547895.892
```
> 详细日志看仓库的 repro/repro-test-in-bad-tree.log 

通过对比可知，通过对比 total_ms 可知，它们之间的差距巨大，在坏树中时不时出现 timeout=1 的情况，这是为什么？

# 分析提交的改动
在排查问题所在之前，先看提交 704069649b5b ，它的改动是什么？这个改动的基于提交 1e900f415c60 ，这两个提交已经在本仓库 linux-v6.19 ：
```
0001-sched-core-Rework-sched_class-wakeup_preempt-and-rq_.patch //对应提交704069649b5b
0001-sched-Detect-per-class-runqueue-changes.patch //对应提交1e900f415c60
```
为了能清晰地知道提交 704069649b5b 的作用，先了解提交 1e900f415c60 做了什么。提交 1e900f415c60 的提交信息很清晰地说明了其作用：
```
Subject: [PATCH] sched: Detect per-class runqueue changes

Have enqueue/dequeue set a per-class bit in rq->queue_mask. This then
enables easy tracking of which runqueues are modified over a
lock-break.
```
意思是说，每个调度类化作为 `rq->queue_mask` 的其中一位，通过入队/出队，记录就绪队列出现过哪些调度类。这样解释还是有点懵，具体需要看具体改动才行。

## 深入分析提交1e900f415c60
它在 `struct rq` 内新增了一个字段，用于记录“出现过哪些调度类”：
```patch
@@ -1118,6 +1118,8 @@ struct rq {
 	/* runqueue lock: */
 	raw_spinlock_t		__lock;
 
+	/* Per class runqueue modification mask; bits in class order. */
+	unsigned int		queue_mask;
 	unsigned int		nr_running;
```
在调度类结构体中，也新增一个字段，表明它是 `rq->queue_mask` 的中的哪一位，在注释中也说明了各调度类的位号：
```patch
@@ -2414,6 +2416,15 @@ struct sched_class {
 #ifdef CONFIG_UCLAMP_TASK
 	int uclamp_enabled;
 #endif
+	/*
+	 * idle:  0
+	 * ext:   1
+	 * fair:  2
+	 * rt:    4
+	 * dl:    8
+	 * stop: 16
+	 */
+	unsigned int queue_mask;
 
 	/*
 	 * move_queued_task/activate_task/enqueue_task: rq->lock
```
紧接着，在入队/出队的核心函数中，增加了支持以上字段的代码：
```patch
@@ -2089,6 +2089,7 @@ void enqueue_task(struct rq *rq, struct task_struct *p, int flags)
 	 */
 	uclamp_rq_inc(rq, p, flags);
 
+	rq->queue_mask |= p->sched_class->queue_mask;
 	p->sched_class->enqueue_task(rq, p, flags);
 
 	psi_enqueue(p, flags);
@@ -2121,6 +2122,7 @@ inline bool dequeue_task(struct rq *rq, struct task_struct *p, int flags)
 	 * and mark the task ->sched_delayed.
 	 */
 	uclamp_rq_dec(rq, p);
+	rq->queue_mask |= p->sched_class->queue_mask;
 	return p->sched_class->dequeue_task(rq, p, flags);
 }
```
那时我感到疑惑，为什么在 dequeue_task() 使用的是 ‘|=’ ，而不是 ‘&= ~’ ？即 `rq->queue_mask &= ~p->sched_class->queue_mask;` ？
假设就绪队列有 3 个 RT 任务，此时其它 CPU 从这里迁移走一个 RT 任务，`rq->queue_mask` 就没有了 RT 调度类的位号，但就绪队列仍然有 2 个 RT 任务，所以改用 ‘&= ~’ 是错误的。
由此得知，`rq->queue_mask` 着重表达的是：当前就绪队列**存在过**哪些调度类，就算对应的任务来过，也移出过。那么这个字段在哪里被访问？主要在 sched_balance_newidle() 。

在了解这个改动前，先回顾 sched_balance_newidle() 的作用以及它被谁调用。
该函数是在调度上下文期间被调用。当尝试调用 pick_next_task() 来 pick 下一个任务时，发现就绪队列无任何可调度的 FAIR 任务，则调用该函数尝试从别的 CPU 拉取 FAIR 任务来执行。在没有开启 `CONFIG_SCHED_CORE` 的内核，pick_next_task() 直接调用 __pick_next_task() ，该函数的走向分快速路径和慢速路径：
```c
static inline struct task_struct *
__pick_next_task(struct rq *rq, struct task_struct *prev, struct rq_flags *rf)
{
	const struct sched_class *class;
	struct task_struct *p;

	rq->dl_server = NULL;

	if (scx_enabled())
		goto restart;

	...
	if (likely(!sched_class_above(prev->sched_class, &fair_sched_class) &&
		   rq->nr_running == rq->cfs.h_nr_queued)) {

		... /* 直接从 FAIR 类获取下一个任务 */

		return p;
	}

restart:
	prev_balance(rq, prev, rf);

	for_each_active_class(class) {

		... /* 按调度类的优先级，从高到低获取下一个任务 */

		return p;
	}

	BUG(); /* The idle class should always have a runnable task. */
}
```
* 快速路径：当 @prev 任务的调度类优先级小于等于 FAIR 类，且所属的就绪队列仅有 FAIR 任务时，直接调用 pick_next_task_fair() 获取下一个任务来执行。
* 慢速路径：尝试从与 @prev 任务同类的其它就绪队列，进行 balance/pull 操作（目前仅 RT/DL 类支持），然后按类的优先级次序，去获取下一个任务来执行。

> 以下是详细讲解快慢路径的作用。

---

为什么分快速路径和慢速路径？直接看这个注释：
```c
/*
 * Optimization: we know that if all tasks are in the fair class we can
 * call that function directly, but only if the @prev task wasn't of a
 * higher scheduling class, because otherwise those lose the
 * opportunity to pull in more work from other CPUs.
 */
```
其实这个注释仍让人感到疑惑，为什么仅让 FAIR 类拥有快速路径，且要求 @prev 任务的调度类优先级不能是比 FAIR 类更高？
所有入队的普通任务都会计入到 `rq->nr_running` ，就绪队列中的各个调度类，也会记录当前类的任务入队数量。看快速路径的条件判断，当队列的 nr_running 等于 FAIR 类队列的 h_nr_queued 时，说明当前就绪队列仅有 FAIR 类的任务。
且一般来说，FAIR 任务比 RT/DL 任务多，且新建的任务多数为 FAIR 类。
前者是正确性依据，后者是经济性理由（ 49ee576809d8 实测 78%→98% ），所以有一个快速路径，能直接在同类获取到下一个任务，而不是从高优先级的调度类，逐个尝试获取。
当然，它还有一个条件判断：要求 @prev 任务的调度类的优先级小于等于 FAIR 类（包含 FAIR 和 IDLE 类，SCX 被 `scx_enabled()` 排除）。反过来说，就是 STOP、DL 和 RT 类的 @prev 任务不能走快速路径。看注释：
> “because otherwise those lose the opportunity to pull in more work from other CPUs”

意思是说让高优先级的调度类也有执行 balance 的机会，它对应 `prev_balance(rq, prev, rf);`（执行调度类的回调 `.balance()` ），尝试为其它 Busy 的 CPU 分担，获取同类优先级的任务来执行。
比如说 CPUA 在运行 RT 任务，对应的就绪队列有 3 个 RT 任务待执行，CPUB 刚运行完 RT 任务，应当适当从 CPUA 获取 RT 任务来分担。当然，结合这个快速路径的条件判断，这里有一个微妙的点，就是 CPUB 的 @prev 任务一定是高于 FAIR 类的，这里就有一点“顺水人情”的意味在那。意为 CPUB 刚好在运行实时任务，在执行吞吐量高的任务前，“顺手”帮 CPUA 执行实时任务，这是从整个系统层面的实时性去考虑的，顾及**全局可调度性**。
其实这里也引出了一个机制，就是负载均衡是以调度类为单位的。结合后续要讲的 sched_balance_newidle() 和 prev_balance() ，它们的任务就是根据指定的调度类，去从别的就绪队列拉取任务来执行，而 sched_balance_newidle() 仅在 FAIR 类的 pick_next_task_fair() 被调用。
另外，调度类的回调 `.balance()` 较为特殊：
* stop 类实现了 balance_stop() ，如果 stop 类任务入队了（每个队列仅有一个），就返回 True ，
* RT 类实现了 balance_rt() ，是真的从别的队列拉取任务，但要求 @prev 任务不再队列中，且队列中优先级最高的任务比 @prev 还低。
* DL 类实现了 balance_dl() ，是真的从别的队列拉取任务，但要求 @prev 任务不再队列中，且它必须是 DL 类。
* DLE 类也实现了 balance_idle() ，是 `WARN_ON_ONCE(1)` ，但 `for_active_class_range(..., &idle_sched_class)` 把 idle 排除，永不调用；
* FAIR 和 ext 类没有实现，FAIR 类对应的 balance/pull 操作，对应 sched_balance_newidle() ，已集成在 pick_task_fair() ；SCX 的 balance_scx() 已折进 pick_task_scx() 。

所以说，走慢速路径，有以下要求的任意一个：
1. `scx_enabled()` 为真（SCX 已加载）；
2. @prev 任务为实时/STOP类的任务；
3. 队列的 nr_running 大于 FAIR 类的 h_nr_queued（准确来说是不等于）；
4. 在快速路径中返回 `RETRY_TASK` ，可追溯到 sched_balance_newidle() 返回 -1 ，表示 balance 后队列内有比 FAIR 类更高优先级的任务

> 这里有一个快速路径的进化史，能更加深刻地理解我以上的讲解，看最近四条与之相关的提交即可：
> 1. 49ee576809d8: sched/core: Optimize pick_next_task() for idle_sched_class
> 2. 0ba87bb27d66: sched/core: Fix pick_next_task() for RT,DL
> 3. aa93cd53bc1b: sched: Micro optimization in pick_next_task() and in check_preempt_curr()
> 4. 546a3fee1749: sched: Reverse sched_class layout

---

在 pick_next_task_fair() 的实现中，它调用 pick_task_fair() ，从树中 Pick 合适的任务来获取。但在此之前，需要检测 `cfs_rq->nr_queued` 是否为 0 ，是则表示树为空，届时会跳转到 idle 标签，调用 sched_balance_newidle() ：
```c
struct task_struct *
pick_next_task_fair(struct rq *rq, struct task_struct *prev, struct rq_flags *rf)
{
	struct task_struct *p;
	...
again:
	p = pick_task_fair(rq, rf);
	if (!p)
		goto idle;
	...
idle:
	if (rf) {
		new_tasks = sched_balance_newidle(rq, rf);

		/*
		 * Because sched_balance_newidle() releases (and re-acquires)
		 * rq->lock, it is possible for any higher priority task to
		 * appear. In that case we must re-start the pick_next_entity()
		 * loop.
		 */
		if (new_tasks < 0)
			return RETRY_TASK;

		if (new_tasks > 0)
			goto again;
	}
	...
	return NULL;
}
```
这里深入了解一下 sched_balance_newidle() 的流程，想从别的 CPU 拉取到 FAIR 任务，则需要满足以下所有要求：
1. 当前队列的标志 `ttwu_pending` 为 False ，即目前无别的 CPU 通知当前 CPU 去唤醒任务；
2. 当前队列的 CPU 仍在线；
3. 当前队列的调度域（`sched_domain`）存在；
4. 当前队列的调度域内有 CPU 的就绪队列有超过 2 个任务（ `rq->nr_running > 1` ，且 `rd->overloaded == True`），并且 balance/pull 操作耗时小于等于当前 CPU 的 IDLE 循环的平均时间。

随后，释放当前队列的 rq_lock ，调用 sched_balance_rq() 尝试从别的 CPU 获取 FAIR 任务，获取成功与否都在 `pulled_task` 记录。该函数执行完成后就再次持有锁。
```c
static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
{
	...
	raw_spin_rq_unlock(this_rq);

	for_each_domain(this_cpu, sd) {
		...
		if (sd->flags & SD_BALANCE_NEWIDLE) {
			...
			pulled_task = sched_balance_rq(this_cpu, this_rq,
						   sd, CPU_NEWLY_IDLE,
						   &continue_balancing);
			...
		}

		/*
		 * Stop searching for tasks to pull if there are
		 * now runnable tasks on this rq.
		 */
		if (pulled_task || !continue_balancing)
			break;
	}

	raw_spin_rq_lock(this_rq);
	...
	if (this_rq->cfs.h_nr_queued && !pulled_task)
		pulled_task = 1;

	/* If a higher prio class was modified, restart the pick */
	if (sched_class_above(this_rq->next_class, &fair_sched_class))
		pulled_task = -1;

}
```
接下来看提交 1e900f415c60 对 sched_balance_newidle() 的改动：
```patch
@@ -12841,6 +12841,7 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
 	}
 	rcu_read_unlock();
 
+	rq_modified_clear(this_rq);
 	raw_spin_rq_unlock(this_rq);
 
 	t0 = sched_clock_cpu(this_cpu);
@@ -12898,8 +12899,8 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
 	if (this_rq->cfs.h_nr_queued && !pulled_task)
 		pulled_task = 1;
 
-	/* Is there a task of a high priority class? */
-	if (this_rq->nr_running != this_rq->cfs.h_nr_queued)
+	/* If a higher prio class was modified, restart the pick */
+	if (rq_modified_above(this_rq, &fair_sched_class))
 		pulled_task = -1;
```
rq_modified_clear() 和 rq_modified_above() 的定义如下：
```patch
+/*
+ * Does not nest; only used around sched_class::pick_task() rq-lock-breaks.
+ */
+static inline void rq_modified_clear(struct rq *rq)
+{
+	rq->queue_mask = 0;
+}
+
+static inline bool rq_modified_above(struct rq *rq, const struct sched_class * class)
+{
+	unsigned int mask = class->queue_mask;
+	return rq->queue_mask & ~((mask << 1) - 1);
+}
+
```
由此可知，在调用 sched_balance_rq() 执行 balance/pull 操作前，把 `rq->queue_mask` 清零。当该函数执行完成后，准确来说是释放到再次持有 rq_lock 的窗口期内，获取到 FAIR 任务的同时，可能也会有比 FAIR 类更高优先级的任务来到这个队列，所以使用 rq_modified_above() 去判断这个队列出现过哪些比 FAIR 类更高的队列。
所以也从中得知为什么执行 balance/pull 操作前，把 `rq->queue_mask` 清零。在没有开启 sched_ext 的情景下，FAIR 类是最后一个拥有队列属性的类（每队列的 IDLE 类仅有一个任务）。如果 FAIR 类队列没有任务就只能切换到 IDLE 。所以把 `rq->queue_mask` 清零，就已经说明当前队列已无任何可调度的任务。
在释放到再次持有 rq_lock 的窗口期内，各任务在该队列的入队/出队操作，都在 enqueue_task()/dequeue_task() 记录了。所以有必要调用 rq_modified_above() 进行对比，如果存在比 FAIR 类更高优先级的任务，则返回 -1 ，按类序获取下一个任务。

这时会感到疑惑，与 `this_rq->nr_running != this_rq->cfs.h_nr_queued` 相比，`rq_modified_above(this_rq, &fair_sched_class)` 的优势在哪？
很明显，和前者相比，就是能清晰地知道哪些类任务来到这个队列。前者只能知道有比 FAIR 类更高的任务，但不知道是哪种类。

结合在 sched_balance_newidle() 和 dequeue_task() 的实现，感到疑惑的是，假设在窗口期内，来了一个 RT 任务，但又被迁移走，`rq->queue_mask` 仍然包含 RT 类，那么 sched_balance_newidle() 会返回 -1 ，pick_next_task_() 重新根据类序遍历获取 Next 任务，这会不会多此一举？
“RT 来了又走”确实是多余的，但这个场景是很少见。而且这里要着重理解的是，`rq->queue_mask` 证明的是“存在过”，而不是“现在有”。这种情况是属于“假阳性”，也是能接受的，毕竟有“按类序 Pick 下一个任务”来兜底。

## 深入分析提交704069649b5b
了解提交1e900f415c60后，接下来了解它的迭代版本：提交704069649b5b 。这个提交把提交 1e900f415c60 推翻重来了，总体方向是从“以位图记录‘存在过’的类”，转变为“以等级的方式记录‘当前最高优先级’的类”。
先看一眼它的提交信息：
```
Subject: [PATCH] sched/core: Rework sched_class::wakeup_preempt() and
 rq_modified_*()

Change sched_class::wakeup_preempt() to also get called for
cross-class wakeups, specifically those where the woken task
is of a higher class than the previous highest class.

In order to do this, track the current highest class of the runqueue
in rq::next_class and have wakeup_preempt() track this upwards for
each new wakeup. Additionally have schedule() re-set the value on
pick.
```
> 接下来并不把这个提交进行完整解释，未在此节解释的部分后续会逐步引出。

`struct rq` 的 `queue_mask` 和 `struct sched_class` 的 `queue_mask` 已被移除，给 `struct rq` 加了这个字段：
```patch
@@ -1179,6 +1177,7 @@ struct rq {
 	struct sched_dl_entity	*dl_server;
 	struct task_struct	*idle;
 	struct task_struct	*stop;
+	const struct sched_class *next_class;
 	unsigned long		next_balance;
 	struct mm_struct	*prev_mm;
```
同时也把 enqueue_task() 和 dequeue_task() 的 `queue_mask` 操作移除，并无新增代码行，而是在 wakeup_preempt() 、__schedule() 和 sched_change_end() 新增了对 `rq->next_class` 赋值操作。
而且要对前一个提交的观念进行迭代，前一个提交着重有哪些类**存在过**队列内。当前提交着重当前/未来一定会进行调度的类，
`rq->next_class` 是表示当前或未来（resched_curr()）必定确定的类。

在系统初始化时，每个队列的 `next_class` 都为 IDLE ，这是按类序确定的：
```patch
@@ -8650,6 +8653,8 @@ void __init sched_init(void)
 		rq->rt.rt_runtime = global_rt_runtime();
 		init_tg_rt_entry(&root_task_group, &rq->rt, NULL, i, NULL);
 #endif
+		rq->next_class = &idle_sched_class;
+
 		rq->sd = NULL;
 		rq->rd = NULL;
 		rq->cpu_capacity = SCHED_CAPACITY_SCALE;
```
在调度上下文，当 Pick 到下一个任务时，就会把 next 任务的调度类记录到 `rq->next_class` ：
```patch
@@ -6804,6 +6806,7 @@ static void __sched notrace __schedule(int sched_mode)
 pick_again:
 	next = pick_next_task(rq, rq->donor, &rf);
 	rq_set_donor(rq, next);
+	rq->next_class = next->sched_class;
 	if (unlikely(task_is_blocked(next))) {
 		next = find_proxy_task(rq, next, &rf);
 		if (!next)
```
但这个改动仅强调了“当前”，“未来”哪去了？其中一部分（最重要）在 wakeup_preempt() ：
```patch
@@ -2174,10 +2172,14 @@ void wakeup_preempt(struct rq *rq, struct task_struct *p, int flags)
 {
 	struct task_struct *donor = rq->donor;
 
-	if (p->sched_class == donor->sched_class)
-		donor->sched_class->wakeup_preempt(rq, p, flags);
-	else if (sched_class_above(p->sched_class, donor->sched_class))
+	if (p->sched_class == rq->next_class) {
+		rq->next_class->wakeup_preempt(rq, p, flags);
+
+	} else if (sched_class_above(p->sched_class, rq->next_class)) {
+		rq->next_class->wakeup_preempt(rq, p, flags);
 		resched_curr(rq);
+		rq->next_class = p->sched_class;
+	}
```
这个改动几乎把 wakeup_preempt() 重构了。主要看条件判断 `if (sched_class_above(p->sched_class, rq->next_class))` 的作用域，当 p 任务的类优先级比当前任务的高时，直接调用 resched_curr() ，并把 `rq->next_class` 设为 p 任务的类。

而在另一部分，是在任务更改调度类成功时，如果任务正在运行中，且旧类的优先级比新的高，也会把 `rq->next_class` 更新为新类：
```patch
@@ -10830,6 +10833,17 @@ void sched_change_end(struct sched_change_ctx *ctx)
 		if (p->sched_class->switched_to)
 			p->sched_class->switched_to(rq, p);
 
+		/*
+		 * If this was a class promotion; let the old class know it
+		 * got preempted. Note that none of the switch*_from() methods
+		 * know the new class and none of the switch*_to() methods
+		 * know the old class.
+		 */
+		if (ctx->running && sched_class_above(p->sched_class, ctx->class)) {
+			rq->next_class->wakeup_preempt(rq, p, 0);
+			rq->next_class = p->sched_class;
+		}
+
```
现在生产者已经确定了，消费者呢？没错，还是 sched_balance_newidle() ：
```patch
@@ -12911,7 +12917,7 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
 	t0 = sched_clock_cpu(this_cpu);
 	__sched_balance_update_blocked_averages(this_rq);
 
-	rq_modified_clear(this_rq);
+	this_rq->next_class = &fair_sched_class;
 	raw_spin_rq_unlock(this_rq);
 
 	for_each_domain(this_cpu, sd) {
@@ -12978,7 +12984,7 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
 		pulled_task = 1;
 
 	/* If a higher prio class was modified, restart the pick */
-	if (rq_modified_above(this_rq, &fair_sched_class))
+	if (sched_class_above(this_rq->next_class, &fair_sched_class))
 		pulled_task = -1;
```
前提交把 `rq->queue_mask` 清零，而当前提交是把 `rq->next_class` 还原为 FAIR 类（这可能说一个坑，后面揭晓）。
当窗口期结束后，用 `sched_class_above()` 判断是否有更高优先级的任务来抢占当前 CPU 。

---

另外，在 sched_ext 类也有与 sched_balance_newidle() 类似的改动，核心概念是一致的：
```patch
@@ -2431,7 +2431,7 @@ do_pick_task_scx(struct rq *rq, struct rq_flags *rf, bool force_scx)
 	/* see kick_cpus_irq_workfn() */
 	smp_store_release(&rq->scx.kick_sync, rq->scx.kick_sync + 1);
 
-	rq_modified_clear(rq);
+	rq->next_class = &ext_sched_class;
 
 	rq_unpin_lock(rq, rf);
 	balance_one(rq, prev);
@@ -2446,7 +2446,7 @@ do_pick_task_scx(struct rq *rq, struct rq_flags *rf, bool force_scx)
 	 * If @force_scx is true, always try to pick a SCHED_EXT task,
 	 * regardless of any higher-priority sched classes activity.
 	 */
-	if (!force_scx && rq_modified_above(rq, &ext_sched_class))
+	if (!force_scx && sched_class_above(rq->next_class, &ext_sched_class))
 		return RETRY_TASK;
 
 	keep_prev = rq->scx.flags & SCX_RQ_BAL_KEEP;
@@ -3075,7 +3075,8 @@ static void switched_from_scx(struct rq *rq, struct task_struct *p)
 	scx_disable_task(p);
 }
```

# 在坏树追踪问题
结合 repro 测试的例子来说明。在坏树中，运行 repro 时有概率出现 timeout=1 。现在有必须使用 tracepoint 和 fprobe 机制来追踪问题，具体实现在本仓库的 trace.sh 。具体的捕获事件如下：
以下是在坏树运行 repro 的片段：
```
iter=11 parent_cpu=3 child_cpu=6 child_pid=203 wait_us=2412 timeout=0
iter=12 parent_cpu=3 child_cpu=-1 child_pid=-1 wait_us=1001068 timeout=1	// child_pid=205
```
以下是对应捕获实践（tracepoint + fprobe），其中父进程的 PID 为 181 ，运行在 CPU3 。
父进程在 fork 子进程，子进程的 PID 为 203 ，指定运行在 CPU6 ：
```bash
           repro-181     [003] .....    60.635549: sched_process_fork: comm=repro pid=181 child_comm=repro child_pid=203
           repro-181     [003] d..2.    60.635550: sched_wakeup_new: comm=repro pid=203 prio=120 target_cpu=006
           ...
          <idle>-0       [006] d..2.    60.635589: sched_switch: prev_comm=swapper/6 prev_pid=0 prev_prio=120 prev_state=R ==> next_comm=repro next_pid=203 next_prio=120
```
当父进程 fork 完成后，通过 poll() 进行长达 1 秒的睡眠（可被打断）。
把视角切换到子线程的执行，此时它创建了线程，PID 为 204 ，指定运行在 CPU7 ：
```bash
           repro-203     [006] .....    60.635704: sched_process_fork: comm=repro pid=203 child_comm=repro child_pid=204
           repro-203     [006] d..2.    60.635707: sched_wakeup_new: comm=repro pid=204 prio=120 target_cpu=007
```
以下是在 wake_up_new_task(pid=204) 的捕获事件，这是重头戏：
```bash
           repro-203     [006] d..3.    60.635709: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=7 next_before=idle_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=204 comm="repro" flags=132
           repro-203     [006] d..2.    60.635710: rec: (__resched_curr+0x0/0x1c0) rq_cpu=7 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/7"
           repro-203     [006] d..2.    60.635711: ipi_send_cpu: cpu=7 callsite=wakeup_preempt+0x4b/0xa0 callback=0x0
           repro-203     [006] d..2.    60.635715: rec: (__resched_curr+0x0/0x1c0) rq_cpu=7 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/7"
           repro-203     [006] d..3.    60.635716: wup_ret: (wake_up_new_task+0x19d/0x310 <- wakeup_preempt) rq_cpu=7 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=204 pcomm="repro"
```
wake_up_new_task() 调用 wakeup_preempt() 。在执行该函数前，RQ(CPU7) 的 next_class 为 IDLE ，而该线程的调度策略为 FAIR 。所以按该函数的执行流程，最终结果（见最后一条事件）为：next_class 为 FAIR ，CPU7 和线程被设为重调度。
见 wakeup_preempt() 的实现：
```c
void wakeup_preempt(struct rq *rq, struct task_struct *p, int flags)
{
	struct task_struct *donor = rq->donor;

	if (p->sched_class == rq->next_class) {
		rq->next_class->wakeup_preempt(rq, p, flags);

	} else if (sched_class_above(p->sched_class, rq->next_class)) {
		rq->next_class->wakeup_preempt(rq, p, flags);
		resched_curr(rq);
		rq->next_class = p->sched_class;
	}
	...
}
```
结合捕获事件，很显然，执行点是在 `else if` 的作用域内。
注意，捕获事件中出现两次 __resched_curr() ，第一个是 `idle_sched_class` 的 `.wakeup_preempt()` ，其实现：`resched_curr(rq);` ；第二个才是 wakeup_preempt() 调用的。

然后，继续按子线程的执行，它把线程的 CPU 亲和性更改为 CPU6 ，即和它一样的 CPU ，见以下事件：
```bash
           repro-203     [006] d..2.    60.635721: sched_migrate_task: comm=repro pid=204 prio=120 orig_cpu=7 dest_cpu=6
           repro-203     [006] d..3.    60.635722: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=6 next_before=fair_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=204 comm="repro" flags=0
           repro-203     [006] d..2.    60.635724: rec: (__resched_curr+0x0/0x1c0) rq_cpu=6 tif=5 next=fair_sched_class+0x0/0xf0 pid=203 pcomm="repro"
           repro-203     [006] dl.3.    60.635724: wup_ret: (move_queued_task+0x183/0x220 <- wakeup_preempt) rq_cpu=6 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=204 pcomm="repro"
           repro-203     [006] d..2.    60.635727: sched_switch: prev_comm=repro prev_pid=203 prev_prio=120 prev_state=R ==> next_comm=repro next_pid=204 next_prio=120
```
注意，wakeup_preempt() 被 move_queued_task() 调用，而它被 affine_move_task() 调用。
以下是 move_queued_task() 的实现：
```c
static struct rq *move_queued_task(struct rq *rq, struct rq_flags *rf,
				   struct task_struct *p, int new_cpu)
{
	lockdep_assert_rq_held(rq);

	deactivate_task(rq, p, DEQUEUE_NOCLOCK);
	set_task_cpu(p, new_cpu);
	rq_unlock(rq, rf);

	rq = cpu_rq(new_cpu);

	rq_lock(rq, rf);
	WARN_ON_ONCE(task_cpu(p) != new_cpu);
	activate_task(rq, p, 0);
	wakeup_preempt(rq, p, 0);

	return rq;
}
```
这里就有点出现端倪了，把线程从 CPU7 的 RQ 移出后，并没有把对应的 next_class 还原回之前的 class（结合新建该线程的事件可知，前 next_class 为 IDLE），这是主要隐患。

顺着捕获事件的时间戳，发现此时 CPU7 处于 IDLE 循环，且回应了 IPI 重调度中断，执行 schedule_idle() ：
```bash
          <idle>-0       [007] dnh1.    60.635735: reschedule_entry: vector=253
          <idle>-0       [007] .N.1.    60.635745: sched_idle: (schedule_idle+0x4/0x40)
```
但结合以上事件可知，其 __schedule() 的执行流程是：
```c
static void __sched notrace __schedule(int sched_mode)
{
	...
	if (sched_mode == SM_IDLE) {
		/* SCX must consult the BPF scheduler to tell if rq is empty */
		if (!rq->nr_running && !scx_enabled()) {
			next = prev;
			goto picked;
		}
	} else if ...
	...
picked:
	clear_tsk_need_resched(prev);
	clear_preempt_need_resched();
}
```
由此得知，CPU7 并没有获取到 next 任务，所以浪费了一次重调度的机会。

把视角回到 repro 的父进程，此时他已经完成了对 `child_pid=203` 的循环，进行下一次循环，即再次 fork 子进程：
```bash
           repro-181     [003] .....    60.638689: sched_process_fork: comm=repro pid=181 child_comm=repro child_pid=205
           repro-181     [003] d..2.    60.638691: sched_wakeup_new: comm=repro pid=205 prio=120 target_cpu=007
           repro-181     [003] d..3.    60.638692: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=7 next_before=fair_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=205 comm="repro" flags=132
           repro-181     [003] d..3.    60.638692: wup_ret: (wake_up_new_task+0x19d/0x310 <- wakeup_preempt) rq_cpu=7 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=205 pcomm="repro"
```
这时有意思的来了，子进程的 PID 为 205 ，它指定在 CPU7 运行。看第三条事件，此时 RQ(CPU7) 的 next_class 为 FAIR 。我们指定此时 CPU7 其实仍处于 IDLE 循环，但它的 `rq->next_class` 却是 FAIR 。而且该事件片段内并没有 __resched_curr 事件，所以说确认它执行在 wakeup_preempt() 的 `if (p->sched_class == rq->next_class)` 子作用域，此时它执行的是 FAIR 类的 `.wakeup_preempt()` 回调。注意该回调的实现 wakeup_preempt_fair() ，它并不对刚新建的任务进行重调度：
```c
static void wakeup_preempt_fair(struct rq *rq, struct task_struct *p, int wake_flags)
{
	...
	/*
	 * Ignore wakee preemption on WF_FORK as it is less likely that
	 * there is shared data as exec often follow fork. Do not
	 * preempt for tasks that are sched_delayed as it would violate
	 * EEVDF to forcibly queue an ineligible task.
	 */
	if ((wake_flags & WF_FORK) || pse->sched_delayed)
		return;
	...
}
```
所以父进程完成 fork 后，睡眠了 1 秒，发现子线程得不到执行，反馈 `timeout=1` ，并向该线程发出 SIGKILL 信号：
```bash
           repro-181     [003] d..1.    61.640548: signal_generate: sig=9 errno=0 code=0 comm=repro pid=205 grp=1 res=0
           ...
          <idle>-0       [006] d.s3.    68.135990: ipi_send_cpu: cpu=7 callsite=add_timer_on+0xee/0x140 callback=0x0
          <idle>-0       [007] dnh1.    68.136016: reschedule_entry: vector=253
          <idle>-0       [007] .N.1.    68.136025: sched_idle: (schedule_idle+0x4/0x40)
          <idle>-0       [007] d..2.    68.136028: sched_switch: prev_comm=swapper/7 prev_pid=0 prev_prio=120 prev_state=R ==> next_comm=repro next_pid=205 next_prio=120
           repro-205     [007] .....    68.136046: sched_process_exit: comm=repro pid=205 prio=120 group_dead=true
           repro-205     [007] d..2.    68.136089: signal_generate: sig=17 errno=0 code=2 comm=repro pid=181 grp=1 res=1
           repro-205     [007] d..5.    68.136090: sched_waking: comm=repro pid=181 prio=120 target_cpu=003
           repro-205     [007] d..5.    68.136091: ipi_send_cpu: cpu=3 callsite=ttwu_queue_wakelist+0xdf/0x100 callback=generic_smp_call_function_single_interrupt+0x0/0x20
           repro-205     [007] d..2.    68.136100: sched_switch: prev_comm=repro prev_pid=205 prev_prio=120 prev_state=Z ==> next_comm=swapper/7 next_pid=0 next_prio=120
```
而且还很有意思的是，在父进程向子线程（PID=205）发送 SIGKILL 信号的 7 秒后，CPU7 是因为 CPU6 发送 IPI 重调度中断，才通过 schedule_idle() 调度子线程。

现在已经找到根因了，原因是子进程的线程，新建时指定要运行的 CPU 等于后续父进程 fork 子进程时指定要运行的 CPU ，就会出现 timeout=1 。
结合以上的捕获，子进程运行在 CPU6 ，它的新线程的 CPU 为 7 ，在 sched_wakeup_new() 时，把 CPU7 的 `rq->next_class` 从 DILE 设为 FAIR ，CPU7 和它正运行 IDLE 线程设为重新调度 。然后回到 repro 子进程的代码，把线程的 CPU 换为 6 时，CPU7 的 `rq->next_class` 仍为 FAIR 。稍后 CPU7 也执行了一次 schedule_idle() ，但其队列并没有可调度的任务，把重调度标志清除了。在后续的父进程再次 fork 子进程时，子进程的 CPU 也是 7 。在执行 sched_wakeup_new() 的 wakeup_preempt() ，只满足了 `if(p->sched_class == rq->next_class)` ，其子作用域没有 `resched_curr(rq);` ，即没有给 CPU7 和它正运行 IDLE 线程设为重新调度，所以该子进程较长时间得不到执行。

# 问题修复
## 能否直接在move_queued_task()降等级？
结合以上事件推理，出现的问题点是在 move_queued_task() ，那么能否这样：
```patch
diff --git a/kernel/sched/core.c b/kernel/sched/core.c
index 7d0a862a8c75..fc52fa1d010a 100644
--- a/kernel/sched/core.c
+++ b/kernel/sched/core.c
@@ -2437,6 +2437,7 @@ static struct rq *move_queued_task(struct rq *rq, struct rq_flags *rf,
        lockdep_assert_rq_held(rq);
 
        deactivate_task(rq, p, DEQUEUE_NOCLOCK);
+       rq->next_class = rq->donor->sched_class;
        set_task_cpu(p, new_cpu);
        rq_unlock(rq, rf);
```
在提交 704069649b5b 中，move_queued_task() 的孪生兄弟 move_queued_task_locked() 也有修改：
```patch
@@ -3899,6 +3875,7 @@ void move_queued_task_locked(struct rq *src_rq, struct rq *dst_rq, struct task_s
 	deactivate_task(src_rq, task, 0);
 	set_task_cpu(task, dst_rq->cpu);
 	activate_task(dst_rq, task, 0);
+	wakeup_preempt(dst_rq, task, 0);
 }
```
它也调用了 wakeup_preempt() ，它间接被 affine_move_task() 调用：
```
affine_move_task()
  ->stop_one_cpu_nowait(push_cpu_stop)

stopper kthread
  ->push_cpu_stop()
      ->move_queued_task_locked()
```
当然，它和 move_queued_task() 最大的区别就是调用点。在 affine_move_task() 的开头，就检测任务 `p` 指定运行的 CPU ，是否是 cpus_mask 的一份子（sched_proxy 未开启，先忽略），再然后检测是否允许 MIGRATE PUSH ，且该操作未进行中，则可以调用 stop_one_cpu_nowait() ：
```c
static int affine_move_task(struct rq *rq, struct task_struct *p, struct rq_flags *rf,
			    int dest_cpu, unsigned int flags) // flags == SCA_USER
{
	...
	/*
	 * Can the task run on the task's current CPU? If so, we're done
	 *
	 * We are also done if the task is the current donor, boosting a lock-
	 * holding proxy, (and potentially has been migrated outside its
	 * current or previous affinity mask)
	 */
	if (cpumask_test_cpu(task_cpu(p), &p->cpus_mask) ||
	    (task_current_donor(rq, p) && !task_current(rq, p))) {
		struct task_struct *push_task = NULL;

		if ((flags & SCA_MIGRATE_ENABLE) &&
		    (p->migration_flags & MDF_PUSH) && !rq->push_busy) {
			rq->push_busy = true;
			push_task = get_task_struct(p);
		}

		...

		preempt_disable();
		task_rq_unlock(rq, p, rf);
		if (push_task) {
			stop_one_cpu_nowait(rq->cpu, push_cpu_stop,
					    p, &rq->push_work);
		}
		preempt_enable();

		...

		return 0;
	}
	...
}
```
其中，第一个条件判断 `cpumask_test_cpu(task_cpu(p), &p->cpus_mask)` ，值得说明一下。repro 子进程的 `pthread_setaffinity_np()` ，对应的是系统调用 sched_setaffinity() 。在执行过程中，在调用 affine_move_task() 之前，就调用了 do_set_cpus_allowed() ，把对任务 p 的新 CPU 亲和性位图，更新到 p->cpus_mask 。

所以，能在 affine_move_task() 调用 move_queued_task() 的条件是：
1. 任务 `p` 的 CPU 不是该任务的 cpu_mask 一份子;
2. p->migration_pending 不为空
3. 还有：
```c
static int affine_move_task(struct rq *rq, struct task_struct *p, struct rq_flags *rf,
			    int dest_cpu, unsigned int flags) // flags == SCA_USER
{
	...
	if (task_on_cpu(rq, p) || READ_ONCE(p->__state) == TASK_WAKING) {
		...
	} else {

		if (!is_migration_disabled(p)) {
			if (task_on_rq_queued(p)) // 这很重要，要求 p 任务必须仍在 rq 中
				rq = move_queued_task(rq, rf, p, dest_cpu);
			...
		}
		task_rq_unlock(rq, p, rf);
		...
	}
	...
}
```

回到正题，如果允许 `rq->next_class` 在 move_queued_task() 朝反方向走，则 move_queued_task_locked() 也需要这样的操作。
但如果这两处地方允许 `rq->next_class` 朝反方向走，会有两个隐患（其中最后一个最严重）：
1. 假设 CPUA 正在运行 FAIR 任务，同时它的就绪队列有一个 RT 任务，其 `rq->next_class` 必定为 RT 。CPUA 在触发调度前，突然有一个 FAIR 任务迁移过来，但过一会又被其它 CPU 迁移出去，这时的 CPUA 的 `rq->next_class` 是什么？根据在 move_queued_task() 的改动，它已经变为 FAIR 。这是不对的，应当是 RT 才对。虽说在调度时，根据这个情景，以及 __pick_next_task() 的实现，最终仍会把 RT 任务作为下次执行的对象，`rq->next_class` 会重新设为 RT 。所以说这个隐患不算严重。下一个情景的情况更为严重。
2. 假设 CPUA 正在运行 FAIR 任务，且对应的就绪队列无其它可调度的任务。当该任务因陷入睡眠而进入调度时，不管是可中断睡眠还是不可中断睡眠，都会进入 __pick_next_task() 的快速路径，即调用 pick_next_task_fair() ，最终会跳转到 idle 标签，调用 sched_balance_newidle() 。在该函数有一个释放和再次获取同一个 rq_lock 之间的窗口期，调用 sched_balance_rq() 从别的 CPU 拉取任务来执行。假设在这个窗口期内，有一个**仍在其它就绪队列**的 RT 任务迁移到 CPUA（ `rq->next_class` 已同步为 RT），然后又来了一个**仍在其它就绪队列**的 FAIR 任务也迁移到这里，但又被其它 CPU 迁移出去。这时根据在 move_queued_task() 的改动，`rq->next_class`已经变为 FAIR 。假设 sched_balance_rq() 返回 0 ，表示拉取不到任何一个任务来执行，sched_balance_newidle() 因条件判断 `sched_class_above(this_rq->next_class, &fair_sched_class)` 为 `False` ，其返回值为 0 。从 pick_next_task_fair() 回到 __pick_next_task() ，返回 NULL ，则只能执行 IDLE 任务，却殊不知就绪队列内仍有一个 RT 任务在等待被 PICK 来执行。

> 后面会展开细节来说明这个隐患。

## 正确的降等级位置
那么正确的位置在哪里？
```patch
diff --git a/kernel/sched/core.c b/kernel/sched/core.c
index 7d0a862a8c75..e0bff1456785 100644
--- a/kernel/sched/core.c
+++ b/kernel/sched/core.c
@@ -6789,6 +6789,7 @@ static void __sched notrace __schedule(int sched_mode)
                /* SCX must consult the BPF scheduler to tell if rq is empty */
                if (!rq->nr_running && !scx_enabled()) {
                        next = prev;
+                       rq->next_class = next->sched_class;
                        goto picked;
                }
        } else if (!preempt && prev_state) {
```
这个补丁预防的是当 CPU 处于 IDLE 时，任务入队但又出队（对应 CPU 被设为重调度），导致该队列的 `next_class` 仍是上一个任务入队时的 class ，该 CPU 重调度机会被浪费，且下次的 wakeup_preempt() ，如果唤醒任务的调度类小于等于上一个任务的调度类时，resched_curr() 得不到执行，无法抢占当前任务来执行。
为什么一定加在这里？这样行不行？见以下代码：
```c
static void __sched notrace __schedule(int sched_mode)
{
	prev_state = READ_ONCE(prev->__state);
	if (sched_mode == SM_IDLE) {
		/* SCX must consult the BPF scheduler to tell if rq is empty */
		if (!rq->nr_running && !scx_enabled()) {
			next = prev;
			goto picked;
		}
	} else if (!preempt && prev_state) {
		...
	}

pick_again:
	next = pick_next_task(rq, rq->donor, &rf);
	rq_set_donor(rq, next);
	// rq->next_class = next->sched_class; 被移动到 picked 标签下面
	if (unlikely(task_is_blocked(next))) {
		next = find_proxy_task(rq, next, &rf);
		if (!next)
			goto pick_again;
		if (next == rq->idle)
			goto keep_resched;
	}
picked:
	rq->next_class = next->sched_class;
	clear_tsk_need_resched(prev);
	clear_preempt_need_resched();
keep_resched:
}
```
这样不行，这样就忽略了 `CONFIG_SCHED_PROXY_EXEC` ，如果 `if (next == rq->idle)` 为 `True` ，则就越过了 picked 标签下的代码。

# 附加sched_ext类验证问题
## 启用sched_ext类来复现
其实我们还忽略了一个场景，以上场景 sched_ext 类并没有涉及，如果加上它会怎么样。现在把树基线 checkout 到提交 704069649b5b（即坏树），追加配置 `CONFIG_SCHED_CLASS_EXT` 。然后，为了能让 sched_ext 类真正生效，且 FAIR 类仍然能正常使用，则要求：`scx_switched_all()` 为 `False` ，且 `scx_enabled()` 为 `True` 。这需要通过 eBPF 引入一个调度器，内核开发者已经在内核 tools/sched_ext/ 提供大量的例程。这里需要用到 tools/sched_ext/scx_qmap ，因为该例程提供了能让 sched_ext 和 FAIR 类共存的参数。见以下编译方法：
```bash
make -C tools/sched_ext/ CLANG=clang-19 LLVM_STRIP=llvm-strip-19
# 以下操作是因为 QEMU 无对应的动态库，需要把它作为静态库编入程序中
cd tools/sched_ext/
gcc -static -pthread -o build/bin/scx_qmap \
    build/obj/sched_ext/scx_qmap.o \
    build/obj/libbpf/libbpf.a \
    -lelf -lz -lpthread
```
在 QEMU 终端，使用以下命令执行：
```bash
/mnt/host/scx_qmap -p > /dev/null &
```
出现以下信息，说明加载成功。而且需要特别注意 “(partial)” ，这是 sched_ext 和 FAIR 类共存的标识：
```bash
[   31.151476] sched_ext: BPF scheduler "qmap" enabled (partial)
```
随后执行程序 `repro` ，结果很令人吃惊，竟然没有出现 timeout=1 ：
```
repro: iters=512 timeout_ms=1000
iter=0 parent_cpu=5 child_cpu=6 child_pid=187 wait_us=2926 timeout=0
iter=1 parent_cpu=5 child_cpu=8 child_pid=189 wait_us=2697 timeout=0
iter=2 parent_cpu=4 child_cpu=9 child_pid=191 wait_us=1868 timeout=0
iter=3 parent_cpu=4 child_cpu=10 child_pid=193 wait_us=1341 timeout=0
iter=4 parent_cpu=4 child_cpu=11 child_pid=195 wait_us=1782 timeout=0
iter=5 parent_cpu=4 child_cpu=12 child_pid=197 wait_us=2257 timeout=0
iter=6 parent_cpu=4 child_cpu=13 child_pid=199 wait_us=1342 timeout=0
iter=7 parent_cpu=4 child_cpu=14 child_pid=201 wait_us=1262 timeout=0
iter=8 parent_cpu=4 child_cpu=15 child_pid=203 wait_us=2286 timeout=0
...
iter=505 parent_cpu=7 child_cpu=14 child_pid=1197 wait_us=869 timeout=0
iter=506 parent_cpu=7 child_cpu=13 child_pid=1199 wait_us=1892 timeout=0
iter=507 parent_cpu=7 child_cpu=9 child_pid=1201 wait_us=2463 timeout=0
iter=508 parent_cpu=7 child_cpu=15 child_pid=1203 wait_us=2461 timeout=0
iter=509 parent_cpu=7 child_cpu=13 child_pid=1205 wait_us=1491 timeout=0
iter=510 parent_cpu=7 child_cpu=6 child_pid=1207 wait_us=1436 timeout=0
iter=511 parent_cpu=7 child_cpu=9 child_pid=1209 wait_us=1431 timeout=0
summary: iters=512 timeouts=0 total_ms=1122.526
```
> 完整信息在本仓库的 repro/repro-test-in-bad-tree-with-SCX.log

这是为什么？我继续使用 trace.sh 去捕获数据，和之前的数据对比，发现差别很大。我们从子进程创建线程时开始。
我们基于以下信息找到对应的捕获信息：
```
iter=7 parent_cpu=4 child_cpu=14 child_pid=201 wait_us=1262 timeout=0
iter=8 parent_cpu=4 child_cpu=15 child_pid=203 wait_us=2286 timeout=0
```
找到子进程 pid=201 的捕获数据，在创建线程，其 PID 为 202 ，指定的 CPU 为 15 ：
```bash
           repro-201     [014] .....   149.780503: sched_process_fork: comm=repro pid=201 child_comm=repro child_pid=202
           repro-201     [014] d..2.   149.780507: rec: (__resched_curr+0x0/0x1c0) rq_cpu=15 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/15"
           repro-201     [014] d..2.   149.780507: ipi_send_cpu: cpu=15 callsite=enqueue_task_fair+0x8d3/0x9a0 callback=0x0
           repro-201     [014] d..2.   149.780511: sched_wakeup_new: comm=repro pid=202 prio=120 target_cpu=015
```
随后把 CPU15 的 `rq->next_class` 设为 FAIR ，而且 CPU15 仍处于 IDLE 循环：
```bash
           repro-201     [014] d..3.   149.780512: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=15 next_before=idle_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=202 comm="repro" flags=132
           repro-201     [014] d..2.   149.780512: rec: (__resched_curr+0x0/0x1c0) rq_cpu=15 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/15"
           repro-201     [014] d..2.   149.780513: rec: (__resched_curr+0x0/0x1c0) rq_cpu=15 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/15"
           repro-201     [014] d..3.   149.780513: wup_ret: (wake_up_new_task+0x19d/0x360 <- wakeup_preempt) rq_cpu=15 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=202 pcomm="repro"
```
然后就是线程被迁移到与子线程的 CPU ，即 CPU14 ，并进行了调度切换：
```bash
           repro-201     [014] d..2.   149.780517: sched_migrate_task: comm=repro pid=202 prio=120 orig_cpu=15 dest_cpu=14
           repro-201     [014] d..3.   149.780518: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=14 next_before=fair_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=202 comm="repro" flags=0
           repro-201     [014] d..2.   149.780519: rec: (__resched_curr+0x0/0x1c0) rq_cpu=14 tif=5 next=fair_sched_class+0x0/0xf0 pid=201 pcomm="repro"
           repro-201     [014] dl.3.   149.780519: wup_ret: (move_queued_task+0x18c/0x240 <- wakeup_preempt) rq_cpu=14 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=202 pcomm="repro"
           repro-201     [014] dl.3.   149.780521: pntf: (pick_next_task_fair+0x4/0x840) cpu=14 next_class=fair_sched_class+0x0/0xf0 ttwu_pending=0 rd_overloaded=1 avg_idle=1000000 sd_max_newidle_lb_cost=1662 prev="repro" pid=201
           repro-201     [014] dl.3.   149.780521: pntf_ret: (__schedule+0x616/0xee0 <- pick_next_task_fair) retval=0xffff9426423c0000 next_class=fair_sched_class+0x0/0xf0
           repro-201     [014] d..2.   149.780522: sched_switch: prev_comm=repro prev_pid=201 prev_prio=120 prev_state=R ==> next_comm=repro next_pid=202 next_prio=120
```
接下来重头戏来了，把视角移动到 CPU15 ，它的 `rq->next_class` 已设为 FAIR，此时 CPU15 在做什么：
```bash
          <idle>-0       [015] dnh1.   149.780535: reschedule_entry: vector=253
          <idle>-0       [015] .N.1.   149.780551: sched_idle: (schedule_idle+0x4/0x40)
          <idle>-0       [015] dN.3.   149.780553: pntf: (pick_next_task_fair+0x4/0x840) cpu=15 next_class=fair_sched_class+0x0/0xf0 ttwu_pending=0 rd_overloaded=1 avg_idle=1000000 sd_max_newidle_lb_cost=901 prev="swapper/15" pid=0
          <idle>-0       [015] dN.3.   149.780557: pntf_ret: (__schedule+0x616/0xee0 <- pick_next_task_fair) retval=0x0 next_class=fair_sched_class+0x0/0xf0
```
回顾之前没有启动 sched_ext 类时的坏树，这时的 schedule_idle() 是没有调用 pick_next_task_fair() ，为什么启动 sched_ext 类后就调用了？而且从 pick_next_task_fair() 返回时，为什么返回值为 0x0 ？
原因很简单，因为 `!rq->nr_running && !scx_enabled()` 中的 scx_enabled() 返回 `True` ，让它调用 pick_next_task() ：
```c
static void __sched notrace __schedule(int sched_mode)
{
	prev_state = READ_ONCE(prev->__state);
	if (sched_mode == SM_IDLE) {
		/* SCX must consult the BPF scheduler to tell if rq is empty */
		if (!rq->nr_running && !scx_enabled()) {
			next = prev;
			goto picked;
		}
	} else if (!preempt && prev_state) {
		...
	}

pick_again:
	next = pick_next_task(rq, rq->donor, &rf);
	...
}
```
而且在 pick_next_task() -> __pick_next_task() ，开头就判断 sched_ext 是否启用了，是则按类序获取下一个任务：
```c
static inline struct task_struct *
__pick_next_task(struct rq *rq, struct task_struct *prev, struct rq_flags *rf)
{
	const struct sched_class *class;
	struct task_struct *p;

	rq->dl_server = NULL;

	if (scx_enabled())
		goto restart;

	...

restart:
	prev_balance(rq, prev, rf);

	for_each_active_class(class) {

		... /* 按调度类的优先级，从高到低获取下一个任务 */

		return p;
	}

	BUG(); /* The idle class should always have a runnable task. */
}
```
但由于获取不了任何可调度的任务，所以返回 NULL ，继续执行 IDLE 任务，把 `rq->next_class` 设为 DILE 类。

然后看父进程 fork 子进程（PID=203），指定在 CPU15 运行。由于 `rq->next_class` 为 DILE 类，所以能在 wakeup_preempt() 调用 __resched_curr() ，给 CPU15 和运行在 CPU15 的任务设重调度标签，所以就没有出现 timeout=1 ：
```bash
           repro-186     [004] .....   149.782328: sched_process_fork: comm=repro pid=186 child_comm=repro child_pid=203
           repro-186     [004] d..2.   149.782331: sched_wakeup_new: comm=repro pid=203 prio=120 target_cpu=015
           repro-186     [004] d..3.   149.782332: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=15 next_before=idle_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=203 comm="repro" flags=132
           repro-186     [004] d..2.   149.782333: rec: (__resched_curr+0x0/0x1c0) rq_cpu=15 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/15"
           repro-186     [004] d..2.   149.782333: ipi_send_cpu: cpu=15 callsite=wakeup_preempt+0x4b/0xa0 callback=0x0
           repro-186     [004] d..2.   149.782336: rec: (__resched_curr+0x0/0x1c0) rq_cpu=15 tif=4 next=idle_sched_class+0x0/0xf0 pid=0 pcomm="swapper/15"
           repro-186     [004] d..3.   149.782337: wup_ret: (wake_up_new_task+0x19d/0x360 <- wakeup_preempt) rq_cpu=15 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=203 pcomm="repro"
```

# 还有问题待解决
我提出的修复已经把这个问题解决了，但我看 Peter Zijlstra 的修复提交时（在本仓库的 linux-v6.19/fix.patch ），发现 sched_balance_newidle() 也有修复改动。他是这样解释的：
```
     - when hitting newidle balance from the idle thread, it would elevate
       rb->next_class from &idle_sched_class to &fair_sched_class, causing
       later wakeup_preempt() calls to not hit the sched_class_above()
       case, and not issue resched_curr().
    
       Notably, this modification pattern should only lower the
       next_class, and never raise it. Create two new helper functions to
       wrap this.
```
那时思来想去，并没有发现这个修复和测试程序 repro 有直接的联系。

## 尝试在repro找到复现方法
回顾之前的 repro 测试，发现一个端倪，就是在 repro 的子进程创建线程，并绑定到子进程的 CPU 时，前 CPU 会收到重调度中断，并设置对应的重调度标签。那时我认为，在中断返回时会进行调度，但根据捕获信息可知，调度是在 schedule_idle() ，而不是中断返回前。而且根据 `__schedule(SM_IDLE)` 的执行流程可知，此时并不会执行任何调度，直接返回。回顾相关代码：
```c
static void __sched notrace __schedule(int sched_mode)
{
	if (sched_mode == SM_IDLE) {
		/* SCX must consult the BPF scheduler to tell if rq is empty */
		if (!rq->nr_running && !scx_enabled()) {
			next = prev;
			goto picked;
		}
	} ...
}
```

所以，我先试着看看能不能让它在 IDLE 循环时的中断，其返回前执行一次调度，但发现根本行不通。在进入中断时，会调用 irqentry_enter() ，把 `exit_rcu` 设为 True ：
```c
noinstr irqentry_state_t irqentry_enter(struct pt_regs *regs)
{
	irqentry_state_t ret = {
		.exit_rcu = false,
	};

	...
	if (!IS_ENABLED(CONFIG_TINY_RCU) &&
	    (is_idle_task(current) || arch_in_rcu_eqs())) {
		...

		ret.exit_rcu = true;
		return ret;
	}
	...
}
```
在中断返回前夕，会调用 irqentry_exit() ，会检测 `exit_rcu` ，如果为 True ，则并不会执行调度：
```c
noinstr void irqentry_exit(struct pt_regs *regs, irqentry_state_t state)
{
	lockdep_assert_irqs_disabled();

	/* Check whether this returns to user mode */
	if (user_mode(regs)) {
		irqentry_exit_to_user_mode(regs);
	} else if (!regs_irqs_disabled(regs)) {
		/*
		 * If RCU was not watching on entry this needs to be done
		 * carefully and needs the same ordering of lockdep/tracing
		 * and RCU as the return to user mode path.
		 */
		if (state.exit_rcu) {
			...
			return;
		}

		instrumentation_begin();
		if (IS_ENABLED(CONFIG_PREEMPTION))
			irqentry_exit_cond_resched();	// 这里执行调度

		/* Covers both tracing and lockdep */
		trace_hardirqs_on();
		instrumentation_end();
	} else {
		/*
		 * IRQ flags state is correct already. Just tell RCU if it
		 * was not watching on entry.
		 */
		if (state.exit_rcu)
			ct_irq_exit();
	}
}
```
所以说这条路直接断了，但是我又回想起，漏了 sched_ext 类没有启用，而且在 `__schedule(SM_IDLE)` ，会检测 `scx_enabled()` 。如果返回 True ，则不会跳转到 picked 标签，而是会调用 pick_next_task() ，会走到 pick_next_task_fair() 。

但这样仍然不够，不能用 repro 来复现，因为子进程创建线程时，在迁移到子进程的 CPU 前，会把初始指定的 CPU 的 `rq->next_class` 设为 FAIR 类。当该 CPU 响应重调度 IPI 后，执行 schedule_idle() ，由于它的 `rq->next_class` 已经是 FAIR ，在 sched_balance_newidle() 也再次设为 FAIR ，即无法复现 IDLE -> FAIR 的情况。所以不能使用 repro 复现，需要新的方法复现，让 CPU 和正在运行的任务设为重调度的情况下，其 `rq->next_class` 不变，仍为 IDLE ，或者总是比 FAIR 类低优先级。

## 使用scx_qmap和timer复现
其实可以是由 timer 复现，因为 add_timer_on() 会调用 wake_up_idle_cpu() ，给目标 CPU 的 curr 设为重调度，并发送重调度 IPI ，具体的调用流程为：
```
add_timer_on()
  -> internal_add_timer()
    -> enqueue_timer()
      -> trigger_dyntick_cpu()
        -> wake_up_nohz_cpu()
          -> wake_up_idle_cpu()
```
注意，trigger_dyntick_cpu() 有三个条件：
* `!is_timers_nohz_active()` 直接返回；
* `timer->flags & TIMER_DEFERRABLE` 直接返回（deferrable timer 不 IPI）；
* `base->is_idle` 为真才调用 wake_up_nohz_cpu，且 timer 必须是 pinned（或 nohz_full）。

基于此我们就能写一个内核模块，新建一个 timer ，每隔一段时间重复计时。很简单，就这样：
```c
static struct timer_list kick_timer;

static void kick_timer_fn(struct timer_list *t)
{
	mod_timer(t, jiffies + msecs_to_jiffies(20));
}

static int __init idle_kick_init(void)
{
	timer_setup(&kick_timer, kick_timer_fn, TIMER_PINNED);
	/* 第一次 1s 后开始，之后每 20ms */
	mod_timer(&kick_timer, jiffies + msecs_to_jiffies(1000));
	return 0;
}
```
也可以这样，比前者更容易复现。但仅限于在树内，需直接编入内核，因为 idle_task() 没有引出：
```c
int cpu = 15;
static struct timer_list kick_timer;

static void kick_timer_fn(struct timer_list *t)
{
	struct task_struct *idle = idle_task(cpu);

	if (idle) {
		set_tsk_thread_flag(idle, TIF_NEED_RESCHED);
		smp_ops.smp_send_reschedule(cpu);
	}
	mod_timer(t, jiffies + msecs_to_jiffies(20));
}

static int __init idle_kick_init(void)
{
	if (cpu < 0 || cpu >= nr_cpu_ids)
		return -EINVAL;

	timer_setup(&kick_timer, kick_timer_fn, 0);
	/* 第一次 1s 后开始，之后每 20ms */
	mod_timer(&kick_timer, jiffies + msecs_to_jiffies(1000));
	pr_info("idle_kick: target cpu=%d\n", cpu);
	return 0;
}
```

把以上模块编译完成后，在 QEMU 终端，使用以下命令执行。
先加载内核模块：
```bash
insmod idle_tick.ko
```
运行 `scx_qmap -p` ，确保 schedule_idle() 走类序，调用 sched_balance_newidle() ：
```bash
/mnt/host/scx_qmap -p > /dev/null &
```
继续在终端执行以下命令，目的是想让调度域的 `overloaded` 设为 1 ，否则不会进入 sched_balance_newidle() 的窗口期：
```bash
for i in 0 1 2 3; do
	taskset -c 14 sh -c 'while :; do :; done' &
done
```
最后执行 trace.sh 捕获信息。

在运行过程中捕获到以下信息：
```bash
              sh-192     [014] dls2.  4096.427599: ipi_send_cpu: cpu=15 callsite=add_timer_on+0xee/0x140 callback=0x0
          <idle>-0       [015] dnh1.  4096.427612: reschedule_entry: vector=253
          <idle>-0       [015] .N.1.  4096.427623: sched_idle: (schedule_idle+0x4/0x40)
          <idle>-0       [015] dN.3.  4096.427625: pntf: (pick_next_task_fair+0x4/0x840) cpu=15 next_class=idle_sched_class+0x0/0xf0 ttwu_pending=0 rd_overloaded=1 avg_idle=1000000 sd_max_newidle_lb_cost=0 prev="swapper/15" pid=0
          <idle>-0       [015] dN.3.  4096.427629: pntf_ret: (__schedule+0x616/0xee0 <- pick_next_task_fair) retval=0x0 next_class=fair_sched_class+0x0/0xf0
```
其中 sh-192 是：
```bash
  192 0         2h43 sh -c while :; do :; done
```
没想到是 `while` 发出的，也侧面说明前者内核模块不行，可能需要后者内核模块来稳定触发才行。

---

使用后者内核模块，把它编入树内，接着继续执行以下命令：
```bash
/mnt/host/scx_qmap -p > /dev/null &

for i in 0 1 2 3; do
	taskset -c 14 sh -c 'while :; do :; done' &
done
```
结果捕获到以下信息：
```bash
              sh-182     [014] ..s..   253.531307: ipi_send_cpu: cpu=15 callsite=call_timer_fn+0x26/0x110 callback=0x0
          <idle>-0       [015] dnh1.   253.531328: reschedule_entry: vector=253
          <idle>-0       [015] .N.1.   253.531340: sched_idle: (schedule_idle+0x4/0x40)
          <idle>-0       [015] dN.3.   253.531342: pntf: (pick_next_task_fair+0x4/0x840) cpu=15 next_class=idle_sched_class+0x0/0xf0 ttwu_pending=0 rd_overloaded=1 avg_idle=1000000 sd_max_newidle_lb_cost=4640 prev="swapper/15" pid=0
          <idle>-0       [015] dN.3.   253.531344: pntf_ret: (__schedule+0x616/0xee0 <- pick_next_task_fair) retval=0x0 next_class=fair_sched_class+0x0/0xf0
```
其中 call_timer_fn() 调用了 kick_timer_fn() 。`sh-182` 依然是：
```bash
 182 0         2:35 sh -c while :; do :; done
```
回顾 trigger_dyntick_cpu() 的三个条件，其中一条是：timer 必须是 pinned （或 nohz_full）。本树配置并没有启用 nohz_full ，说明 kick_timer 已经绑定到 CPU14 。

## 解析问题
把目光转到 pick_next_task_fair() ，此时检测 `cfs_rq->nr_queued` 为 0 ，表示 FAIR 树为空，届时会跳转到 idle 标签，调用 sched_balance_newidle() 。这时提交 704069649b5b 对该函数的改动有问题了，这里贴出有问题的改动：
```patch
@@ -12911,7 +12917,7 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
 	t0 = sched_clock_cpu(this_cpu);
 	__sched_balance_update_blocked_averages(this_rq);
 
-	rq_modified_clear(this_rq);
+	this_rq->next_class = &fair_sched_class;
 	raw_spin_rq_unlock(this_rq);
 
 	for_each_domain(this_cpu, sd) {
```

这里埋了一个坑，前提交是把 `rq->queue_mask` 清零，而当前提交却是把 `rq->next_class` 还原为 FAIR 类。在释放到再次持有 rq_lock 的窗口期内：
* 如果拉取的 FAIR 任务数量为 0 ，且 `rq->next_class` 仍然为 FAIR 类，所以该函数返回 0 ，pick_next_task_fair() 返回 NULL 。如果在 sched_ext 类也没有 Pick 到下一个任务，则 `rq->next_class` 一直保持为 FAIR 类。最后由于 Pick 不到任何一个任务，就只能继续执行 IDLE 任务，此时 `rq->next_class` 更新为 DILE 类。
* 这个情况最为严重，如果有新 FAIR 任务的 wake_up_new_task() ，在调用 wakeup_preempt() 时，由于 `rq->next_class==FAIR` ，调用 wakeup_preempt_fair() ，然后因为 `if(test_tsk_need_resched(rq->curr))` 直接返回，导致新 FAIR 任务得不到执行。

## 解决方法
对于这种情况和场景，`rq->next_class` 从高降到低等级是允许的，因为这也从中说明此时暂无高优先级的任务可被调度；但从低升到高等级是不允许的，因为此时还没有在低优先级的类进行 Pick 和 balance/pull 操作（即 sched_ext 类），自然是不能预先“贷款”高等级类，且不符合概念“当前/未来一定会进行调度的类”。
所以在 sched_balance_newidle() 进行以下改动：
```patch
@@ -12917,7 +12917,8 @@ static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
        t0 = sched_clock_cpu(this_cpu);
        __sched_balance_update_blocked_averages(this_rq);
 
-       this_rq->next_class = &fair_sched_class;
+       if (sched_class_above(this_rq->next_class, &fair_sched_class))
+               this_rq->next_class = &fair_sched_class;
        raw_spin_rq_unlock(this_rq);
 
        for_each_domain(this_cpu, sd) {
```

但转过头又想到，balance/pull 操作并不会保证能拉取到任务，那么“高降到低等级是允许的”与概念并不相符，又该怎么解释？
事先确认的是，FAIR 类的 sched_ext 类的 balance/pull 操作集成在回调 `->pick_task()` 中，所以也在 sched_ext 类的 do_pick_task_scx() ，也有意思一致的改动：
```patch
@@ -2431,7 +2431,8 @@ do_pick_task_scx(struct rq *rq, struct rq_flags *rf, bool force_scx)
        /* see kick_cpus_irq_workfn() */
        smp_store_release(&rq->scx.kick_sync, rq->scx.kick_sync + 1);
 
-       rq->next_class = &ext_sched_class;
+       if (sched_class_above(this_rq->next_class, &ext_sched_class))
+               rq->next_class = &ext_sched_class;
 
        rq_unpin_lock(rq, rf);
        balance_one(rq, prev);
```

# 总结
根据以上的讲述，得出以下表格：
|路径	|现象	|修复|
|:--|:--|:--|
|path1：move + schedule_idle 短路	|repro timeout	|core.c SM_IDLE 归位（next->sched_class）|
|path2：newidle idle→fair 抬高	|SCX/timer 下 pick_next_task_fair() 把 next_class 从 idle ，升级到 fair	| fair.c / ext.c 的 rq_modified_begin() cap|
|SCX 下 repro 0 timeout	|不属于任何修复	|scx_enabled() 绕过短路 + __schedule() 的 pick_again 标签下的代码，把 next_class 归位 idle |

# 扩展：在move_queued_task()降等级会怎样？
## 问题所在
在小节《能否直接在move_queued_task()降等级？》讲过，如果在 move_queued_task() 允许朝反方向走，会有两个隐患，其中一个最为严重，就是：
* 假设 CPUA 正在运行 FAIR 任务，且对应的就绪队列无其它可调度的任务。当该任务因陷入睡眠而进入调度时，不管是可中断睡眠还是不可中断睡眠，都会进入 __pick_next_task() 的快速路径，即调用 pick_next_task_fair() ，最终会跳转到 idle 标签，调用 sched_balance_newidle() 。在该函数有一个释放和再次获取同一个 rq_lock 之间的窗口期，调用 sched_balance_rq() 从别的 CPU 拉取任务来执行。假设在这个窗口期内，有一个**仍在其它就绪队列**的 RT 任务迁移到 CPUA（ `rq->next_class` 已同步为 RT），然后又来了一个**仍在其它就绪队列**的 FAIR 任务也迁移到这里，但又被其它 CPU 迁移出去。这时根据在 move_queued_task() 的改动，`rq->next_class`已经变为 FAIR 。假设 sched_balance_rq() 返回 0 ，表示拉取不到任何一个任务来执行，sched_balance_newidle() 因条件判断 `sched_class_above(this_rq->next_class, &fair_sched_class)` 为 `False` ，其返回值为 0 。从 pick_next_task_fair() 回到 __pick_next_task() ，返回 NULL ，则只能执行 IDLE 任务，却殊不知就绪队列内仍有一个 RT 任务在等待被 PICK 来执行。

## 复现思路
基于以上假设，迁移的方式是什么？

### 能否使用睡眠唤醒的方式？
一开始我想过用睡眠唤醒的方式来复现，我们先指定 4 个角色，分别是 harness 、 stopper、rt_child 和 fair_child ，其中：
* harness 运行在 CPUB ，与 stopper 同步，负责对 rt_child 和 fair_child 的唤醒工作；
* stopper 仍属于 FAIR 类，一开始就运行在 CPUA ；
* rt_child 的调度策略为 SCHED_FIFO ，实时优先级为 10 ，起始指定在 CPUA 运行；
* fair_child 的调度策略为 SCHED_NORMAL ，起始指定在 CPUA 运行；

整体思路为：
* harness 与 stopper 通过 pipe 同步，harness 读，stopper 写。
* 当 stopper 完成写操作后就陷入睡眠，由于 CPUA 对应的就绪队列无任何可调度的任务，则会进行 balance/pull 操作，会打开一个释放和再次获取同一个 rq_lock 之间的窗口期。
* harrness 读到来自 stopper 的数据后，先唤醒 rt_child ，随后唤醒 fair_child ，两者都在 CPUA 的就绪队列。再然后把 fair_child 迁移走。
* 期间使用 trace.sh 捕获记录并观察现象。

但这里有两个问题：
1. 睡眠分为可中断睡眠和不可中断睡眠，又或者分为可 wait-loop 的睡眠和特殊睡眠（如 `__TASK_STOPPED` 、`__TASK_TRACED` 和 `TASK_FROZEN` 等，可通过 is_special_task_state() 判断），能使用哪种睡眠能更方便地复现？
2. 每次唤醒 rt_child 和 fair_child 时，是全程由 harness 负责吗？

---

其实可中断睡眠和不可中断睡眠都能复现。只不过因为 FAIR 类的 sched_delayed 机制，可中断睡眠的代码路径较为“曲折”。
这是怎么回事？我们回顾一遍睡眠的流程。想让一个任务睡眠，则给它设置对应的睡眠状态后，调用 schedule() 即可，其内部会把该任务从就绪队列移出（除了 sched_delay ）。先看在 __schedule() 的流程。
```c
static void __sched notrace __schedule(int sched_mode)
{
	...
	/* Task state changes only considers SM_PREEMPT as preemption */
	preempt = sched_mode == SM_PREEMPT;

	/*
	 * We must load prev->state once (task_struct::state is volatile), such
	 * that we form a control dependency vs deactivate_task() below.
	 */
	prev_state = READ_ONCE(prev->__state);
	if (sched_mode == SM_IDLE) {
		...
	} else if (!preempt && prev_state) {
		/*
		 * We pass task_is_blocked() as the should_block arg
		 * in order to keep mutex-blocked tasks on the runqueue
		 * for slection with proxy-exec (without proxy-exec
		 * task_is_blocked() will always be false).
		 */
		try_to_block_task(rq, prev, &prev_state,
				  !task_is_blocked(prev));
		switch_count = &prev->nvcsw;
	}
	...
}
```
首先，preempt 和睡眠是互斥的。比如说，当当前任务被设为 TASK_INTERRUPTIBLE 时，突然来了一个中断，当中断返回前被设为了重调度，调用 preempt_schedule_irq() 。该条件判断是判断如果当前调度是抢占模式，则不会把 @prev 任务从就绪队列移出。
```c
static bool try_to_block_task(struct rq *rq, struct task_struct *p,
			      unsigned long *task_state_p, bool should_block)
{
	...
	if (unlikely(is_special_task_state(task_state)))
		flags |= DEQUEUE_SPECIAL;

	/*
	 * __schedule()			ttwu()
	 *   prev_state = prev->state;    if (p->on_rq && ...)
	 *   if (prev_state)		    goto out;
	 *     p->on_rq = 0;		  smp_acquire__after_ctrl_dep();
	 *				  p->state = TASK_WAKING
	 *
	 * Where __schedule() and ttwu() have matching control dependencies.
	 *
	 * After this, schedule() must not care about p->state any more.
	 */
	block_task(rq, p, flags);
	return true;
}
```
以下是 block_task() 的实现，当 dequeue_task() 返回 True 时，表示 @p 已从就绪队列移出，否则就是 sched_delayed ：
```c
static void block_task(struct rq *rq, struct task_struct *p, int flags)
{
	if (dequeue_task(rq, p, DEQUEUE_SLEEP | flags))
		__block_task(rq, p);
}
```
以下是 dequeue_task() 的调用流程，核心点在 FAIR 类的 dequeue_entity() ：
```
dequeue_task
  -> sched_class->dequeue_task() -> dequeue_task_fair()
    -> dequeue_entities()
      -> dequeue_entity()
```
主要看条件判断 `flags & (DEQUEUE_SPECIAL | DEQUEUE_THROTTLE)` ，它先判断当前阻塞的类型是什么，以此确定是否使用 sched_delayed 机制。如果是特殊的，如 `__TASK_STOPPED` 、`__TASK_TRACED` 和 `TASK_FROZEN` 等，则不使用 schde_delayed 机制，直接从就绪队列移出（ dequeue_entity() 返回 True ）。这是因为特殊睡眠是不能频繁地被打断，重复睡眠唤醒（即 wait-loop ），而是不可打断睡眠。
```c
static bool
dequeue_entity(struct cfs_rq *cfs_rq, struct sched_entity *se, int flags)
{
	bool sleep = flags & DEQUEUE_SLEEP;
	int action = UPDATE_TG;

	...

	if (flags & DEQUEUE_DELAYED) {
		WARN_ON_ONCE(!se->sched_delayed);
	} else {
		bool delay = sleep;
		/*
		 * DELAY_DEQUEUE relies on spurious wakeups, special task
		 * states must not suffer spurious wakeups, excempt them.
		 */
		if (flags & (DEQUEUE_SPECIAL | DEQUEUE_THROTTLE))
			delay = false;

		WARN_ON_ONCE(delay && se->sched_delayed);

		if (sched_feat(DELAY_DEQUEUE) && delay &&
		    !entity_eligible(cfs_rq, se)) {
			update_load_avg(cfs_rq, se, 0);
			set_delayed(se);
			return false;
		}
	}
```

还有值得注意的点，在 FAIR 类 Pick 到的任务是 sched_delayed 时，会把它从队列移出，并重新 Pick ：
```c
static struct sched_entity *
pick_next_entity(struct rq *rq, struct cfs_rq *cfs_rq)
{
	struct sched_entity *se;

	se = pick_eevdf(cfs_rq);
	if (se->sched_delayed) {
		dequeue_entities(rq, se, DEQUEUE_SLEEP | DEQUEUE_DELAYED);
		/*
		 * Must not reference @se again, see __block_task().
		 */
		return NULL;
	}
	return se;
}

static struct task_struct *pick_task_fair(struct rq *rq, struct rq_flags *rf)
{
	struct sched_entity *se;
	struct cfs_rq *cfs_rq;
	struct task_struct *p;
	bool throttled;

again:
	cfs_rq = &rq->cfs;
	if (!cfs_rq->nr_queued)
		return NULL;

	throttled = false;

	do {
		...

		se = pick_next_entity(rq, cfs_rq);
		if (!se)
			goto again;
		cfs_rq = group_cfs_rq(se);
	} while (cfs_rq);

	p = task_of(se);
	...
	return p;
}
```
假设 CPU 在运行 FAIR 任务，就绪队列无其它可调度的任务，该任务陷入可中断睡眠，可使用 sched_delayed 机制，让它继续待在就绪队列。但 Pick 下一个任务时，发现队列内有且仅有一个 FAIR 任务，而且它是 sched_delayed ，则把它移出队列，最终该 CPU 进入 IDLE 循环。

综上所述，想通过 stopper 打开 CPUA 的 sched_balance_newidle() 窗口期，则确保该 CPU 的就绪队列除 stopper 之外无任何可调度的任务。stopper 是陷入可中断还是不可中断睡眠都可以，但个人倾向于不可中断睡眠（发送 `SIGSTOP/SIGCONT` 信号），因为确定性高。对于 rt_child 和 fair_child ，同样采用不可中断睡眠即可，理由一致。

---

那么现在该回答第二个问题，harness 能否全程负责 rt_child 和 fair_child 的唤醒？这可能很难，在 try_to_wake_up()
 的实现中，有一个是否由唤醒方 CPU 来唤醒 @p 任务的确定，看 ttwu_queue_wakelist() ：
```c
static bool ttwu_queue_wakelist(struct task_struct *p, int cpu, int wake_flags)
{
	if (sched_feat(TTWU_QUEUE) && ttwu_queue_cond(p, cpu)) {
		sched_clock_cpu(cpu); /* Sync clocks across CPUs */
		__ttwu_queue_wakelist(p, cpu, wake_flags);
		return true;
	}

	return false;
}
```
如果 ttwu_queue_cond() 返回 True ，则直接调用 __ttwu_queue_wakelist() ，发送 IPI 给被唤醒方 CPU ，让它把 @p 任务加入就绪队列，可以在中断返回前夕执行调度：
```c
/*
 * Queue a task on the target CPUs wake_list and wake the CPU via IPI if
 * necessary. The wakee CPU on receipt of the IPI will queue the task
 * via sched_ttwu_wakeup() for activation so the wakee incurs the cost
 * of the wakeup instead of the waker.
 */
static void __ttwu_queue_wakelist(struct task_struct *p, int cpu, int wake_flags)
{
	struct rq *rq = cpu_rq(cpu);

	p->sched_remote_wakeup = !!(wake_flags & WF_MIGRATED);

	WRITE_ONCE(rq->ttwu_pending, 1);
#ifdef CONFIG_SMP
	__smp_call_single_queue(cpu, &p->wake_entry.llist);
#endif
}
```
stopper 打开 CPUA 的 sched_balance_newidle() 窗口期，期间内 harness 唤醒 rt_child 和 fair_child ，走的是 __ttwu_queue_wakelist() 流程。但由于 CPUA 的本地中断关闭（对应 __schedule() 的 `local_irq_disable();` ），中断响应被推迟到 __schedule() 完成之后，即 rt_child 和 fair_child 的唤醒在窗口期之后了，已经破坏了我们要复现的路径。

那么怎么使 ttwu_queue_cond() 返回 True 的？结合复现的场景，主要原因是以下条件判断：
```c
static inline bool ttwu_queue_cond(struct task_struct *p, int cpu)
{
	...

	/*
	 * If the wakee cpu is idle, or the task is descheduling and the
	 * only running task on the CPU, then use the wakelist to offload
	 * the task activation to the idle (or soon-to-be-idle) CPU as
	 * the current CPU is likely busy. nr_running is checked to
	 * avoid unnecessary task stacking.
	 *
	 * Note that we can only get here with (wakee) p->on_rq=0,
	 * p->on_cpu can be whatever, we've done the dequeue, so
	 * the wakee has been accounted out of ->nr_running.
	 */
	if (!cpu_rq(cpu)->nr_running)
		return true;

	return false;
}
```
当 CPUA 的 stopper 陷入睡眠后，`rq->nr_running` 已为 0 。在窗口期内，当 harness 唤醒 rt_child 时，该条件判断成立，返回 True ，发送 IPI 中断给 CPUA 。随后唤醒 fair_child 时，因为 CPUA 已关闭本地中断，IPI 中断未响应，所以 `rq->nr_running` 仍然为 0 ，所以也发送 IPI 中断。

---

总得来说，该复现方法需要 ttwu_queue_wakelist() 一直返回 False 才能复现成功。
相关的补丁和测试程序在本仓库的：
* lab-race-window/lab-race-window.patch
* lab-race-window/race_newidle.c

这里不多赘述。

### 使用move_queued_task()来复现
可以发现，使用休眠唤醒的方法来复现还是过于勉强，但可以换个方式，使用 move_queued_task() 。在窗口期内，直接把 rt_child 和 fair_child 迁移到 CPUA ，再把 fair_child 从 CPUA 迁移出去。

基于以上的假设，我们先指定 6 个角色，分别是 harness 、 stopper、rt_child 、fair_child 、rt_spinner 和 fair_spinner 。其中：
1. harness ：运行在 CPUB ，与 stopper 同步，对 rt_child 和 fair_child 的迁移工作；
2. stopper ：仍属于 FAIR 类，一开始就运行在 CPUA ；
3. rt_spinner ：一直占用 CPUC ，调度策略为 FIFO20 ，总是比 rt_child 的优先级高 ；
4. fair_spinner ：一直占用 CPUD ，调度策略为 FIFO20 ，总是比 fair_child 的优先级高 ；
5. rt_child ：的调度策略为 SCHED_FIFO ，实时优先级为 10 ，起始在 CPUC 的就绪队列，仍未被调度；
6. fair_child ：的调度策略为 SCHED_NORMAL ，起始在 CPUD 的就绪队列，仍未被调度。

对应的，CPU 也分为 5 种：
1. CPU_A：运行 stopper ，与 harness 通过 pipe 同步，给自己发送 SIGSTOP（不可中断睡眠），进入窗口期。
2. CPU_B：运行 harness ，接收来自 stopper 的同步，开始迁移工作。
3. CPU_C：跑一个 prio 20 的 RT spinner 压住，队列有 rt_child（SCHED_FIFO prio 10）但不在跑。
4. CPU_D：同样用 RT spinner 压住（RT spinner 会把 fair T 一直挡在队列里），队列有 fair_child（fair）但不在跑。
5. CPU_E：fair_child 的最终落脚点。

窗口内 harness 按顺序做三个 sched_setaffinity：
1. rt_child → A：move_queued_task(C→A) → A 的 wakeup_preempt(R=rt) → next_class=fair→rt，resched；
2. fair_child → A：move_queued_task(D→A) → fair 入队，fair < rt，不动 next_class；
3. fair_child → E：move_queued_task(A→E) → 坏行在 A 上执行，next_class = donor->sched_class（stopper 是 fair）。

三次 move 都是 harness 系统调用里同步完成的 。rt_child/fair_child 是 queued 不是 running，所以走 move_queued_task() 而不是 migration_cpu_stop() 。

注意几个坑：
* rt_child/fair_child 必须 queued 不 running；高优先级 spinner 保证这一点，但要把 `sched_rt_runtime_us` 设成 -1 关掉 `RT throttling`，否则 spinner 会被限流，R/T 会跑起来。
* spin 的 CPU C/D 不要在 B 上，避免干扰 harness。
* 必须让 fair_child 在 CPUE 运行，不只是 queued ，不能长时间得不到执行，尤其是 RT 任务一直占用着 CPU ，导致触发 CPUE 的 fair_server ，强制把 RT 任务让出执行权给 fair_child 执行。

## 尝试复现
这个是能复现出来的，继续把内核树基线 checkout 到提交 704069649b5b（即坏树），在本仓库拿到补丁 lab-race-window/lab-race-window-move.patch ，并把补丁应用到内核（加大复现率），再继续在本仓库拿到测试程序 lab-race-window/race_newidle_move.c 进行实验。

### 内核改动讲解
先了解在内核对该实验的改动：
```patch
diff --git a/kernel/sched/fair.c b/kernel/sched/fair.c
--- a/kernel/sched/fair.c
+++ b/kernel/sched/fair.c
@@ -34,6 +34,7 @@
 #include <linux/topology.h>
 #include <linux/sched/clock.h>
 #include <linux/sched/cond_resched.h>
+#include <linux/delay.h>		/* LAB: mdelay() */
 #include <linux/sched/cputime.h>
 #include <linux/sched/isolation.h>
 #include <linux/sched/nohz.h>
@@ -12897,6 +12898,7 @@
 	 * re-start the picking loop.
 	 */
 	rq_unpin_lock(this_rq, rf);
+	goto here;
 
 	sd = rcu_dereference_sched_domain(this_rq->sd);
 	if (!sd)
@@ -12908,7 +12910,7 @@
 		update_next_balance(sd, &next_balance);
 		goto out;
 	}
-
+here:
 	/*
 	 * Include sched_balance_update_blocked_averages() in the cost
 	 * calculation because it can be quite costly -- this ensures we skip
@@ -12919,6 +12921,7 @@
 
 	this_rq->next_class = &fair_sched_class;
 	raw_spin_rq_unlock(this_rq);
+	mdelay(50);			/* LAB: widen the unlocked window */
 
 	for_each_domain(this_cpu, sd) {
 		u64 domain_cost;
```
其中，`goto here;` 到 `here:` 内的代码如下：
```c
static int sched_balance_newidle(struct rq *this_rq, struct rq_flags *rf)
{
	...
	sd = rcu_dereference_sched_domain(this_rq->sd);
	if (!sd)
		goto out;

	if (!get_rd_overloaded(this_rq->rd) ||
	    this_rq->avg_idle < sd->max_newidle_lb_cost) {

		update_next_balance(sd, &next_balance);
		goto out;
	}
	...
}
```
为什么要跳过这段代码？
跳过这段代码能加大复现的成功率。
get_rd_overloaded() 的功能是检测 @rd（由若干个 CPU 组成的调度域）的字段 `overloaded` 。如果返回 True ，表示就绪队列有超过 2 个任务（ `rq->nr_running > 1` ）。
`this_rq->avg_idle` 是记录 IDLE 循环的平均耗时。它依赖于 `idle_stamp` ，记录 IDLE 循环起始时间戳，当 IDLE 循环结束时，当前时间戳减去此时间戳，得出当前 IDLE 的耗时。然后使用 EWMA 公式，重新计算 IDLE 循环的平均耗时，并写入到 `rq->avg_idle` 。
而 `sd->max_newidle_lb_cost` 记录的是 balance/pull 操作的最大耗时。每次进行 balance/pull 操作，都会记录其耗时，并与 `sd->max_newidle_lb_cost` 对比，把最大的耗时更新到 `sd->max_newidle_lb_cost` 。

而 `mdelay(50);` 是在释放和再次获取同一个 rq_lock 之间的窗口期，把这个窗口期放大，同样也是加大复现的成功率。

### 测试程序讲解
lab-race-window/race_newidle_move.c 内有详细说明，这里就不赘述了。

## 解析捕获数据
执行以下命令，并使用 trace.sh 捕获追踪：
```bash
./race_newidle_move -a 6 -b 5 -c 7 -d 8 -e 4 -n 50 -t 200
```
输出信息如下：
```bash
race_newidle_move: A=6 B=5 C=7 D=8 E=4 iters=50 timeout=200ms rt_prio=10 spinner_prio=20
kernel needs the move-based lab patch (bug line + goto here + mdelay); no ttwu patch
sched_rt_runtime_us=-1 sched_rt_period_us=1000000
iter=  0(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  1(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  2(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  3(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  4(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  5(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  6(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  7(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
iter=  8(S) seq0=0 lat_us=      -1 hit=1 (R not scheduled)
...
iter= 47(S) seq0=7 lat_us=      -1 hit=1 (R not scheduled)
iter= 48(S) seq0=7 lat_us=      -1 hit=1 (R not scheduled)
iter= 49(S) seq0=7 lat_us=      -1 hit=1 (R not scheduled)
summary: iters=50 hits=43 delayed=7 early=0 skipped=0
        A=6 B=5 C=7 D=8 E=4
        R=188 T=189 S=190 spC=186 spD=187
  hits    : R did not run within the timeout (bug reproduced)
  delayed : R ran after the window (window opened, no bug)
  early   : R ran immediately (window likely did not open)
```
stopper（PID:190）调度时，已开启窗口期：
```bash
 race_newidle_mo-190     [006] d..3.   173.907115: pntf: (pick_next_task_fair+0x4/0x780) cpu=6 next_class=fair_sched_class+0x0/0xf0 ttwu_pending=0 rd_overloaded=1 avg_idle=89729017 sd_max_newidle_lb_cost=49418482 prev="race_newidle_mo" pid=190
```
随后 harness 把 rt_child（PID:188）和 fair_child（PID:189）迁移到 CPUA（对应 CPU6 ），注意 CPUA 的 `rq->next_class` 已更新为 RT ：
```bash
 race_newidle_mo-185     [005] d..2.   173.908115: sched_migrate_task: comm=race_newidle_mo pid=188 prio=89 orig_cpu=7 dest_cpu=6
 race_newidle_mo-185     [005] d..3.   173.908115: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=6 next_before=fair_sched_class+0x0/0xf0 proc_class=rt_sched_class+0x0/0xf0 pid=188 comm="race_newidle_mo" flags=0
 race_newidle_mo-185     [005] d..2.   173.908116: rec: (__resched_curr+0x0/0x1c0) rq_cpu=6 tif=4 next=fair_sched_class+0x0/0xf0 pid=190 pcomm="race_newidle_mo"
 race_newidle_mo-185     [005] d..2.   173.908117: ipi_send_cpu: cpu=6 callsite=wakeup_preempt+0x58/0xa0 callback=0x0
 race_newidle_mo-185     [005] d..3.   173.908118: wup_ret: (move_queued_task+0x1a3/0x250 <- wakeup_preempt) rq_cpu=6 next_after=rt_sched_class+0x0/0xf0 proc_class_after=rt_sched_class+0x0/0xf0 pid=188 pcomm="race_newidle_mo"
 race_newidle_mo-185     [005] d..2.   173.908120: sched_migrate_task: comm=race_newidle_mo pid=189 prio=120 orig_cpu=8 dest_cpu=6
 race_newidle_mo-185     [005] d..3.   173.908121: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=6 next_before=rt_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=189 comm="race_newidle_mo" flags=0
 race_newidle_mo-185     [005] d..3.   173.908121: wup_ret: (move_queued_task+0x1a3/0x250 <- wakeup_preempt) rq_cpu=6 next_after=rt_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=189 pcomm="race_newidle_mo"
```
然后 harness 又把 fair_child（PID:189）迁移到 CPUE（对应 CPU4 ）。这里没在捕获到，CPUA 的 `rq->next_class` 已经是 FAIR ：
```bash
 race_newidle_mo-185     [005] d..2.   173.908123: sched_migrate_task: comm=race_newidle_mo pid=189 prio=120 orig_cpu=6 dest_cpu=4
 race_newidle_mo-185     [005] d..3.   173.908124: wup: (wakeup_preempt+0x4/0xa0) rq_cpu=4 next_before=fair_sched_class+0x0/0xf0 proc_class=fair_sched_class+0x0/0xf0 pid=189 comm="race_newidle_mo" flags=0
 race_newidle_mo-185     [005] d..2.   173.908124: rec: (__resched_curr+0x0/0x1c0) rq_cpu=4 tif=5 next=fair_sched_class+0x0/0xf0 pid=104 pcomm="kworker/u64:2"
 race_newidle_mo-185     [005] d..3.   173.908125: wup_ret: (move_queued_task+0x1a3/0x250 <- wakeup_preempt) rq_cpu=4 next_after=fair_sched_class+0x0/0xf0 proc_class_after=fair_sched_class+0x0/0xf0 pid=189 pcomm="race_newidle_mo"
```
stopper 的窗口期已过，`rq->next_class` 已经是 FAIR ，且 pick_next_task_fair() 的返回值为 NULL ，意思是就绪队列无任何可调度的任务，切换到 IDLE 任务：
```bash
 race_newidle_mo-190     [006] dn.3.   173.957118: pntf_ret: (__schedule+0x2d4/0xee0 <- pick_next_task_fair) retval=0x0 next_class=fair_sched_class+0x0/0xf0
 race_newidle_mo-190     [006] d..2.   173.957119: sched_switch: prev_comm=race_newidle_mo prev_pid=190 prev_prio=120 prev_state=T ==> next_comm=swapper/6 next_pid=0 next_prio=120
```
但注意的是 CPUA 的就绪队列上实际上是有一个 RT 任务。

## 小结
在 move_queued_task() 降等级不可取，降等级操作需在调度上下文进行。
