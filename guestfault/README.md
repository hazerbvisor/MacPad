# Guest startup diagnostics

Run `sh guestfault/test.sh`. Use one log per scheduler session. The host
records the first **semantic failure** of each task in encounter order.
A normal exit, budget yield, trap, or mailbox wait is not itself a failure.
Inspect `entries[0..count)` or copy one record with `mp_guestfault_get`.
A second failure for the same task cannot replace the original entry.

For a CPU failure use the current guest PC, kind `MP_GUESTFAULT_STOP`,
operation zero, and a nonzero stop code. For a rejected service use the
**trapping** PC (the mapped SVC stop has already advanced by four), kind
`MP_GUESTFAULT_SERVICE`, a known operation and nonzero error code. Supply
only host-defined IDs, not untrusted register values. The diagnostic
stores a 32-bit image-relative byte offset or `MP_GUESTFAULT_OUTSIDE`,
not the image base, absolute address, register contents or request data.
Do not recycle task IDs or reset the log while a session is live.
