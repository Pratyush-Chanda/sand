export const meta = {
  name: 's4-fix-adversarial-review',
  description: 'Adversarially review the S4 name-spoofing fix and its regression test',
  phases: [
    { title: 'Review', detail: 'four independent review lenses over the diff' },
    { title: 'Verify', detail: 'adversarially confirm or refute each finding' },
    { title: 'Synthesize', detail: 'decide what must change' },
  ],
}

const CONTEXT = `
Repo: /home/user/sand (SAND, a from-scratch x86-64 microkernel OS). Build root: /home/user/sand/src.
You are reviewing an uncommitted change that fixes exactly one security issue: S4 "name spoofing"
(top-level /home/user/sand/SECURITY.md). Do not propose work on other S-issues.

The change (see \`git -C /home/user/sand diff -- src/kernel.c src/user/init.c src/user/linuxsrv.c src/user/launch.c src/Makefile SECURITY.md docs/ARCHITECTURE.md\`; note src/user/ns-test.c is NEW and untracked, read it directly):

1. kernel.c sys_send(): a registration message (dest == NS_TASK && tag == NS_REGISTER) is refused
   unless the claimed 16-byte name equals the sender's own program name (tasks[].name, truncated to
   15 chars). The check happens before the send blocks; it returns -1.
2. init.c: init binds the four core service names ("console", "vfs", "procmgr", "linux") to the task
   ids it gets back from sys_spawn, and the NS_REGISTER path now refuses to overwrite a name that is
   already bound to a different task (the owner may re-register idempotently).
3. linuxsrv.c: it no longer calls ns_register("linux") because init binds that name for it (the
   program is named "linuxsrv", the service is called "linux").
4. New test program src/user/ns-test.c (built as "ns-test", spawned at the end of the demo session in
   src/user/launch.c): it looks up console/vfs/procmgr/linux/math, tries to register each of those
   names, checks the lookups still return the original ids, checks an empty and a 16-char name are
   refused, checks that registering its OWN name succeeds, and checks the math server still answers.
   Makefile: "ns-test" added to USER_PROGS.

Evidence already collected (logs on disk, you may read them):
- /home/user/.claude/jobs/558e5c43/tmp/baseline-run.log  (before the fix, no test program)
- /home/user/.claude/jobs/558e5c43/tmp/prefix-run.log    (before the fix, WITH the test: every spoof
   attempt succeeded and the victim names resolved to the attacker: [ns] FAILED)
- /home/user/.claude/jobs/558e5c43/tmp/fixed-run.log     (after the fix: all [ns] checks ok)
- /home/user/.claude/jobs/558e5c43/tmp/fixed-efi.log     (same under the UEFI/OVMF path)
- /home/user/.claude/jobs/558e5c43/tmp/fixed-shell2.log  (interactive shell path)
Toolchain: gcc, nasm, musl-gcc, qemu-system-x86_64, grub2-mkstandalone, OVMF present.
Constraints (AGENTS.md): keep the name service in userspace; prefer explicit capabilities and least
authority over ambient task ids; preserve ABI structures, syscall numbers, service names and source
paths unless an intentional migration is documented and tested; small reviewable changes; never mark
an issue fixed without regression evidence; do not commit src/out.
`

const FINDINGS = {
  type: 'object',
  properties: {
    findings: {
      type: 'array',
      items: {
        type: 'object',
        properties: {
          file: { type: 'string' },
          line: { type: 'number' },
          severity: { type: 'string', enum: ['important', 'nit'] },
          claim: { type: 'string', description: 'what is wrong or risky' },
          evidence: { type: 'string', description: 'concrete code path or failing scenario' },
          suggested_fix: { type: 'string' },
        },
        required: ['file', 'severity', 'claim', 'evidence', 'suggested_fix'],
      },
    },
  },
  required: ['findings'],
}

