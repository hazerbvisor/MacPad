# Bounded service startup

Run `sh tests/fixtures/service-bootstrap/test.sh` with a C11 compiler.

Two scheduler tasks use different private mappings at the same guest
addresses. The provider blocks until the client finds `org.macpad.probe`
and sends its four-byte challenge. The provider must look up a separate
`org.macpad.reply` endpoint to echo the received value. No reply right
is transferred. Only a matching acknowledgement starts the client.
The fixture repeats this with a different token, runs at most eight
one-tick slices per session and expires both endpoints on task termination.

The first negative control changes **only** the provider's registration to
`org.macpad.probE`. A live endpoint still exists, but the exact prerequisite
does not. The client must fault at lookup with `MP_IPC_NO_PORT`, the provider
must remain blocked, neither receive buffer may change and no message may
be sent. A second control repeats the second challenge but substitutes
the first challenge value in the provider's otherwise valid reply. Both
messages must be received and parsed, but the client must fault without
starting and the provider must exit normally. This simulates stale reply
content, not reuse of an expired right. In every case receiving on either
retired endpoint must fail.

The [adapter](../../../darwinmsg/mp_darwinmsg.h) is called directly. Each
message has a 24-byte [user header][header], [COPY_SEND][disposition],
a private protocol ID and one inline word. The receiver checks every field,
including its local name and the eight-byte [format-0 trailer][trailer].
These are C task callbacks, not guest ARM64 instructions, Mach traps,
MIG requests, host processes or an implementation of launchd.

[header]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L548-L555
[disposition]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L313-L320
[trailer]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L636-L645
