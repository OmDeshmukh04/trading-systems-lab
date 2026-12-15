"""Materialize hand-authored protocol fixtures; never imports production code."""

from pathlib import Path
import struct


def main():
    directory = Path(__file__).resolve().parents[1] / "tests" / "fixtures" / "itch"
    records = [bytes.fromhex(line) for line in (directory / "demo.hex").read_text().splitlines() if line.strip()]
    lengths = {"S": 12, "R": 39, "H": 25, "A": 36, "F": 40, "E": 31, "C": 36, "X": 23, "U": 35, "D": 19}
    assert len(records) == 17
    for index, payload in enumerate(records, 1):
        assert len(payload) == lengths[chr(payload[0])]
        assert int.from_bytes(payload[3:5], "big") == index
        assert int.from_bytes(payload[5:11], "big") == index
    assert struct.unpack_from(">I", records[5], 32)[0] == 1000001
    assert struct.unpack_from(">I", records[6], 32)[0] == 999991
    assert struct.unpack_from(">I", records[9], 32)[0] == 999986
    assert struct.unpack_from(">I", records[11], 31)[0] == 999996
    framed = [struct.pack(">H", len(payload)) + payload for payload in records]
    (directory / "demo.itch").write_bytes(b"".join(framed))
    (directory / "truncated-prefix.itch").write_bytes(framed[0] + b"\x00")
    (directory / "truncated-payload.itch").write_bytes(framed[0] + b"\x00\x27" + records[1][:-1])
    (directory / "zero-length.itch").write_bytes(framed[0] + b"\x00\x00")
    (directory / "unsupported.itch").write_bytes(framed[0] + b"\x00\x01P")

    def mold(sequence, blocks, control=None):
        count = len(blocks) if control is None else control
        return struct.pack(">10sQH", b"SESSION001", sequence, count) + b"".join(blocks)

    start = mold(1, framed[:6])
    (directory / "start.mold").write_bytes(start)
    recovery = [start, mold(9, framed[8:10]), mold(5, framed[4:8]),
                mold(9, framed[8:10]), mold(11, []), mold(11, [], 65535)]
    (directory / "recovery.moldstream").write_bytes(
        b"".join(struct.pack(">H", len(datagram)) + datagram for datagram in recovery))
    print(f"Wrote synthetic ITCH and MoldUDP64 fixtures to {directory}")


if __name__ == "__main__":
    main()
