# Independently Authored ITCH Fixtures

These are synthetic protocol bytes, not a Nasdaq capture or licensed market
dataset. `demo.hex` was manually transcribed from the field offsets in Nasdaq's
[TotalView-ITCH 5.0 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification.pdf),
verified 2026-09-30. One line is one payload; spaces group fields and have no wire
meaning. `demo.itch` contains those payloads with unsigned, big-endian two-byte
length prefixes. `scripts/generate_itch_fixture.py` produces the binary using
Python's `bytes.fromhex` and `struct`, independently of the C++ decoder. The
embedded CLI demo is checked byte-for-byte against this fixture.

Common headers use tracking numbers and timestamps equal to the one-based line
number. Timestamps are nanoseconds after midnight. Locate 1 maps to TEST, padded
to eight ASCII bytes. System events use locate 0.

| Line | Type | Hand-checked meaning / result |
| --- | --- | --- |
| 1 | S | O: start messages |
| 2 | R | TEST, Q/N, round lot 100, N/C/blank subtype, authenticity T, N/N/1/N, leverage 1, inverse N |
| 3 | H | T: trading, blank reason |
| 4 | S | S: system hours |
| 5 | S | Q: market hours |
| 6 | A | Buy 101, 100 shares at 100.0001 |
| 7 | F | Sell 102, 80 shares at 99.9991, MPID ABCD; crossed book remains, zero executions |
| 8 | A | Buy 103, 20 shares at 100.0001; bid level quantity 120 |
| 9 | E | Execute 30 of 101 at display price 100.0001; match 1001 |
| 10 | C | Execute 10 of 102 at 99.9986, non-printable; match 1002 |
| 11 | X | Cancel 20 of 101; 50 remain |
| 12 | U | Replace 103 with 201, buy 40 at 99.9996 |
| 13 | D | Delete 101 |
| 14 | H | H: halted, reason `T1  ` |
| 15 | S | M: end market hours |
| 16 | S | E: end system hours |
| 17 | S | C: end messages |

Final orders: 102 sell 70 at 999991 ticks with attribution ABCD, and 201 buy 40
at 999996 ticks. Displayed-order executed quantity is 40, including the 10
non-printable shares. No counterfactual crossing fills are generated. Numeric
anchors: `0x000f4241 = 1000001`, `0x000f4237 = 999991`,
`0x000f4232 = 999986`, `0x000f423c = 999996`.

Malformed fixtures are the valid first record followed by a lone prefix byte,
an incomplete payload, a zero-length record, or an unsupported `P` type. The
file reader must throw at that record and must not call its visitor for it.

MoldUDP64 test datagrams are assembled separately in the tests from these raw
payloads, with independently written network-order headers and prefixes. The
transport encoder under test is never used to manufacture expected datagrams.

`start.mold` is a single datagram (session SESSION001, sequence 1, six messages).
`recovery.moldstream` is a fuzz/test container with two-byte lengths around six
complete datagrams; this outer container is not a Nasdaq transport. Its sequence
is: initial six messages, gap at 9, overlapping recovery from 5 through 8,
recovery of 9 and 10, heartbeat 11, end marker 11. Sequence 9 and 10 are applied
only once. The end marker disables health after successful recovery. The
generator uses independent Python `struct` headers, not the C++ request encoder.
