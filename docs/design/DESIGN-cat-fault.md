# The GuC MEMORY_CAT_ERROR: analysis and the rb8c changes (2026-11-12)

> Design note with its date: it records the analysis and the state of that day, not the current status. Current
> state: `docs/ROADMAP.md` ("Submission cost and latency", "GPU resets").
>
> "What rb8c changes", "rb8d", "rb8e" and "rb8f" shipped in 0.1.5 without fixing the fault. **Status: fixed in
> 0.1.8.** There were two causes. The LITE TLB invalidations of section "tlblite" removed the HEAVY-invalidation cause
> (16 Nov: 17 of 17 runs clean). The type-1 CAT errors the release candidate still met on 17 Nov (Geekbench 7 OpenCL
> with Safari open, about 4 events in 45 runs, the last PPGTT invalidation 3-82 ms before, not ~27 us) had another:
> GPU compute work preempted below command level for a client that draws all the time. 0.1.8 preempts compute only at
> command boundaries (`debug.intelxe.gpgpu_preempt`, default 3): 0 faults in 12 boots with the reproducer. Section
> "catnight: command-level preemption" at the end.

## The faults

- 9-10 Nov: three `MEMORY_CAT_ERROR`s in six cold Geekbench OpenCL runs with the GuC low-latency hint on, none in four
  without it; two of them came without a page-fault descriptor. 12 Nov night: none in four runs with the hint (direct
  submission off).
- 12 Nov 12:2x: one in six Geekbench 7 OpenCL runs with the plugin importing unaligned host pointers through the pages
  around them (`NVMTL_IMPORT_UNALIGNED=1`: more userptr binds and unbinds), none in ~30 runs without it that day.
  Direct submission was on. The G2H log:

```
G2H MEMORY_CAT_ERROR for guc_id 39 (0x0): queue to be banned
  guc_id 39 reset by the GuC: geekbench_avx2 (pid 5698), class 0, seqno 16113 done 16112
  dump (GuC reset): fault 0x00000000 va 0x210000000
  rcs0 h d20015c t 198 acthd 3fa06364 lrca 20bc001 (geekbench_avx2 39) el 1380:3098 mi 1000 esr 0 eir 0 ipehr 5000001 idone ffdeffff
  q 39 geekbench_avx2 class 0: done 16112 started 16113 submitted 16113 guc 0x0 tdr 0
  moves: in 0 out 0 sys 0 purge 0 fail 0 busy 0 evict 0; last - never
  tlb: issued 128034 done 128034/128034, last 4 ms ago; deferred frees 0
  vm asid 201 scratch: ptGen 10776, queue flushed at 10776; binds 93
  vm unbind 21 ms ago (n 5351, tlb 128031 done), remap never, bind 12 ms ago
job timeout: queue guc_id 17 (class 0) seqno 3543 never started in 10020 ms: GT reset
```

### What the dump says

