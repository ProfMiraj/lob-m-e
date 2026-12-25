"""T29: the publisher catches up from the log after a Kafka outage with no gap, and never skips records."""
import re
from pathlib import Path

from lob_ops import kafka_publisher as kp

FR = len(kp.encode_frame(1, "TEST", 1))  # bytes per synthetic frame


class FlakyProducer:
    def __init__(self):
        self.up, self.sent = False, []

    def publish(self, topic, records):
        if not self.up:
            raise ConnectionError("kafka down")
        self.sent += [r.number for r in records]


def make(tmp_path, prod):
    (tmp_path / "log").mkdir(exist_ok=True)
    return kp.Publisher(tmp_path / "log", prod, tmp_path / "state.json")


def test_catches_up_after_outage_with_no_gap(tmp_path, monkeypatch):
    monkeypatch.setattr(kp, "WINDOW", 10 * FR + 7)  # many windows, frames crossing their edges
    prod = FlakyProducer()
    pub = make(tmp_path, prod)
    kp.synth(tmp_path / "log" / "VOD.evlog", 10)
    pub.step()  # Kafka absent at start
    assert prod.sent == [] and pub.lag["VOD.evlog"] == 10 * FR and pub.kafka_up == 0
    prod.up = True
    pub.step()
    assert prod.sent == list(range(1, 11)) and pub.lag["VOD.evlog"] == 0 and pub.kafka_up == 1
    prod.up = False  # outage while the core keeps appending
    kp.synth(tmp_path / "log" / "VOD.evlog", 1200)
    pub.step()
    assert pub.lag["VOD.evlog"] == 1190 * FR and f'lag_bytes{{file="VOD.evlog",status="clean"}} {1190 * FR}' in pub.metrics()
    prod.up = True
    pub.step()
    assert prod.sent == list(range(1, 1201)) and pub.lag["VOD.evlog"] == 0
    again = make(tmp_path, prod)  # restart from the checkpoint: nothing republished
    again.step()
    assert prod.sent == list(range(1, 1201))


def test_torn_tail_waits_and_corrupt_frame_stops(tmp_path):
    prod = FlakyProducer()
    prod.up = True
    pub = make(tmp_path, prod)
    frames = [kp.encode_frame(i, "BP", i) for i in range(1, 5)]
    f = tmp_path / "log" / "BP.evlog"
    f.write_bytes(b"".join(frames[:3]) + frames[3][:10])  # writer mid-append
    pub.step()
    assert prod.sent == [1, 2, 3] and pub.status["BP.evlog"] == "partial"
    f.write_bytes(b"".join(frames))
    pub.step()
    assert prod.sent == [1, 2, 3, 4] and pub.status["BP.evlog"] == "clean"
    bad = bytearray(kp.encode_frame(5, "BP", 5))
    bad[-1] ^= 0xFF  # CRC mismatch
    f.write_bytes(b"".join(frames) + bytes(bad) + kp.encode_frame(6, "BP", 6))
    pub.step()
    assert prod.sent == [1, 2, 3, 4] and pub.status["BP.evlog"] == "corrupt"


def test_non_log_file_is_ignored(tmp_path):
    prod = FlakyProducer()
    prod.up = True
    pub = make(tmp_path, prod)
    (tmp_path / "log" / "drill-marker").write_text("restore drill 123\n" * 4)
    bad = bytearray(kp.encode_frame(1, "BP", 1))
    bad[-1] ^= 0xFF  # a log whose first frame fails its CRC is corrupt, not ignored
    (tmp_path / "log" / "BP.evlog").write_bytes(bytes(bad))
    pub.step()
    assert prod.sent == [] and pub.status == {"drill-marker": "not_a_log", "BP.evlog": "corrupt"}


