# MacPad: running the macOS desktop in user space

**Goal:** run a local macOS session, including Finder, Dock and Terminal, inside one iPad app. The current milestone tests small, self-authored fixtures. It does not boot macOS or establish iPad performance.

## The boundary

[Henge](https://github.com/Leviidev/Henge/blob/main/docs/architecture.md) emulates a Mac, including the kernel and hardware. [iDroid](https://github.com/tiann/iDroid/blob/main/docs/architecture.md#core-design) replaces XNU services, runs each guest process in a Linux process and relies on Linux for system-call interception. [Ordinary iOS apps cannot spawn arbitrary child processes](https://developer.apple.com/forums/thread/747499). MacPad must supply those boundaries itself.

```text
iPadOS app
  guest scheduler
    task A: threads, ARM64 state, address map, port rights, file table
    task B: threads, ARM64 state, address map, port rights, file table
            | checked guest requests       ^ replies and wakeups
  Darwin service model: Mach messages, virtual memory, files, clocks
            | shared surfaces              ^ touch, keyboard, pointer
  display backend: bounded frame queue -> Metal -> iPad screen
```

In this design, each virtual task is a data structure, not a host process or a security boundary for untrusted code. A task yields when its instruction budget runs out or a receive blocks. Message delivery wakes the receiver. A guest fault should stop that task, not the entire app.

## Current runtime contracts

The smoke tests cover block/wake over a synthetic service protocol and private guest stacks that survive cooperative yields. The [iPad diagnostic](../ipad/README.md) runs both checks and tests host Metal separately. Neither consumes real macOS binaries.

| Component | What to check | What it does not prove |
| --- | --- | --- |
| `loader/` | Validate a self-authored ARM64 Mach-O fixture's header, mapped ranges and entry point before use. Reject truncated input. | Dynamic linking or shared-cache support. |
| `guestdata/` | Fetch and transfer through bounded, task-owned mappings with explicit permissions. | Shared mappings or Darwin virtual memory. |
| `cpu/` | Run a bounded ARM64 instruction subset. Hand control to the runtime on a guest service request; report unsupported instructions explicitly. | General ARM64 compatibility or JIT execution on the iPad. |
| `scheduler/` | Round-robin guest callbacks have bounded dispatch, explicit blocking and safe wakeup. | Real guest thread or process APIs. |
| `ipc/`, `mailbox/` | Deliver a bounded message only to a task with receive rights. Test a full queue and a denied sender. | Binary compatibility with Mach messages or system services. |
| `ipad/` | Clear an RGBA texture on the host GPU and verify the pixel bytes. | A working desktop or a device benchmark. |

**Execution strategy.** Keep the interpreter as the reference. Use an ARM64-to-ARM64 JIT only where the host already permits it. Compare registers, memory changes and stop reasons at block boundaries, including faults and budget limits. Key cached blocks by address space and code generation; invalidate them on remapping. Emission alone does not establish execution.

## Successive integration tests

These are acceptance criteria; `make test` exercises the synthetic roundtrip and the mapped stacks. See [desktop bring-up gates](bringup.md) for the remaining milestones.

1. **Two-task round trip.** Two ARM64 fixtures share a protocol, not private memory. A sends `ping`; B replies `pong`. Check payloads, recipient and both exit states. Repeat with no send right, no receiver and an invalid address. Require a denial, timeout or fault, never a hang.
2. **Dynamic loading.** Link a self-authored executable with one library. Verify a known return value, then remove the library and check that the failure names it. Separately verify the guest version's [dyld](https://github.com/apple-oss-distributions/dyld) and shared cache.
3. **Service startup.** With a compatible guest image you have permission to use, verify that the guest’s `launchd` starts two services. One registers a name; the other gets a reply through it. Check cleanup on exit. This requires real guest [Darwin interfaces](https://github.com/apple-oss-distributions/xnu).
4. **Display and login.** Present a test surface using [Metal](https://developer.apple.com/documentation/metal). Check pixel values, stride, resizing and buffer ownership across frames. Then require a guest WindowServer frame and a responsive login screen. A host-rendered mock does not count.
5. **Desktop.** Check Finder and Dock are guest processes. Launch Terminal from Finder, run a command, verify output, switch windows and close Terminal without losing the session. Record unsupported services.

## Performance and provenance

On the same iPad and workload, record OS versions, runtime commits, backend, resolution, power and thermal state. Separate cold start from warm performance. Over five or more cold starts and at least 30 warm runs per configuration, report median time to an interactive desktop, peak memory, median and p95 frame time, plus failures. Compare with Henge only when both reach the same milestone. Skipping the guest kernel may save work, but instruction translation, memory checks and graphics still cost time.

The links are references, not dependencies. Do not commit Apple firmware, shared caches, proprietary binaries, signing material or personal logs. Before reusing code, record its origin, revision, license and notices, then check distribution terms.