- **Where the engine was.** A render job without user fence or job timing is 34 dwords in the ring (`jobPre`: preparser
  off, the invalidating `PIPE_CONTROL`, preparser on, the `CTX_TIMESTAMP` store, the start seqno, `MI_BATCH_BUFFER_START`
  = 19 dwords; `jobPost` 14, one `MI_NOOP`). With the tail at 0x198 the job starts at 0x110, and 0x110 + 19 x 4 = 0x15c
  is the head: the dword after the `MI_BATCH_BUFFER_START`. The command streamer was inside the batch (ACTHD 0x3fa06364
  is a PPGTT address, not the LRC's ring at GGTT 0x20bc000), the start seqno 16113 had been written ("started 16113"),
  the end-of-job flush, user fence and seqno had not. An armed direct-submission slot (24 dwords: semaphore wait, then a
  first-level jump to a stub) does not fit these numbers: the job went through the normal ring path.
- **IPEHR 0x05000001**: bits 31:29 = 0 (MI), opcode bits 28:23 = 0x0A, `MI_BATCH_BUFFER_END` (xe_mi_commands.h
  `__MI_INSTR(0xA)`), which has no length field. The last instruction parsed was a batch end while ACTHD stayed in a
  PPGTT batch: the end of a second-level (or chained-from) batch, back in the batch that called it.
- **No translation fault.** The fault register (0xcec4) reads 0 and no page-fault descriptor came, and the VM has a
  scratch page, so an access to an unmapped address reads the NULL page instead of faulting. What is left is a walk
  or a memory access that went wrong below the translation: a page-table entry that is not one (a page reused while a
  walk or a cached path still reached it, a table read before its contents landed), a leaf pointing outside VRAM, or a
  corrupted context image (PDP0). The type dword (0x0) is HW-defined (Linux does not decode it, bspec 72187); rb8c logs
  whether the GuC sent it at all (the old line printed 0 for a missing one).
- **Timing.** The VM's last unbind was 21 ms before, its last bind 12 ms before, 5351 unbinds in that process; every
  invalidation issued had completed; no BO move of any kind had happened since boot. So the fault is not a move, and
  not an invalidation still in flight: it is something that survives a *completed* invalidation.
- The queue that "never started" afterwards (guc_id 17) found the render engine still holding the dead context
  (RING_CURRENT_LRCA unchanged, ACTHD 0): a consequence (the GuC did not recover the engine), not the cause.

## Where IntelXe's ordering differed from Linux xe

Linux sources read: v6.18 `drivers/gpu/drm/xe/` `xe_pt.c`, `xe_vm.c`, `xe_bo.c`, `xe_exec.c`, `xe_migrate.c`,
`xe_guc_tlb_inval.c`, `xe_tlb_inval*.c`, `xe_guc_submit.c`, `xe_ring_ops.c`, `xe_lrc.c`, `xe_ggtt.c`, `xe_device.c`;
`drivers/gpu/drm/ttm/ttm_bo.c`.

| # | IntelXe before rb8c | Linux xe | rb8c |
|---|---|---|---|
| D1 | A deferred free (page-table page, an unbound BO's VRAM or pages, userptr pages) waited for the unbind's TLB invalidation only | Page-table BOs are created on the VM's dma-resv (`xe_pt_create` -> `xe_bo_create_pin_map(..., vm, ...)`) and dropped with `xe_bo_put_deferred`; `ttm_bo_release` keeps any BO whose resv is not idle for `DMA_RESV_USAGE_BOOKKEEP` (delayed delete). Every exec adds its job fence to the VM resv and each external BO's (`xe_exec.c`: `drm_gpuvm_resv_add_fence(..., BOOKKEEP)`), the bind adds its update and TLB-invalidation fences (`xe_pt_update_ops_run`). Freed memory therefore waits for every job the VM had in flight **and** the invalidation | fixed: the VM's queues are listed (`XeVm::queues`); `deferSeal` snapshots the last seqno each had handed out; `deferReap` frees only once those jobs and the invalidation are done |
| D2 | Splitting a live 2 MB / 1 GB leaf (partial unbind, or a bind inside a huge mapping) wrote the parent entry without widening the invalidation: only the 4 KB pages changed underneath were invalidated | `xe_pt_update_ops_rfence_interval` aligns the update's range to the span of the highest-level entry it wrote; `send_tlb_inval_ppgtt`: "Minimum invalidation size for a 2MB page that the hardware expects is 16MB" | fixed: `ptSplit` touches the whole leaf span (a split 2 MB leaf gives a >= 16 MB invalidation) |
| D3 | `ptNodeNew` filled a new table through write-combined BAR2 and the caller wrote the parent entry right after, no fence between (WC stores to different lines may become visible in any order) | the new table is written when staged (`xe_pt_stage_bind`) and linked in the later commit, with locked operations in between | fixed: `sfence` at the end of `ptNodeNew` |
| D4 | binds, purges and remaps ended their PTE writes with `sfence` | `xe_migrate_update_pgtables_cpu` ends with `xe_device_wmb` (`wmb()` and, on dGFX, a posted register write) | fixed: `deviceWmb` |
| D5 | the migrate VM's copy windows (`vramCopyToSys`, `svCopyBo`, `xeVramRead`) were sealed with `gTlbSeq`, the last invalidation already issued, often complete before the unmap | every unbind's frees wait for an invalidation issued after it | fixed: `migWindowSeal` issues a ranged invalidation of the window (`pmCopyAll`, suspend/resume, left as it was) |
| D6 | a table detached with no memory for the deferred list was freed at once, before its invalidation | never | fixed: leaked and counted |
| D7 | an unbind's out-fence is the bind's clear fence: it signals before the invalidation completes | "tlb invalidation must be done before signaling unbind/rebind" (`xe_pt_update_ops_run`: the out-fence is the invalidation fence) | not changed: here the memory itself waits (D1) and every queue invalidates in its ring before its next batch, so this is user-visible ordering only |
| D8 | the ring invalidates the TLB before the first batch of each queue after a page-table change | for a scratch VM, before every batch (`vm->batch_invalidate_tlb`) | not changed (equivalent for stale scratch entries of one engine); `debug.intelxe.tlb_every_batch=1` gives Linux's rule for an A/B |
| D9 | binds are always CPU page-table writes, in the ioctl, after waiting for the in-fences | CPU only when the bind queue is idle and has no in-fences, else a migrate job ordered by fences (`xe_pt_vm_dependencies`, `xe_migrate_update_pgtables`) | not changed: same order of effects once the waits are done (rb8f: queued and applied when the in-fences signal, behind `debug.intelxe.bind_async`) |
| D10 | the GGTT TLB invalidation (an LRC slot reused by a new queue) is a fire-and-forget MMIO write | with the CT up, a GuC `TLB_INVAL_GUC` action whose fence is waited for (`send_tlb_inval_ggtt`) | not changed: it would hit a new queue's first job, the faulting queue was at seqno 16113 |
| D11 | userptr pages stay wired while bound (no MMU notifier) and are unwired at the deferred free | pages released in `xe_vma_destroy_late` after the unbind fence | now after the VM's jobs as well (D1) |
| D12 | `debug.intelxe.unbind_async=0` (debug) waits for the invalidation in the ioctl, not for jobs | - | not changed (debug switch) |

## Hypotheses, ranked

**H1. Memory released by an unbind reused while a job of the VM still runs (D1), made fatal by anything a completed
invalidation does not cover.** A table page or a BO's VRAM goes back to the allocator the moment the GuC reports the
invalidation done. Page-table pages are 4 KB pieces of 64 KB blocks of the BAR window; an empty block returns to the
window's buddy allocator and comes back as another table, an LRC or a CPU-visible BO. If a batch that was running
across the unbind still has anything that names the old page (a page walk in progress, a page-walk cache entry the
ranged invalidation missed (H2), dirty lines it writes back to the old physical address), the reused page is read as a
table or overwritten with data: a garbage entry, a walk to nowhere, a CAT error with no translation fault. Linux never
gets there, because the memory waits for the VM's jobs as well. Evidence: the fault is in the VM that churns (5351
unbinds, one 21 ms before), with every invalidation complete; it appeared when the plugin added binds and unbinds; a
Geekbench batch runs for milliseconds. Predicts: faults scale with bind/unbind churn while jobs run, in the churning
VM, at random points of a batch; with rb8c they stop, and "held by jobs" in `debug.intelxe.stats` grows (each count is
a free that would have happened under a running job before). Dump: `walk bb/acthd` or `tables` showing entries whose
VRAM copy differs from the shadow, a PDE not naming its table, or a leaf "OUT OF RANGE"; `pt: detached ... last dpa`
near the bad table's address.

**H2. A split 2 MB / 1 GB leaf invalidated with a sub-range (D2).** A TLB that cached the 2 MB entry keeps it through
a 4 KB-64 KB invalidation (the hardware wants >= 16 MB for 2 MB pages), so the pages unbound from inside it stay
reachable; once they are freed (H1) and reused the stale entry translates into someone else's memory. VRAM BOs of 2 MB
and more get 2 MB leaves (`debug.intelxe.hugepages=1`); a partial unbind or a bind into a huge mapping splits one.
Predicts: faults only with huge pages on; `pt: splits` moving before the fault (the dump gives the last split's VA,
level and age). Test: `debug.intelxe.hugepages=0` runs, `bindstress ... nohuge` against `huge`.

**H3. A new table read before its contents landed (D3, D4).** A bind writes the new table through write-combining
BAR2 and the entry that links it right after; a walk by a running batch through the new parent entry (a neighbouring
VA in the same 2 MB / 1 GB span, or a prefetch) could read the reused page's old contents. The window is short (the
last bind was 12 ms before the fault), so this ranks below H1/H2. Predicts: a fault shortly after a bind next to an
address the batch uses; by the time of the dump the writes have landed, so `tables` shows no difference. Fixed by
the fence either way.