def test_lock_file_of_the_core_is_no_log(tmp_path):
    prod = FlakyProducer()
    prod.up = True
    pub = make(tmp_path, prod)
    kp.synth(tmp_path / "log" / "DEMO.log", 2)
    (tmp_path / "log" / "DEMO.log.lock").touch()  # empty, and in the folder for as long as the log
    pub.step()
    assert prod.sent == [1, 2] and pub.status == {"DEMO.log": "clean"}
    assert "lock" not in pub.metrics()


def test_frames_carry_documented_fields(tmp_path):
    recs, status = kp.read_frames(kp.encode_frame(42, "VOD", 7, etype=2), 0, 41, 6)
    assert status == "clean" and (recs[0].number, recs[0].symbol, recs[0].sequence, recs[0].etype) == (42, "VOD", 7, 2)


def test_the_versions_are_those_of_the_core():
    """With another one, the publisher calls each log of the core corrupt."""
    core = Path(__file__).resolve().parents[2] / "core"
    for file, name, ours in [("include/lob/model.hpp", "kEventSchemaVersion", kp.EVENT_SCHEMA),
                             ("src/log/event_log.hpp", "kFormatVersion", kp.FORMAT_VERSION)]:
        assert re.findall(rf"\b{name} = (\d+);", (core / file).read_text()) == [str(ours)], name


def test_shrink_or_rewrite_stops_the_file_until_reset(tmp_path):
    prod = FlakyProducer()
    prod.up = True
    pub = make(tmp_path, prod)
    f = tmp_path / "log" / "VOD.evlog"
    kp.synth(f, 10)
    pub.step()
    kp.synth(f, 15, symbol="OTHER")  # rewritten between steps: longer, but not an extension
    pub.step()
    assert prod.sent == list(range(1, 11)) and pub.status["VOD.evlog"] == "diverged"
    g = tmp_path / "log" / "BP.evlog"
    kp.synth(g, 10)
    pub.step()
    kp.synth(g, 5)  # shrunk ...
    pub.step()
    kp.synth(g, 20)  # ... then regrown past the old checkpoint
    pub.step()
    assert prod.sent == list(range(1, 11)) * 2 and pub.status["BP.evlog"] == "diverged"
    again = make(tmp_path, prod)  # persisted: a restart does not resume either file
    again.step()
    assert prod.sent == list(range(1, 11)) * 2 and again.status == {"BP.evlog": "diverged", "VOD.evlog": "diverged"}


def test_t09_order_and_schema_rules_stop_the_file(tmp_path):
    prod = FlakyProducer()
    prod.up = True
    pub = make(tmp_path, prod)
    log = tmp_path / "log"
    (log / "GAP.evlog").write_bytes(kp.encode_frame(1, "GAP", 1) + kp.encode_frame(3, "GAP", 2))  # record skips
    (log / "SEQ.evlog").write_bytes(kp.encode_frame(1, "SEQ", 2) + kp.encode_frame(2, "SEQ", 5))  # first seq not 1
    (log / "JMP.evlog").write_bytes(kp.encode_frame(1, "JMP", 1) + kp.encode_frame(2, "JMP", 3))  # seq jumps
    new = bytearray(kp.encode_frame(1, "V3", 1))
    new[8 + kp.PREFIX.size] = 3  # event schema 3: refused, as the core's reader does
    new[4:8] = kp.zlib.crc32(bytes(new[8:])).to_bytes(4, "little")
    (log / "V3.evlog").write_bytes(bytes(new))
    pub.step()
    assert sorted(prod.sent) == [1, 1] and pub.status == {
        "GAP.evlog": "out_of_order", "SEQ.evlog": "out_of_order", "JMP.evlog": "out_of_order", "V3.evlog": "corrupt"}
    (log / "GAP.evlog").write_bytes(kp.encode_frame(1, "GAP", 1) + kp.encode_frame(2, "GAP", 2))
    again = make(tmp_path, prod)  # persisted: even a repaired file waits for an operator reset
    again.step()
    assert sorted(prod.sent) == [1, 1] and again.status["GAP.evlog"] == "out_of_order"