const LENSES = [
  {
    key: 'security',
    prompt: `SECURITY lens. Try to break the new name-registration rule. Consider: a task whose program name equals a core service name (procmgr can spawn any program present in /bin or /linux - can a client ask procmgr to spawn a second "console" or "math" task, and what happens then?); Linux personality clients (they can send native SYS_SEND messages - can they claim a name?); forked and exec'd tasks (does the kernel keep the original program name after execve?); tasks with names longer than 15 characters; the empty name; a name that differs only in trailing bytes of the 16-byte packing (pack_name in ulib.h pads with zeros and truncates at 16 chars - can two different C strings pack to the same 16 bytes and so collide?); whether the refusal path can be bypassed by delivering the message some other way than sys_send (look for other paths that deliver a message to a task, e.g. kernel-generated notifications, or a pending T_SEND delivery); whether init's binding of the core names can be raced (a task registering the same name in the window between sys_spawn returning and init's bind call).`,
  },
  {
    key: 'correctness',
    prompt: `CORRECTNESS lens. Does the change break anything that used to work? Check every ns_lookup call site in src/user/*.c against the new binding rules and verify the name still resolves to the right task: "console", "vfs", "procmgr", "linux", "math". Check init.c's new bind() helper for lost or duplicated wakeups of waiters, for the case where the name table is full, for the case where the same task registers twice, and for the case where the table already contains the name from init's own binding. Check that the kernel's union-based comparison in sys_send is correct for names shorter than 16 bytes, exactly 16 bytes, and empty. Check that the linuxsrv change does not leave the "linux" name unbound or bound to the wrong task. Check the new test program ns-test.c for logic errors that could make it report success when the vulnerability is present (for example: does it verify the id it gets back, or only that a call returned non-negative?).`,
  },
  {
    key: 'test-quality',
    prompt: `TEST QUALITY lens. Read src/user/ns-test.c and the logs named in the context. Does the test actually prove the property, or could it pass vacuously? Could ns_register fail for an unrelated reason (e.g. the send failing because init is busy) and be mistaken for a successful refusal? Are the pre-fix and post-fix logs sufficient evidence that the test detects the vulnerability? Are there cases the test misses that matter (a task registering a name that is not yet taken but is claimed later; overwriting by a second registration of the same name from a different task; a Linux client attempting the same)? Is the test's placement in the demo session (src/user/launch.c) safe: does it run after the other programs, and does it leave the machine in a state where the kernel still shuts down cleanly (the logs show "no runnable tasks - shutting down" and "frames leaked: 0")?`,
  },
  {
    key: 'process',
    prompt: `PROCESS AND COMPLIANCE lens (AGENTS.md is at /home/user/sand/AGENTS.md - read it). Check: is the change minimal and reviewable, with no unrelated refactors? Is the kernel/userspace boundary respected (the name service stays in userspace; the kernel change is a capability check, not service policy)? Were the syscall numbers, ABI structures, service names and source paths preserved? Is SECURITY.md updated accurately (status wording, the evidence quoted, the "Already handled" paragraph)? Is docs/ARCHITECTURE.md accurate? Is docs/linux-syscalls.md affected at all (it should NOT need a change - no Linux syscall behaviour changed)? Is src/out/ handled per the rules? Note that src/out/ is tracked in git in this repo despite AGENTS.md saying it is not - is that pre-existing and unrelated to this change? Also check whether the new kernel code compiles cleanly under the project's strict flags (-Wall -Wextra -ffreestanding) and whether the union type-punning in sys_send is acceptable in this codebase's style.`,
  },
]

phase('Review')
const raw = await parallel(LENSES.map(l => () =>
  agent(`${CONTEXT}\n\n${l.prompt}\n\nRead the real files and logs; verify every claim you make against the source before reporting it. Report only defects you can substantiate with a concrete code path, not speculation. If a lens finds nothing, return an empty findings array - do not invent findings.`, {
    label: `review:${l.key}`,
    phase: 'Review',
    schema: FINDINGS,
  }).then(r => ({ lens: l.key, findings: (r && r.findings) || [] }), e => ({ lens: l.key, error: e.message, findings: [] }))
))

const all = raw.filter(Boolean).flatMap(r => r.findings.map(f => ({ ...f, lens: r.lens })))
log(`${all.length} raw findings from ${raw.filter(Boolean).length} lenses`)
if (!all.length) {
  return { raw, verified: [], synthesis: 'No findings.' }
}

phase('Verify')
const VERDICT = {
  type: 'object',
  properties: {
    real: { type: 'boolean' },
    reasoning: { type: 'string' },
    severity: { type: 'string', enum: ['important', 'nit'] },
    fix: { type: 'string' },
  },
  required: ['real', 'reasoning', 'severity'],
}
const batches = []
for (let i = 0; i < all.length; i += 4) batches.push(all.slice(i, i + 4))
const verified = await parallel(batches.map((batch, bi) => () =>
  agent(`${CONTEXT}\n\nAdversarially REFUTE each of these candidate findings about the S4 fix. For each one, try hard to show it is wrong (the code does not say what the finding claims, the scenario is impossible, the project accepts the behaviour by design, or the fix already handles it). Default to real=false when uncertain. Give a corrected severity and a concrete fix for the ones that survive.\n\n${JSON.stringify(batch, null, 2)}`, {
    label: `verify:${bi}`,
    phase: 'Verify',
    schema: {
      type: 'object',
      properties: { results: { type: 'array', items: VERDICT } },
      required: ['results'],
    },
  }).then(r => ({ batch: bi, results: (r && r.results) || [] }), e => ({ batch: bi, error: e.message, results: [] }))
))

const survivors = []
verified.filter(Boolean).forEach(v => v.results.forEach((res, i) => {
  if (res.real) survivors.push({ ...all[v.batch * 4 + i], verdict: res.reasoning, severity: res.severity, fix: res.fix })
}))
log(`${survivors.length} findings survived verification`)

phase('Synthesize')
const SYNTH = {
  type: 'object',
  properties: {
    must_fix: { type: 'array', items: { type: 'string' }, description: 'concrete edits required before this is called fixed' },
    optional: { type: 'array', items: { type: 'string' } },
    residual_risks: { type: 'array', items: { type: 'string' }, description: 'accepted limitations to document' },
    verdict: { type: 'string', description: 'is the S4 fix correct, minimal and evidenced?' },
  },
  required: ['must_fix', 'optional', 'residual_risks', 'verdict'],
}
const synthesis = await agent(`${CONTEXT}\n\nThese findings survived adversarial verification:\n${JSON.stringify(survivors, null, 2)}\n\nDecide what must change before this can be called a correct, minimal, evidenced fix for S4. Be concrete (file, function, what to write). Distinguish must-fix defects from optional polish and from accepted residual risks that belong in SECURITY.md. If a survivor is not actually a defect in the current change, say so and drop it.`, {
  label: 'synthesis',
  phase: 'Synthesize',
  schema: SYNTH,
})

return { raw, survivors, synthesis }