**H4. Direct submission.** An armed context stays on the engine, polling a mailbox, across binds, unbinds and
invalidations. The ring arithmetic puts the faulting job on the normal path, and the 12 Nov night (direct off, hint on)
had no fault, so this ranks low; the 9-10 Nov correlation with the low-latency hint may be the hint's frequency effect
(SLPC treats the context as compute: higher clocks, more overlap between jobs and binds) rather than submission.
Predicts: faults only with `debug.intelxe.direct=1`; the job's ring layout in the dump (head inside an armed slot) and
the armed guc_id in `debug.intelxe.stats` equal to the faulting one.
Test: bindstress with `direct` 0 and 1, queues `rl`/`cl` alone (they arm) against all four.

**H5. Migrate-window tables freed under the copy engine's page-walk caches (D5).** No move happened before the
12 Nov fault; surface copies (`svCopyBo`) could have. Low. Fixed.

**H6. Context image or GGTT.** A corrupted LRC (PDP0, ASID) or a stale GGTT translation of a reused LRC slot (D10).
The faulting context had run 16113 jobs, which a slot-reuse race would not explain. Dump: `ctx pdp0 ... DIFFERENT`.

**H7. A GPU write into a read-only userptr range.** A range the task cannot write is bound read-only; importing an
unaligned pointer through its surrounding pages can take in a read-only neighbour and make the whole import
read-only, and a kernel writing its buffer then faults. Deterministic per allocation layout, which fits 1 in 6 runs.
Predicts: `userptr read-only` (stats, `pt:` dump line, rb8c) non-zero before the fault.

**H8. Stale scratch/NULL entries (D8).** Wrong data (zeros), not a CAT error; `tlb_every_batch=1` rules it out.

## What rb8c changes (commits on branch `catfault`)

1. `deferSeal(owner, seq, vm)` snapshots the last job of every queue on the VM (`DeferJobs`, shared by the entries of
   one seal); `deferReap` frees an entry once `xeDeferReady(sealed, invalidation done, jobs done)`. The VM_BIND path,
   purges and remaps pass their VM. Without memory for the snapshot the bind waits for the VM's jobs (5 s at most).
2. `ptSplit`: a live huge leaf that is split invalidates its whole span.
3. `ptNodeNew` fences the new table before it is linked; binds, purges and remaps end with `deviceWmb`.
4. `migWindowSeal`: the migrate VM's windows are invalidated after their unmap and their tables wait for that.
5. A detached table with no room on the deferred list is leaked, not freed early.
6. The range normalization (`send_tlb_inval_ppgtt`), the bind interval and the free rule live in `xe_tlbinval.h`;
   `tests/tlbinval_test.cpp` checks them against Linux's code (200000 random ranges) and the split case.
7. Diagnostics: `debug.intelxe.stats` gains "held by jobs", splits, detached, leaked, userptr read-only; the CAT dump
   gains the `pt:` line, the VM's job-held unbinds, the context's PDP0/ASID from its LRC, the page-table walks of
   `RING_BBADDR` and the 64-bit ACTHD with VRAM-against-shadow checks, and a check of every table of the VM (at most
   256 pages, once per 10 s).

The cost: unbound memory is reused only after the VM's running jobs end (as on Linux). A GEM_CREATE that finds the
window full while such frees wait falls back to purging, eviction and system memory as before.

## Telling the hypotheses apart from the next dump

| dump line | H1 | H2 | H3 | H4 | H6 | H7 |
|---|---|---|---|---|---|---|
| `walk`/`tables` VRAM differs from shadow, PDE not its table, leaf OUT OF RANGE | yes | maybe | rarely | - | - | - |
| `pt: splits` recent | - | yes | - | - | - | - |
| `ctx pdp0 ... DIFFERENT` | - | - | - | - | yes | - |
| `userptr read-only` > 0 | - | - | - | - | - | yes |
| head inside an armed slot, armed guc_id (stats) = faulting one | - | - | - | yes | - | - |
| "held by jobs" growing while the workload runs | rb8c at work | | | | | |

A CAT fault that still comes with rb8c, clean `walk`/`tables`, no split, PDP0 the same and no read-only userptr points
away from page tables: next suspects are the batch's own addresses (a user bug, or the translator) and the GuC's
handling of the engine after the reset (the queue that never started).

