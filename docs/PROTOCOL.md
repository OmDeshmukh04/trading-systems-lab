# M2 Historical Protocol Reconstruction

This module implements the declared ITCH 5.0 subset for synthetic/offline
research. It has no exchange connection and has not been validated against a
real market-data capture. It never calls `OrderBook::submit` or infers matches.
The matcher types `Order`, `Side`, and `Level` are reused as values only. ITCH
price ticks are **1/10000 currency unit** and must not be passed to the demo
matcher's cent-based price formatter.

## Integration API

`include/Itch.hpp` declares:

```cpp
namespace quant {
Json replayItchFile(const std::filesystem::path& input);
void writeItchDemo(const std::filesystem::path& outputFile);
}
```

The caller creates the output directory. For `protocol-demo --out DIR`, call
`writeItchDemo(DIR / "fixture.itch")`, then serialize
`replayItchFile(DIR / "fixture.itch")` to `DIR / "protocol.json"`. For
`protocol --input FILE --out DIR`, serialize `replayItchFile(FILE)` instead.
`writeItchDemo` overwrites the specified file and reports write/close failures.
The module uses the existing `Json.hpp` alias to nlohmann JSON.

Build integration needs `src/Itch.cpp` and nlohmann's include dependency on the
library, and `tests/itch_test.cpp` in the GoogleTest executable. No matcher
implementation, CMake file, CLI, or gateway is modified by this module.

The JSON has `schema_version: 1`, `mode: "historical_reconstruction"`, `source`
(input path), `price_scale: 10000`, `supported_types`, `events`, and `summary`.
Each event has `seq`, `time_ns`, `type`, `description`, `bids`, `asks`, and
`live_orders`. Levels contain `price_ticks`, `quantity`, and `orders`. Prices
and quantities are integer JSON values. `seq` is the one-based file record
number, not an exchange sequence or timestamp.

The view is per instrument: `stock_locate` identifies the message and
`view_stock_locate` identifies the displayed depth. A system event retains the
last instrument view; before a directory it shows empty depth. `stock` names
that instrument. `live_orders` counts all instruments. No prices from different
symbols are combined. An execution event adds `execution` with `order_id`,
`match_number`, `quantity`, `price_ticks`, and `printable`; H events include
`trading_state` and `reason`, and S events include `event_code`.

`summary` contains `messages`, `live_orders`, `executed_quantity`, `unsupported`
and `session_ended`. Executed quantity means displayed shares removed by E/C,
including non-printable C executions; it is not consolidated trading volume.
Unsupported input throws, so every successfully returned summary has
`unsupported: 0`. Replay never returns a success-shaped partial result.
An active session may end at clean EOF without S/C; `session_ended` then is
false. An empty file is not a valid UI replay.

## Payload Contract

The official sources checked on 2026-09-30 are Nasdaq's
[TotalView-ITCH 5.0 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification.pdf)
and [MoldUDP64 V1.00](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/moldudp64.pdf).
The supported payload sizes, including their type byte, are:

| Type | Bytes | Applied meaning |
| --- | --- | --- |
| S | 12 | Session controls |
| R | 39 | Daily instrument directory |
| A | 36 | Add displayed order |
| F | 40 | Add with participant attribution |
| E | 31 | Execute at displayed price |
| C | 36 | Execute at explicit execution price |
| X | 23 | Reduce displayed quantity |
| D | 19 | Remove remaining quantity |
| U | 35 | Replace ID, quantity and price |
| H | 25 | Instrument trading state |

`quant::itch::decodePayload(Bytes)` accepts exactly one unframed payload. It
checks exact length before field access, reads unsigned big-endian integers
without unaligned casts, and retains all six timestamp bytes. Timestamps must
be within a 24-hour day. Price(4) is retained exactly and checked against its
documented maximum of 2,000,000,000 ticks. Zero price is representable; zero
share updates are rejected. Fixed alpha fields must be printable ASCII; stock
symbols are right-trimmed and cannot be empty or contain internal spaces.
Side, printable, session-event, and trading-state enums are validated.
Directory classification/status fields are preserved as ASCII metadata;
the module does not interpret their regulatory implications.

All other types, including P/Q/B non-displayed, cross and broken trades, fail
with `ProtocolError(ErrorCode::UnsupportedType)`. There is no skip mode, guessed
length, or reinterpretation of an unknown message. A full production feed will
usually contain unsupported types and is outside this subset's replay scope.
`ProtocolError::code()` distinguishes framing, semantic, session and I/O errors.

## Reconstruction

`ReconstructionBook::apply(Message)` returns an optional `Execution` for E/C.
The caller can inspect `find`, `snapshot`, `bidLevels(locate)`,
`askLevels(locate)`, `instruments`, counters, and `tradingAllowed(locate)`.
Snapshots are ordered by reference ID; depth is aggregated in best-price order.
This is displayed-order reconstruction, not a FIFO matching or fill simulator.

An initial S/O is mandatory. Duplicate S/O is rejected; use explicit `reset()`
to reconstruct another session. S/C ends the session and rejects further
payloads. Directory records assign a nonzero locate and unique symbol once
per session; symbol/locate disagreement fails. Instruments default to halted.
S/Q opens the market gate; S/M, S/E and S/C close it. H/T permits trading for
that symbol; H/H, H/P and H/Q block it. Other system events are recorded, but
the full chronological schedule of session-control codes is not enforced.
Published adds, removals and executions still reconstruct during a halt.

