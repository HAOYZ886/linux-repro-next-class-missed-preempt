# PARKING — 002-next-class-missed-preempt

> 用途：002 结案时，把“值得做、但现在不做”的问题从当前案卷里摘出来，各记一行。
> 规则：一行一个**可独立立案**的问题；不在这里展开分析；重新捡起时提升为新的 puzzle，不重开 002。
> 日期：2026-11-24 ｜ 002 状态：学习闭环已成立；rubric 结案待补 post-fix log

---

## 0. 002 结案线（先看这张）

| 项 | 状态 | 证据 / 缺口 |
|---|---|---|
| 复现（好/坏树） | ✅ | 好树 0/512、坏树 101/512；`repro/*.log` |
| 根因（path1） | ✅ | `move_queued_task()` 后 `next_class` 残留 fair；`wakeup_preempt_fair()` 因 `WF_FORK` 早退；`note.md` §“在坏树追踪问题” |
| 修复（path1） | ✅ | `__schedule(SM_IDLE)` 归位 idle；与 upstream `5324953c06` 同向 |
| 第二条路径（path2） | ✅ 发现/复现 | `sched_balance_newidle()` 无条件抬高 idle→fair；SCX+timer 复现；`note.md` §“还有问题待解决” |
| **post-fix log** | ❌ 缺 | 坏树 + patch 重编后 `repro` 的 `summary: timeouts=0` |
| 1 页 case card | ❌ 缺 | 公开写作 1–2 页；`note.md` 是素材，不是成品 |
| 小修 | ⚠️ | `note.md` 的 SCX patch 片段 `this_rq`→`rq`；`DILE`→`IDLE`；summary 与 inline 写法的口径 |

> 结论：002 的“理解 / 根因”已闭环；“rubric 结案”只差 post-fix log。补完即可把 `SOLUTION/meta.yaml` 的 `状态` 改为 `已解(日期)`。

---

## 1. PARKING

| ID | 状态 | 问题 | 来源 / 证据 | 为什么值得 | 下一步 | 退出条件 |
|---|---|---|---|---|---|---|
| **P1** | OPEN | path2：`sched_balance_newidle()` 无条件把 `next_class` 从 idle 抬到 fair | `note.md` §“还有问题待解决”+“使用 scx_qmap 和 timer 复现”；upstream `5324953c06` 第一条 | 与 path1 是两个独立触发面；只修 path1 会漏 | 立 **003**：不用 SCX 能否稳定复现？先写预测，再对比 `rq_modified_begin()` | 独立 repro + 修复 + 好/坏对照 |
| **P2** | OPEN | `move_queued_task()` 里降 `next_class` 会藏住仍在队列的 RT 任务 | `note.md` §“扩展：在 move_queued_task() 降等级会怎样”；`lab-race-window-move.patch`；43/50 hits | 证明“修复位置不能随便选”，是 path1 修复的边界证据 | 立 **004**：把“RT 不被 pick”做成可判定 repro；或写成 negative-result 笔记 | 有可复现的“RT 不被 pick”证据 + 结论 |
| **P3** | OPEN | `fa02b2868420`（inter-class wakeup_preempt 后续修复）补的是哪个边角 | `SOLUTION/rubric.md` Nice to have；upstream 线程 | 可能改变 path2 的修法/边界 | 读 commit + 线程；判断是否影响 002/003 的结论 | 一句话结论 + 是否并入 003 |
| **P4** | DONE | SCX 下 `repro` 0 timeout 是负对照，不是修复 | `note.md` §“附加 sched_ext 类验证问题” | 加强 path1 因果链 | 已进 002 证据；不另立案 | — |

---

## 2. 不要放进来

- **1642 行 `note.md` 的润色** → 写作账，不是 parking。
- **path1 的 post-fix log / 1 页卡** → 002 结案账，不是 parking。
- **纯代码小修**（`this_rq`、`DILE`、summary 口径）→ cleanup 清单，不是研究问题。

---

## 3. 捡起一条时怎么用

1. 复制 `puzzles/TEMPLATE.md` → `puzzles/<id>-<slug>/`；
2. 把 Pn 的“问题”写成 `puzzle.md` 的题面；“来源 / 证据”进 `meta.yaml`；
3. 本文件把该行状态改成 `PROMOTED`，并填新 puzzle 的 id；
4. 不在 002 的 `note.md` 里继续展开。

> 一句话：**parking 不是待办清单，是“未来案件的立案材料”。** 每条都必须能独立成题；不能独立成题的，放回 002 的“教训/附录”。