## rb8d: the items left open by rb8c (branch `kern2`, 12 Nov, untested on hardware)

Linux read for these: v6.18 `xe_pt.c`, `xe_vm.c`, `xe_sync.c`, `xe_ggtt.c`, `xe_tlb_inval.c`, `xe_guc_tlb_inval.c`,
`xe_lrc.c`, `xe_guc_submit.c`; v7.1 `xe_guc_submit.c`, `xe_sched_job.c`, `xe_vm.c`, `xe_pt.c`, `xe_gt.c`,
`xe_hw_engine.c`. Counters: `debug.intelxe.stats` lines "bind out-fences (rb8d)" and "recovery (rb8d)", the system
sleep line. Test: `user/tests/kernel/unbindfence.c` (items 1, 2, optionally 4); host tests `tests/tlbinval_test.cpp`
(sections 5-7) and `tests/recovery_test.cpp`.

| # | rb8c state | Linux | rb8d |
|---|---|---|---|
| D7 / 1 | an unbind's out-fence = the bind's clear: signaled before the invalidation | `xe_pt_update_ops_run`: the out-fence is the invalidation job's fence ("tlb invalidation must be done before signaling unbind/rebind"); a bind queue's fences signal in order; no-op calls signal the queue's last fence (`xe_sync_in_fence_get`) | fixed: `XeFence` gets a TLB timeline (`kXeTlbSlot`, answered from the G2H done counters, nothing waits in the ioctl); out-fence = `XeBindFence` {clears, invalidation}, the VM's previous out-fence folded in; no-op calls signal it; the bind user fence waits for both (bounded, then the late list); `SYNCOBJ_TRANSFER` of a timeline point carries every fence at or below it (was the first only); a timeline point of several fences counts as reached only once all have (`xeTimelineValue`; was: once the first had, so `TIMELINE_WAIT` returned early); an invalidation unanswered 1 s after issue counts as done, logged (`xe_tlb_inval_fence_timeout`). EXEC on a bind queue (an IntelXe extension; Linux `EINVAL`) still signals once its in-fences have |
| D10 / 2 | GGTT invalidation: MMIO write on one GT, never waited for | `xe_ggtt_invalidate` -> both GTs -> `xe_tlb_inval_ggtt`: GuC `TLB_INVALIDATION` {`XE_GUC_TLB_INVAL_GUC`}, fence waited for; MMIO (not waited for) only without the CT. LRC and CT BOs are `XE_BO_FLAG_GGTT_INVALIDATE`: insert and removal wait | fixed: `xeGgttInvalidate` (GuC action to every GuC that is up, MMIO while the CT is not), `xeGgttInvalWait` (1 s, counted); queue creation waits before the GuC hears of the queue, `ggttClear` before the DMA unmap and before the slot (its window) is freed, outside `gResLock` |
| D5' / 3 | `pmCopyAll` (suspend/resume) sealed its window with `gTlbSeq` and freed the backups right after on resume | an unbind's tables and pages wait for an invalidation issued after it and for the VM's jobs | fixed: `migWindowSeal(ctx, gMigVm)` (ranged invalidation after the unmap, tables wait for it and the migrate queue's jobs), waited for (bounded) before `pmCopyAll` returns; map side ends with `deviceWmb` |
| 4 | after a GuC context reset the next queue's job never started and waited the 10 s job limit for its GT reset | v7.1: CAT / CONTEXT_RESET run the queue's TDR at once (ban, immediate schedule disable, GT reset if unconfirmed in 5 s: as `queueKickOff`); other queues' TDR fires at `job_timeout_ms` = 5 s and resets the GT for a job that never started (`timeout_needs_gt_reset`, twice per job) | a never-started job is judged at 5 s (`xeNotStartedLimitMs`); IntelXe's own shortcut: within 30 s of a GuC context reset in a reset domain (render + compute are one, `xe_gt_any_hw_engine_by_reset_domain`), a job of that domain not started 2 s after both the reset and its submission resets the GT (same twice-per-job rule, then taken off); cleared by every GT reset (`xe_recovery.h`) |
| D8 / 5 | the ring invalidates before a queue's first batch after any page-table change (`ptGen`), every batch for multi-engine queues; `tlb_every_batch=1` every batch on scratch VMs | non-LR scratch VM: every batch (`batch_invalidate_tlb`, `xe_sched_job_arm`); otherwise only after a rebind (`tlb_flush_seqno`) | default kept (0). Linux needs every batch because a bind over a scratch entry does not bump `tlb_flush_seqno`; here every page-table change bumps `ptGen`, so each queue's next batch after a bind invalidates, on the engine it runs on (multi-engine queues: every batch). The one difference: a job emitted to the ring before a bind and started after it does not see that bind without its own invalidation, which only matters to a job not ordered after the bind's out-fence. A/B so far: 31 Oct (rb7k), `tlb_every_batch=1` did not change the Apple-GL flicker (stale TLB ruled out there); no CAT-fault run has used 1 yet; the night plan runs bindstress with 0 and 1 |

## rb8e: the items rb8d left open (branch `kern3`, 12 Nov, untested on hardware)

Linux read for these: v6.18 `xe_migrate.c`, `xe_ring_ops.c`, `xe_sync.c`, `xe_vm.c`, `xe_exec_queue.c`, `xe_exec.c`,
`xe_tlb_inval.c`, `xe_guc_tlb_inval.c`, `xe_guc_ct.c`, `xe_hw_engine.c`, `xe_guc_submit.c`, `Kconfig.profile`. Counters:
`debug.intelxe.stats` lines "bind user fences (rb8e)", "bind queues (rb8e)", "migrate windows (rb8e)" (with the TLB
fence timeout) and "direct submission ... with a user fence"; the stats buffer grew to 8 KB (the rb8d and rb8e lines cut
the 4 KB one). Test: `user/tests/kernel/unbindfence.c` phases `bindq` and `windows` and the asynchronous user-fence
checks; host tests `tests/tlbinval_test.cpp` sections 9-10, `tests/direct_test.cpp`.