Adds remain in the book even if they lock or cross existing prices. E uses
the referenced display price; C uses its own execution price and printable
flag, without changing the remaining order's display price. X/E/C cannot
remove more than the remaining quantity, and a zero remainder removes the ID.
U preserves side, instrument and attribution. Order reference IDs cannot be
reused anywhere within a session, including after deletion or replacement.
Unknown references, duplicate replacement IDs and symbol mismatches fail
before logical book state or counters change. Rejected semantic operations
leave the previous snapshot intact. Allocation failure is not a persistence
or crash-recovery guarantee.

## Transport and Health

`decodeMoldPacket(Bytes)` parses transport only. Returned payload spans borrow
the caller's datagram; keep its storage alive. The header has an exact ten-byte
session, unsigned 64-bit sequence, and unsigned 16-bit count. Data blocks have
two-byte lengths. Count zero is a heartbeat; count 65535 is session end; both
require an otherwise empty packet. Zero-length Mold blocks are structurally
valid but cannot decode as ITCH. Trailing bytes, truncation, sequence zero,
overflow and oversized datagrams fail. The default datagram bound is 65,507
bytes. Transport does not assume anything about payload message lengths.

`MoldItchFeed::ingest(Bytes)` composes transport with reconstruction. Session
identity is adopted on the first structurally valid packet or configured with
`beginSession(exactTenBytes)`. New sessions always require sequence 1 and S/O.
A later session mismatch latches a fault; it never silently resets the book.
`beginSession` explicitly clears the book, counters, daily IDs and fault.

Already-applied sequence prefixes are discarded; an overlapping new suffix is
applied once. Duplicate identity is based on session and sequence, not retained
payload hashes. The sender/retransmission source is assumed authoritative;
conflicting bytes for an already-consumed sequence are not detectable here.
Each new contiguous datagram suffix applies to a candidate book and publishes
atomically. Any invalid payload leaves the previous book and next sequence
intact and latches a fault.

An ahead-of-sequence packet is discarded and raises the observed high-water
sequence. Heartbeats also reveal missing tails. No out-of-order payload queue
is retained: recovery must resend the missing prefix **and** all discarded
messages through that high-water mark. `recoveryRequest()` returns the next
missing interval, capped at 65,534 messages. `RecoveryRequest::bytes()` builds
its 20-byte request header. Sending requests and obtaining replies are the
caller's responsibility; retransmitted downstream packets use `ingest` too.

`healthy()` is false during startup, gaps, latched faults, and after either
ITCH end-of-messages or a Mold end marker. Duplicate/old heartbeats cannot
clear a gap. Health returns only after contiguous reconstruction catches up
to every observed sequence. End markers retain recoverable missing tails but
never re-enable health, even after recovery completes. Data past the declared
session end or conflicting end markers fault. Late joining without history
requires recovery from sequence 1; no unvalidated snapshot bootstrap exists.

Consumers must gate fresh approvals on `freshOrderAllowed(locate)`, which
combines feed health with the session/instrument trading gate. `healthy()`
alone describes continuity, not whether a symbol is currently tradable. These
are read-only methods, preventing a consumer from overwriting the health bit.
The API is single writer and has no wall-clock timeout, network socket, own
order reconciliation, or actual risk-gateway integration. A caller needs
its own disconnect/timeout gate in addition to this sequence-based health.

## Bounds and Verification

`readItchFile(path, visitor, FileLimits)` reads standard two-byte big-endian
length prefixes. It performs bounded reads and calls the visitor only after a
complete payload validates. Defaults are 64 MiB, 100,000 messages and 65,535
bytes per payload. EOF at a record boundary is permitted; a partial prefix,
partial payload, zero length, unknown type or exceeded limit throws. Visitors
may have observed a valid prefix before an error, so callers building mutable
state must treat a failed stream as invalid. UI replay builds a local result
and limits itself to 5,000 messages.

Fixtures and their provenance are documented in
`tests/fixtures/itch/README.md`. Regenerate the binary files with
`python scripts/generate_itch_fixture.py`. The expected outcome is 17 messages,
two remaining orders and 40 executed shares. Fixtures are independent literal
bytes; expected values are not derived using a production encoder.

The GoogleTests cover exact sizes, every truncation prefix, unsupported types,
alpha/enumeration errors, high unsigned fields, 48-bit timestamps, price scale,
crossed adds, C execution prices, full/partial reductions, replacement
attribution, no mutation on rejected operations, multiple instruments,
64-bit level totals, sessions and trading controls, malformed files and read
bounds. Transport cases include duplicate overlaps, high-water recovery,
heartbeat gaps, late joins, session mismatch, terminal markers, sequence
overflow, request bytes, and transactional packet failure.

`tests/fuzz_itch.cpp` exports `LLVMFuzzerTestOneInput`. Build it separately with
Clang's `-fsanitize=fuzzer,address,undefined` plus `src/Itch.cpp` and the project
and nlohmann include paths. It exercises raw payloads, datagrams and bounded
sequences, and asserts rejection preserves reconstruction state. With
`-DQUANT_ITCH_FUZZ_STANDALONE` it instead supplies a portable corpus runner that
tries each input, every truncation, and every single-bit mutation. That mode
is a deterministic smoke check, not coverage-guided fuzzing or sanitizer proof.

This reference implementation favors inspectable correctness: datagram
transactions copy the book, and depth snapshots scan live orders. It is not a
hot-path performance claim. Whole-day replay, compressed files, full ITCH,
durable snapshots, socket recovery, and production connectivity remain outside
M2's implemented scope.
