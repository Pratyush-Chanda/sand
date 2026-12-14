export const meta = {
  name: 's4-name-spoofing-design',
  description: 'Design and judge a minimal fix for S4 name spoofing in the SAND name service',
  phases: [
    { title: 'Design', detail: 'three independent candidate fixes' },
    { title: 'Judge', detail: 'score candidates against project constraints' },
  ],
}

const FACTS = `
Project: SAND, a from-scratch x86-64 microkernel OS. Repo root /home/user/sand, build root /home/user/sand/src.
Task: fix ONLY security issue S4 (name spoofing). Do not touch other S-issues.

Established facts (verify against the source before relying on them):
- /home/user/sand/src/user/init.c is task 0 and the name service. NS_REGISTER: finds an existing entry with the same 16-byte name and OVERWRITES names[slot].id = m.from, else takes a free slot. No sender check. MAX_NAMES 16, MAX_WAITERS 16. Replies are blocking sys_send (that is S1, out of scope).
- init spawns: console (SPAWN_IO), vfs (SPAWN_INITRD), procmgr (SPAWN_PROCMGR), linuxsrv (SPAWN_LINUX), then shell or launch. sys_spawn returns the new task id, so init knows the core servers' tids.
- Registrations today: console.c:71 ns_register("console"); vfs.c:176 ns_register("vfs"); procmgr.c:249 ns_register("procmgr"); linuxsrv.c:1003 ns_register("linux"); math.c:5 ns_register("math").
- Lookups today: launch.c console+procmgr; client-a.c/client-b.c console+math; fsdemo.c console+vfs; procmgr.c "vfs" and "linux"; linuxsrv.c console+vfs+procmgr; shell.c console+procmgr.
- "math" is spawned later by procmgr (launch.c pm_spawn(pm,"math",0,0)), NOT by init, so a fix must keep dynamically spawned programs able to register their own name.
- Kernel: SYS_SPAWN (init only, me->priv) loads bin/<name> from the initrd and stores the name in tasks[id].name[32]. SYS_TASK_CREATE (SPAWN_PROCMGR only) also stores the caller-supplied name in tasks[].name and sets creator. So the kernel already knows each task's program name, but the registered service name can differ ("linuxsrv" binary registers "linux").
- struct msg { u64 from, tag, a, b, map_va, map_n; }; NS_REGISTER uses a,b = the 16-byte packed name, so there is no free payload word for a claimed tid. map_va/map_n are only filled for page grants, and init currently receives with no grant window.
- ulib.h: ns_register/ns_lookup pack the name with pack_name (up to 16 chars into two u64), send to NS_TASK 0, wait for MSG_REPLY, return m.a. call() is the generic request/reply helper.
- Kernel sets m.from itself; sender ids cannot be forged.
Hard constraints from AGENTS.md: keep the name service in userspace (kernel mechanisms, userspace policy); prefer explicit capabilities and least authority; preserve ABI structures, syscall numbers, service names, source paths and linker layout unless an intentional migration is documented and tested; small reviewable change; no unrelated refactors; a fix may not be marked fixed without regression evidence.
Environment: gcc, nasm, musl-gcc and qemu-system-x86_64 are installed; make / make run work (BIOS QEMU boot).
`

const DESIGN_SCHEMA = {
  type: 'object',
  properties: {
    approach: { type: 'string' },
    files_changed: { type: 'array', items: { type: 'string' } },
    mechanism: { type: 'string', description: 'precise rules: who may register what, duplicate/overwrite semantics, error returns' },
    abi_impact: { type: 'string' },
    races_and_failure_modes: { type: 'array', items: { type: 'string' } },
    spoofing_cases_still_open: { type: 'array', items: { type: 'string' } },
    regression_test_plan: { type: 'string' },
    estimated_lines: { type: 'string' },
  },
  required: ['approach', 'files_changed', 'mechanism', 'abi_impact', 'races_and_failure_modes', 'spoofing_cases_still_open', 'regression_test_plan'],
}