| # | rb8d state | Linux | rb8e |
|---|---|---|---|
| 1 | `svCopyBo`, `xeVramRead` and a failed BO move (`vramCopyToSys`) sealed their migrate window with a ranged invalidation and unmapped the DMA / released the pages at once | `xe_migrate_access_memory`: `dma_fence_wait` on the last migrate job, then `xe_migrate_dma_unmap`; BO pages go when the dma-resv (holding the job's fence) is idle; the window PTEs are only reached through a TLB the next migrate job invalidates first (`emit_migration_job_gen12`, `MI_INVALIDATE_TLB` migrate flush) | `migWindowAwait`: one seal per copy (tables also wait for the migrate queue's jobs, as `pmCopyAll`), the pages and DMA mapping go only once its invalidation completes (bounded by the fence timeout; otherwise kept, as for a late copy, and counted). A BO-move copy that timed out no longer has its DMA mapping unmapped by the caller |
| 2 | the bind user fence was waited for in the ioctl (2 s), then the client's late list | `xe_sync.c user_fence_worker`: mm referenced at parse (`mmgrab`), worker writes with `kthread_use_mm` + `copy_to_user`, then `wake_up_all(ufence_wq)` | a fence pending at return: page wired and mapped (`withAddressRange` on the task, `prepare`, `createMappingInTask`), written with one 64-bit store by the submit worker (kicked by TLB_INVALIDATION_DONE and job completions; 100 ms net), any ioctl or WAIT_USER_FENCE once the whole bind fence signaled, in return order; close writes the ready ones and drops the rest. Fallback (page not wired, 1024 pending): the old wait |
| 3 | TLB fence watchdog at 1 s; `tlbWait` / `xeGgttInvalWait` 1 s | `tlb_inval_timeout_delay` = HZ / 4 + 2 * `xe_guc_ct_queue_proc_time_jiffies` ((`CTB_H2G_BUFFER_SIZE` / 4 KB) s) | `xeTlbTimeoutNs(kH2gBytes)` = 2.25 s; the waits run 100 ms past it so the watchdog ends a lost one first |
| 4 | every VM_BIND's out-fence folded in the VM's previous one (whatever queue); `exec_queue_id` ignored | `to_wait_exec_queue` (q ?: vm->q[0]); `xe_exec_queue_last_fence_get/_set` per exec queue; `xe_vm_bind_ioctl`: unknown queue ENOENT, non-VM queue EINVAL | bind queues are objects with their own last fence (`XeBindQueue`, `xeBindLast`); id 0 keeps the VM's default queue; EXEC without batches on a bind queue signals its last fence (`xe_exec.c xe_sync_in_fence_get`); WAS signaled at once |
| 5 | `gJobTimeoutMs` comment said the watchdog had no run-time check | TDR at `job_timeout_ms` = 5 s, `check_timeout` against the same 5 s | comment rewritten: the run-time check exists, never-started jobs at 5 s (rb8d), started ones 10 s (`DRM_XE_JOB_TIMEOUT_MAX`) |
| 6 | a job with an exec user fence left direct submission (the armed slot had no store for it): with ANV_UFENCE=1 nothing would stay armed | user fence after the end-of-job flush, before the seqno (`emit_store_imm_ppgtt_posted`) | the armed slot calls a per-seqno post-stub (first-level GGTT batch) at that point; written with the job's stub before the mailbox (`xeDsPostStub`) |

Still open after rb8e: binds stay CPU writes in the ioctl (D9); the user fence of a VMA is not checked on unbind
(`xe_vm.c check_ufence` answers EBUSY while it is unsignaled); a user fence whose page cannot be wired (a BAR-mapped VRAM
BO) still takes the bounded wait.

## rb8f: the items rb8e left open (branch `kern4`, 12 Nov, untested on hardware)

Linux read for these: v6.18 `xe_vm.c` (`check_ufence`, `op_lock_and_prep`, `vma_add_ufence`, `op_add_ufence`,
`vm_bind_ioctl_ops_fini`, `vm_bind_ioctl_ops_execute`, `vm_bind_ioctl_signal_fences`, `xe_vm_bind_ioctl`), `xe_sync.c`
(`user_fence_create`, `user_fence_worker`, `xe_sync_entry_signal`, `xe_sync_ufence_get_status`), `xe_pt.c`
(`xe_pt_vm_dependencies`, `no_in_syncs`, `xe_pt_update_ops_run`), `xe_migrate.c` (`xe_migrate_update_pgtables`,
`xe_migrate_update_pgtables_cpu`), `xe_exec_queue.c`, `instructions/xe_mi_commands.h`. Counters: `debug.intelxe.stats`
lines "bind user fences (rb8f)" and "asynchronous binds (rb8f, debug.intelxe.bind_async N)" (the stats buffer grew to
12 KB). Switch: `debug.intelxe.bind_async` (default 0). Test: `user/tests/kernel/unbindfence.c` phases `busy`, `vramuf`,
`async`, `close`; host test `kernel/IntelXe/tests/bindq_test.cpp` (pure parts in `xe_bindq.h`).

