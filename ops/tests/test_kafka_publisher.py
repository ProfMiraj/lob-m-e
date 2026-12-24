"""T29: the publisher catches up from the log after a Kafka outage, without gaps or duplicates."""
from lob_ops import kafka_publisher as kp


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


def test_catches_up_after_outage_without_gaps_or_duplicates(tmp_path):
    prod = FlakyProducer()
    pub = make(tmp_path, prod)
    kp.synth(tmp_path / "log" / "VOD.evlog", 10)
    pub.step()  # Kafka absent at start
    assert prod.sent == [] and pub.lag["VOD.evlog"] == 10 and pub.kafka_up == 0
    prod.up = True
    pub.step()
    assert prod.sent == list(range(1, 11)) and pub.lag["VOD.evlog"] == 0 and pub.kafka_up == 1
    prod.up = False  # outage while the core keeps appending
    kp.synth(tmp_path / "log" / "VOD.evlog", 1200)
    pub.step()
    assert pub.lag["VOD.evlog"] == 1190 and 'lag_records{file="VOD.evlog",status="clean"} 1190' in pub.metrics()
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
    pub.step()
    assert prod.sent == [] and pub.status["drill-marker"] == "not_a_log"


def test_frames_carry_documented_fields(tmp_path):
    recs, status = kp.read_frames(kp.encode_frame(42, "VOD", 7, etype=2), 0)
    assert status == "clean" and (recs[0].number, recs[0].symbol, recs[0].sequence, recs[0].etype) == (42, "VOD", 7, 2)
