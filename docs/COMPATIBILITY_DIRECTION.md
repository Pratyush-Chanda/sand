# Compatibility direction

The screenshots describe a multi-personality ambition. The key design decision is to keep one native SAND kernel and implement operating-system personalities as userspace servers and loaders. Linux is the first and only compatibility personality present in the supplied source snapshot.

## Linux: first practical target

The existing `linuxsrv` is a Linux syscall server. The process manager and kernel provide the ELF/task/memory mechanisms; the Linux server handles the Linux syscall ABI for supported programs. The documented first target was static Linux programs, with musl and Toybox used as practical test workloads.

Current constraints are listed in `docs/linux-syscalls.md` and `docs/STATUS.md`. In particular, the present support is not equivalent to general Linux compatibility: dynamic linking, threads/futexes, real signals, writable filesystem semantics, networking and full terminal behaviour remain incomplete.

## Darwin/XNU: userspace compatibility, not an XNU kernel port

The development discussion considered two distinct meanings of “XNU support”:

- porting or building Apple's XNU kernel, which is a separate and much larger undertaking; and
- implementing enough Darwin/XNU-facing userspace interfaces above the native SAND microkernel to load and run selected Darwin applications.

The chosen direction in the discussion was the second. The planned pieces include:

- a Mach-O loader;
- Mach-style ports, messages and rights, including a bootstrap/name-service mechanism;
- a Darwin/BSD syscall service;
- the runtime and loader work needed by `dyld`;
- reuse or adaptation of suitable open-source Darwin userspace components where licensing and dependencies permit.

The conversation discusses Darling as a potentially useful source of reusable components, not as a ready-made drop-in solution. Darwin compatibility is not implemented in the supplied source archive.

The initial target discussed was basic command-line applications. Cocoa/AppKit, Metal and broader GUI support require much more: a framebuffer or graphics stack, a window server, input services, runtime libraries and additional APIs. A successful Mach/BSD syscall layer alone would not make modern macOS GUI applications run.

## Windows: Wine first, Proton later

The discussion compared a Linux-personality route with a Windows NT/ReactOS-style personality. The preferred path was to get Linux ABI support working first and run Wine above that personality. This makes use of the Linux environment Wine expects and allows the same Linux work to serve Linux ELF applications.

Proton is a later possibility, not a short-term compatibility promise. The screenshots note that Proton expects substantial Linux functionality and graphics/runtime facilities, including Vulkan or equivalent graphics support, GPU/display/input/audio paths, threading and synchronization primitives, filesystem and networking behaviour.

Wine and Proton are not included in the supplied implementation snapshot.

## Suggested compatibility claims

When reporting progress, name the exact compatibility layer and tested programs. Prefer statements such as “runs this static musl-linked test binary” over “supports Linux”, and “Mach-O loader experiment accepts this test executable” over “supports macOS”. Avoid broad OS-compatibility claims until a defined test suite exists.