| # | rb8e state | Linux | rb8f |
|---|---|---|---|
| 1 | an unbind of a VMA whose bind user fence had not signaled went through | `check_ufence` (from `op_lock_and_prep` for `DRM_GPUVA_OP_UNMAP` and the unmapping half of a `REMAP`, which a MAP over existing VMAs makes too): `-EBUSY` while `xe_sync_ufence_get_status` is 0; the VMA got the fence in `vm_bind_ioctl_ops_fini` (`op_add_ufence`: the MAP's VMA, a REMAP's prev/next, a PREFETCH's VMA); `user_fence_worker` sets `signalled` before `copy_to_user` ("allowing the UMD to safely reuse the same ufence without encountering -EBUSY"); the ioctl unwinds, no out-sync signaled | binding records carry an `XeUfState` (refcounted; `signalled` set before every store, or when the fence is given up); `bindUfBusy` refuses a call with `EBUSY` before any op when an op other than PREFETCH meets a record (UNMAP_ALL: of its handle) or a queued call's MAP whose fence is pending; split records and PREFETCHed ones take the call's fence. A call that fails, or a fence that is dropped, marks its state signaled so no record stays busy for good. Counted ("binds with one", "unbinds refused EBUSY") |
| 2 | a client's close wrote the ready bind user fences and dropped the rest | `user_fence_create` takes `mmgrab(current->mm)`; `user_fence_worker` writes if `mmget_not_zero` (the address space still has users), else drops ("ufence wasn't signaled") | the pending entries are kept (orphaned) with their page wired and kernel-mapped, or their BO held; written once ready if the process exists and is not exiting (`proc_find`, `proc_exiting`: a close at exit drops them, as Linux's mm then has no users), dropped as soon as it is gone, and after `kXeUfOrphanNs` = 15 s pending (a started job's 10 s limit plus the 2.25 s TLB fence timeout), `xeUfOrphanAction`. The late list (no page, no BO) is still dropped at close (counted). Pid reuse within 15 s is the one approximation |
| 3 | a user fence whose page could not be wired (a CPU mapping of a VRAM BO through the BAR: device memory has no pages) took the 2 s wait in the ioctl, then the late list | `copy_to_user` from the worker into the mm, whatever backs the page | `ufAsyncAddBo`: the address is looked up among the client's CPU maps (each VRAM cookie map's descriptor asked for its mapping in the task, `createMappingInTask(kIOMapAnywhere \| kIOMapReference)`: an existing one only, the lookup `IOConnectUnmapMemory64` does; then system BOs' `sys` descriptors); the BO is held and the value stored through the kernel's mapping of it (BAR2, which a CPU-mapped BO never leaves, fenced; or the system pages). Counted ("through the BO's mapping", "no BO either") |
| 4 (D9) | binds were CPU page-table writes in the ioctl after waiting there (10 s at most) for the in-fences | `xe_pt_vm_dependencies`: the CPU path only when `no_in_syncs` and `xe_exec_queue_is_idle`, and no overlapping update of the VM pending (range fences); else `-ETIME` and `__xe_migrate_update_pgtables` builds a job behind the in-fences, the queue's last fence and the overlapping updates; the ioctl returns with the job's fence in the out-syncs (`vm_bind_ioctl_ops_fini`); a no-op call signals the composite of its in-fences and the queue's last fence (`vm_bind_ioctl_signal_fences`) | with `debug.intelxe.bind_async=1` (`xeBindPath`): a call with pending in-fences is queued on its bind queue (`XeBindTl`: the named queue's or the VM's default; `bindJobQueue`: ops copied, BOs held, userptr pages wired in the ioctl in the caller's task, as Linux pins them there); its out-syncs get its own fence (`kXeBindSlot`: a record in a ring of 1024, signaled once the call is applied and the bind fence the apply produced has signaled; gen = the queue's id, so `fenceMerge` and `surfAdd` keep the later of one queue's fences); its user fence is written asynchronously once that has signaled. `bindRun` (a thread call kicked by the submit worker, its 100 ms net and every apply) applies queued calls under the client lock with the same code as the immediate path (`bindApply`), each queue's in submission order (`xeBindPick`), once their in-fences have signaled; a BO move of the client, a moving shared BO or system sleep puts a call off for 1 ms. A call behind queued calls of its queue is queued too (with the switch off as well); one overlapping a queued call of another queue of the VM gets that call's fence as an in-fence (`xeBindSpanOverlap`). EXEC without batches on a bind queue goes the same way. Without a free record or memory: the old wait. Client close drops its queued calls (their fences signal), VM_DESTROY marks the VM closed (its queued calls dropped when they come up); suspend saves the VRAM BOs only queued calls hold. Counted ("asynchronous binds (rb8f)") |

Differences from Linux that remain (documented in `xe_core.cpp` above `gBindAsync`):

- The binding records (Linux's VMA tree) change when a queued call is applied, not in the ioctl: an op error of a queued
  call (a purged BO, no page-table memory) is counted and logged (`g2hLog`) and its out-fence and user fence still
  signal, where Linux validates in the ioctl and kills the VM on a failure after the point of no return. The ioctl
  checks what it can (object handles and sizes, userptr wiring, op flags).
- The EBUSY check sees the queued calls' MAPs, not their other ops in advance (a queued UNMAP of a VMA is already
  past its own check, so it cannot cause a false EBUSY).
- Queued calls are applied by the CPU (as the immediate path), not by a copy-engine job: the GPU never writes page
  tables here.
- The switch stays off by default until the night tests have run `unbindfence async=... close=...` and the CTS /
  Geekbench workloads with it on.

Still open after rb8f: `debug.intelxe.bind_async` default (on after a clean night run); a bind fence's clear and
invalidation are folded per bind queue only (unchanged since rb8e); the late list of user fences with neither page nor
BO is dropped at close.

## lrmode: long-running VMs and the rb8c-rb8f rules (branch `lrmode`, 12 Nov, untested on hardware)

