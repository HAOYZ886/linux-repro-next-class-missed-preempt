#!/bin/bash
# ./trace.sh <trace-output-file> "<test-binary>"
# example: ./trace.sh /mnt/host/puzzle-002/trace_bad "/mnt/host/puzzle-002/repro"

TR=/sys/kernel/tracing 

echo 16384 > $TR/buffer_size_kb
echo 0 > $TR/tracing_on && echo > $TR/trace

echo 'f:wup wakeup_preempt rq_cpu=rq->cpu next_before=rq->next_class:symbol proc_class=p->sched_class:symbol pid=p->pid:u32 comm=p->comm:string flags=flags' > $TR/dynamic_events
echo 'f:wup_ret wakeup_preempt%return rq_cpu=rq->cpu next_after=rq->next_class:symbol proc_class_after=p->sched_class:symbol pid=p->pid:u32 pcomm=p->comm:string' >> $TR/dynamic_events

echo 'f:rec __resched_curr rq_cpu=rq->cpu tif=tif next=rq->next_class:symbol pid=rq->curr->pid:u32 pcomm=rq->curr->comm:string' >> $TR/dynamic_events
# echo 'f:rec_ret __resched_curr%return flags=rq->curr->thread_info.flags:u32 tpid=rq->curr->pid:u32 pcomm=rq->curr->comm:string' >> $TR/dynamic_events

echo 'f:pntf pick_next_task_fair cpu=rq->cpu next_class=rq->next_class:symbol ttwu_pending=rq->ttwu_pending rd_overloaded=rq->rd->overloaded avg_idle=rq->avg_idle sd_max_newidle_lb_cost=rq->sd->max_newidle_lb_cost prev=prev->comm:string pid=prev->pid:u32' >> $TR/dynamic_events
echo 'f:pntf_ret pick_next_task_fair%return retval=$retval next_class=rq->next_class:symbol' >> $TR/dynamic_events

echo 'f:sched_idle schedule_idle' >> $TR/dynamic_events

echo 1 > $TR/events/sched/sched_process_exec/enable
echo 1 > $TR/events/sched/sched_process_fork/enable
echo 1 > $TR/events/sched/sched_process_exit/enable
echo 1 > $TR/events/sched/sched_switch/enable
echo 1 > $TR/events/sched/sched_wakeup_new/enable
echo 1 > $TR/events/sched/sched_wakeup/enable
echo 1 > $TR/events/sched/sched_waking/enable
echo 1 > $TR/events/sched/sched_migrate_task/enable
echo 1 > $TR/events/sched/sched_wake_idle_without_ipi/enable
echo 1 > $TR/events/signal/signal_generate/enable
echo 1 > $TR/events/ipi/enable
echo 1 > $TR/events/irq_vectors/reschedule_entry/enable

echo 1 > $TR/events/fprobes/wup/enable
echo 1 > $TR/events/fprobes/wup_ret/enable
echo 1 > $TR/events/fprobes/rec/enable
echo 1 > $TR/events/fprobes/pntf/enable
echo 1 > $TR/events/fprobes/pntf_ret/enable
echo 1 > $TR/events/fprobes/sched_idle/enable

# echo 'stacktrace' > $TR/events/sched/sched_switch/trigger

echo 1 > $TR/tracing_on && $2 && echo 0 > $TR/tracing_on
cat $TR/trace > $1

echo 0 > $TR/events/enable