const CANDIDATES = [
  {
    key: 'kernel-spawn-capability',
    brief: `Candidate A: bind a name-registration capability at task creation. The kernel records, per task, the one service name it is allowed to register (defaulting to its program name), and refuses to deliver NS_REGISTER to init when the claimed name does not match. init additionally refuses to overwrite an existing binding. Work out exactly how the allowed name reaches the kernel for BOTH SYS_SPAWN (init's core servers, where binary "linuxsrv" must be allowed to register "linux") and SYS_TASK_CREATE (procmgr's programs), using currently unused argument registers if that avoids an ABI break, and specify init's duplicate policy.`,
  },
  {
    key: 'userspace-only',
    brief: `Candidate B: fix it entirely in userspace, no kernel changes. init owns a policy table for the core names (bound to the tids it spawned) and procmgr acts as registrar for the programs it spawns. Solve the central problem honestly: NS_REGISTER's two payload words are fully occupied by the 16-byte name, so a relayed registration cannot also carry a claimed tid. Consider and price every option (8-byte names for a second tag, a granted-page payload with init receiving into a grant window, two-message grant-then-register handshakes, restricting self-registration). If every variant is worse than a small kernel change, say so explicitly rather than hiding the cost.`,
  },
  {
    key: 'kernel-name-match',
    brief: `Candidate C: the kernel enforces "a task may only register a name equal to its own tasks[].name" in the send path, and init enforces first-registration-wins with no overwrite. Handle the "linuxsrv" binary registering "linux" without renaming the binary, the source file, or the service name (options include init pre-binding that one alias to the tid it spawned). Enumerate whether a hostile task could ever be created with a victim's name via SYS_TASK_CREATE/procmgr, including Linux programs, and what that means for residual spoofing risk.`,
  },
]

phase('Design')
const designs = await parallel(CANDIDATES.map(c => () =>
  agent(`${FACTS}\n\n${c.brief}\n\nRead the actual files (init.c, ulib.h, abi.h, the kernel spawn/send paths, procmgr.c) before committing to details. Return a concrete, implementable design, not general advice. Be specific about exact message/syscall semantics and about any boot-time race between a child registering and init recording policy.`, {
    label: `design:${c.key}`,
    phase: 'Design',
    schema: DESIGN_SCHEMA,
  }).then(d => ({ key: c.key, design: d }), e => ({ key: c.key, error: e.message }))
))

const viable = designs.filter(d => d.design)
log(`${viable.length}/3 candidate designs returned`)

phase('Judge')
const JUDGE_SCHEMA = {
  type: 'object',
  properties: {
    ranking: { type: 'array', items: { type: 'object', properties: {
      approach: { type: 'string' },
      score: { type: 'number' },
      reason: { type: 'string' },
    }, required: ['approach', 'score', 'reason'] } },
    recommended: { type: 'string' },
    synthesis: { type: 'string', description: 'the exact recommended mechanism, merging the best ideas' },
    must_have_tests: { type: 'array', items: { type: 'string' } },
    rejected_and_why: { type: 'string' },
  },
  required: ['ranking', 'recommended', 'synthesis', 'must_have_tests'],
}
const LENSES = [
  'correctness and boot-time races: would the system still boot and every existing lookup still resolve, in every interleaving?',
  'security and least authority: which spoofing paths remain open, and is the trust placed in init/procmgr/kernel justified and minimal?',
]
const judged = await parallel(LENSES.map((lens, i) => () =>
  agent(`${FACTS}\n\nHere are ${viable.length} candidate designs for S4:\n${JSON.stringify(viable, null, 2)}\n\nJudge them specifically through this lens: ${lens}\nVerify load-bearing claims against the real source (especially sys_send, spawn paths, and who can create tasks with what names). Recommend ONE mechanism and give the exact rules to implement. Flag any candidate that silently breaks an existing lookup or leaves core-name spoofing open.`, {
    label: `judge:${i}`,
    phase: 'Judge',
    schema: JUDGE_SCHEMA,
  })
))

return { designs: viable, judged: judged.filter(Boolean) }