`DRM_XE_VM_CREATE_FLAG_LR_MODE` is accepted now (design and Linux references: DESIGN-lr-mode.md). Two rules of the
rounds above assumed that every job ends, which an LR job need not (NEO's ULLS ring runs for the life of the queue):

| Rule | dma-fence VM (unchanged) | LR VM | Linux |
|---|---|---|---|
| rb8c: a deferred free (page tables, BO memory) waits for the VM's jobs of that moment | `deferJobsSnap` | `deferSealLr`: one preemption cycle of the VM's queues (all confirmed off by the GuC), asked for only when one has work outstanding | `ttm_bo_release` waits for the resv; on an LR VM its BOOKKEEP fences are the queues' preempt fences (`xe_preempt_fence.c`) |
| a BO move waits for its VMs to be idle (5 s) | `vmIdle` | `lrHoldBegin` / `lrMoveReady` / `lrMoveDone`: the queues held off (schedule disable) for the copy, the remap and its invalidation, then enabled | `xe_bo_trigger_rebind` enables the preempt fences; `preempt_rebind_work_func` rebinds, waits, resumes |
| job watchdog, rb8d's "never started" and "stuck after reset" rules | as before | not applied (counted "past the job timeout") | `guc_exec_queue_init`: `MAX_SCHEDULE_TIMEOUT` for LR |

The CAT-fault dump (`engineDump`) needs nothing new: a held queue shows `off-sent` like any disabled one, and the
"long-running VMs" line of `debug.intelxe.stats` says whether a preemption or cycle was in progress.

## tlblite: the cause found, and the fix (16 Nov, branch `tlblite`)

### Symptom
Geekbench 7 OpenCL (through the Metal plugin, ANV, IntelXe) got GuC `MEMORY_CAT_ERROR`s on its own render/compute
context, then a context reset and ban, a GT reset, and a crash (exit 139). This happened only while another process
bound and unbound userptr memory: Safari's `com.apple.WebKit.GPU` process (IOSurface pages imported, about 80% of runs),
and deterministically with `user/tests/metal/churnmtl.m` (a 4 MB `newBufferWithBytesNoCopy` made, blitted, released
every 16 ms, i.e. one `MAP_USERPTR` and one unbind per 16 ms in its own VM): 8 of 8 runs.

### Ruled out (B580, diagnostic builds on branch `uptrfix`, not merged)
- Knobs with no effect: `range_inval=0`, `tlb_every_batch=1`, `hugepages=0`, `unbind_async=0`; `direct=0` was worse.
- What does not trigger it: idle Metal clients, clients submitting blit/compute/render work every 16 ms, a client
  holding 16 userptrs bound and idle, non-userptr buffer churn, CPU-only mmap/munmap churn, the GuC low-latency hint.
- Page tables (uptrdiag v1): at every error the faulting VM's tables matched their shadow at every level; there were
  no duplicate, foreign, freed or unlinked table pages in any VM (cross-VM check of every table); no BO was freed with
  binding records, no VRAM was given back with its clear pending, and there were no moves. The address the TLB data
  registers showed (0x210000000, ANV's shader heap + 256 MB) is simply not bound: the scratch null leaf.
- The batch (uptrdiag v3, parsed from the job's first-level batch in the ring): the walker in flight had a valid,
  bound kernel (KSP 0x8c00 into the shader heap's first chunk); a `RESOURCE_BARRIER` at ACTHD waited for it. Nothing
  in it named 0x210000000.
- Userptr pages: no wired page diverged from what its task maps; unwires happened only after their records went.
- The fault register (`XEHP_RING_FAULT_REG`) was "not valid" every time: the TLB data registers only latched an
  address. Their 0x210000000 was not a fault address.

### The evidence (uptrdiag v4)
- Every `MEMORY_CAT_ERROR` dump since uptrdiag v1 showed the last TLB invalidation "0 ms ago", nearly always still
  pending, with 3 deferred frees: churnmtl's unbind (its BO and two table pages). One such invalidation happens every
  16-20 ms and completes in well under a millisecond.
- With the GuC opt-in `OPT_IN_FEATURE_EXT_CAT_ERR_TYPE` (which IntelXe never sent before; Linux does, `xe_guc.c
  xe_guc_opt_in_features_enable`), every error reported **type 0x1**.
- The new per-invalidation log put the error **27 us after a HEAVY page-selective invalidation of churnmtl's VM**
  (`asid 24 (churnmtl) range 0x640000000+0x1000000 issued -27us done +25us`). Only one invalidation fell in the 5 ms
  before the error.
- A/B with `debug.intelxe.tlb_op`, 2 Geekbench runs each with churnmtl:

  | operation | runs | CATs |
  |---|---|---|
  | HEAVY + FLUSH_CACHE (Linux's encoding) | 2 of 2 crashed | 9 |
  | HEAVY, no FLUSH_CACHE | 1 of 2 crashed | 9 |
  | LITE + FLUSH_CACHE | 0 of 2 | 0 |

### Why
`guc_actions_abi.h` (enum `xe_guc_tlb_inval_mode`): HEAVY "blocks the pipeline of the engine(s) for which the
invalidation is targeted, and all the in-flight transactions are guaranteed to be Globally Observed before completing
the TLB invalidation". LITE invalidates at once and "is to be used only when it can be guaranteed (by SW) that the
address translations remain invariant for the in-flight transactions across the TLB invalidation". Xe2 has no
context-selective invalidation (`has_ctx_tlb_inval` is not set for graphics_xe2; `has_range_tlb_inval` is), so a
page-selective (ASID) or full invalidation targets every engine: a HEAVY invalidation for VM B's unbind blocks the
engine VM A's compute walker is running on. On this setup that ends in a CAT error of type 1 on A's context. Linux
sends HEAVY for every PPGTT invalidation too (`xe_guc_tlb_inval.c` `MAKE_INVAL_OP_FLUSH`, `send_tlb_inval_ppgtt`);
why it does not fault there was not established. The H2G messages here are bit for bit Linux's, with the same GuC image
(`bmg_guc_70.bin` 70.72.1; Linux requires 70.54 or later for BMG).

### The fix
- **LITE where the frees already wait for the VM's jobs** (`tlbLiteOk`): since rb8c, what an unbind removes (BO pages,
  userptr pages, VRAM, page-table pages) is freed only once its invalidation has completed AND every job its VM had in
  flight when the call was sealed has completed (a job's end includes its end-of-job flush), as TTM frees only once the
  VM's dma-resv BOOKKEEP fences signal. That is the guarantee HEAVY gives. LITE is used for VM_BIND unbinds, BO remaps,
  purges, migrate windows whose copies were waited for, and a dead VM's full invalidation. HEAVY stays for the
  synchronous unbind (`unbind_async=0`), `defer_jobs=0`, LR VMs (their frees wait for a preemption cycle only when
  busy), and GGTT invalidations. FLUSH_CACHE is kept.
- Deviation from Linux, on purpose and only where the frees are ordered after the jobs. The visible difference: an
  unbind's out-fence no longer waits until a still running job of the same VM has its in-flight transactions globally
  observed; its memory is not freed before that job ends either way.
- `debug.intelxe.tlb_op` (A/B only): bit 0 drops FLUSH_CACHE, bit 1 forces LITE everywhere, bit 2 forces HEAVY
  everywhere (the old operation); 0 = the policy.
- The GuC CAT error type opt-in, so the type shows in the existing "G2H MEMORY_CAT_ERROR" line.
- With it, separately: a BO's VRAM goes back to the buddy only once its fresh-VRAM clear has landed (a deferred entry
  waiting for the clear's fence), as TTM keeps a BO with unsignaled KERNEL fences. That was not this fault (the counter
  stayed 0), but blocks freed under a pending MEM_SET could become page tables.

### Results (B580, 16 Nov, the uptrfix2 build with the same policy)
- churnmtl + Geekbench OpenCL, the first 2 runs after each of two fresh boots (where HEAVY failed most): 4 of 4 clean.
- Safari open (the natural trigger): 3 of 3 clean. LITE overall: 17 of 17 runs, 0 CAT errors.
- HEAVY (`tlb_op=4`) late in a boot: 5 runs clean, consistent with the failures clustering after boot.
- `unbindfence`: pass (a reused range reads the stale 0). `bindstress` 10 min: pass, 2.98 M binds/unbinds, 1.78 M jobs,
  0 mismatches, 0 CAT errors, 0 leaks.

### Follow-up
- Linux wraps the TLB invalidation seqno at 20 bits (`xe_tlb_inval_types.h` `TLB_INVALIDATION_SEQNO_MAX 0x100000`);
  IntelXe uses the full 32 bits, and the done/issued comparisons (fences, deferred frees, the tlbinring TLB word) all
  rely on that. The 10-minute bindstress (2.98 M binds and unbinds, so probably more than 2^20 invalidations; not
  counted) passed without a stalled invalidation, which suggests the GuC echoes the 32-bit value, but neither that nor
  the reason for Linux's limit is established. Checked 17 Nov: no issue. The seqno is 32 bits and every comparison
  handles the wrap (host test `kernel/IntelXe/tests/tlbinring_test.cpp`, the words and fences on both sides of 2^32).

## catnight: command-level preemption, the second cause and the fix (17 Nov to 7 Dec, 0.1.8)

### Reproducer
- Reboot, auto-login, open Safari, then start Geekbench 7 OpenCL at once. About 90 % of such boots met a type-1 CAT
  error on that first run; later runs in the same boot were clean; after a GT reset every run met one.

### Diagnostic build `catdiag2`
- The fault VA `0x210000000` (the same address as in the 12 Nov dump above) is the shader heap's base + 256 MB, and it
  was unbound.
- WindowServer submitted to rcs about 0.4-0.5 ms before each CAT error.
- The vmcheck of the page tables found 0 anomalies.

### Knob arms over boots
The preemption level of render contexts was set per boot with `debug.intelxe.gpgpu_preempt` (`xe_preempt.h`, Linux's
debugfs `gpgpu_preemption_level`):

| `gpgpu_preempt` | Level | Boots with a CAT error |
|---|---|---|
| 0 | unchanged: the hardware's mid-thread | 4 of 5 |
| 2 | thread-group | 3 of 8 |
| 3 | command | 0 of 9 |

### Ruled out
The GGTT write ordering (`debug.intelxe.ggtt_wa`), direct submission's write ordering (`debug.intelxe.ds_wmb`), direct
submission itself, starting render contexts from the golden image (`debug.intelxe.default_lrc`), huge pages, the disk
shader caches, CVMServer, the time since boot and first-use VRAM.

### The fix
Compute work is preempted only at command boundaries: `debug.intelxe.gpgpu_preempt` defaults to 3, written to
`CS_CHICKEN1` by an `MI_LOAD_REGISTER_IMM` in the ring before every render batch (IntelXe's contexts start without a
saved image, so there is no `CTX_CS_CHICKEN1` dword to set as Linux does; `kernel/README.md`). 0 = the hardware's
mid-thread level and 2 = thread-group are kept for A/B tests; thread-group still faults. 0.1.8 on the B580
(6-7 Dec): 0 faults in 12 boots with the reproducer, the desktop at 180 fps during Geekbench, scores unchanged
(OpenCL 90 448, Metal 96 956).

### Open
- Why thread-group preemption faults too. A missing system routine (`STATE_SIP`) explains the mid-thread faults only.
