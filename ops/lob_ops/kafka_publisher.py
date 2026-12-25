"""Downstream Kafka publisher for the event log (T29). Optional, off by default.

Reads the core's event-log files (mounted read-only) in the frame format of
design-doc/02 §6.1:
    u32 payload length | u32 CRC-32 of payload | payload
    payload = u16 format version | u8 event type | u64 record number
              | 16-byte symbol, NUL-padded | event struct bytes
and publishes each record to Kafka, keyed by symbol. The value is the raw
payload; the headers carry record number, event type and gateway sequence.
A checkpoint per file, advanced only after Kafka acknowledges a batch, makes
the publisher catch up from the log after any Kafka outage. Delivery is
at-least-once: consumers dedupe on (symbol, record) and order by the record
header. The core never talks to Kafka, so Kafka down or absent cannot affect
matching.

    python -m lob_ops.kafka_publisher               # run (env below)
    python -m lob_ops.kafka_publisher synth FILE N  # write N synthetic records (tests, CI drill)

Env: LOB_LOG_DIR, LOB_KAFKA_BOOTSTRAP, LOB_KAFKA_TOPIC, LOB_KAFKA_STATE, LOB_KAFKA_METRICS_PORT.
"""
from __future__ import annotations

import json
import logging
import os
import struct
import sys
import threading
import time
import zlib
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from typing import Iterator, Protocol

FORMAT_VERSION = 1
EVENT_SCHEMA = 2  # EventHeader.schema_version, first u16 of the event struct; readers refuse others
FRAME = struct.Struct("<II")  # payload length, CRC-32
PREFIX = struct.Struct("<HBQ16s")  # format version, event type, record number, symbol
SEQ_AT = 8  # EventHeader: u16 schema_version, padding, u64 sequence at offset 8 (LP64 layout)
MAX_PAYLOAD = 1 << 16  # far above sizeof(lob::Event); bounds a corrupt length
WINDOW = 1 << 20  # bytes read at a time; > MAX_PAYLOAD + FRAME.size, so a full frame always fits
BATCH = 100  # also the most one failed publish can duplicate: its copies expire before the retry
MAX_BACKOFF = 15  # seconds between retries while Kafka is down

log = logging.getLogger("lob_ops.kafka_publisher")


@dataclass
class Record:
    end: int  # byte offset just after this frame
    number: int
    etype: int
    symbol: str
    sequence: int
    payload: bytes


def follows(previous: int, seq: int) -> bool:
    """T09 rule: a sequence repeats (one command, many events) or steps by one; a log starts at 1."""
    return (seq == previous and seq != 0) or seq == previous + 1


def read_frames(data: bytes, offset: int, record: int = 0, sequence: int = 0) -> tuple[list[Record], str]:
    """Valid frames from offset on, after (record, sequence). Status: clean, partial (torn tail,
    wait), corrupt or out_of_order (T09 scan rules: stop)."""
    out: list[Record] = []
    while offset < len(data):
        if len(data) - offset < FRAME.size:
            return out, "partial"
        length, crc = FRAME.unpack_from(data, offset)
        if length < PREFIX.size + SEQ_AT + 8 or length > MAX_PAYLOAD:
            return out, "corrupt"
        start = offset + FRAME.size
        if len(data) - start < length:
            return out, "partial"
        payload = data[start : start + length]
        if zlib.crc32(payload) != crc:
            return out, "corrupt"
        ver, etype, number, sym = PREFIX.unpack_from(payload)
        (schema,) = struct.unpack_from("<H", payload, PREFIX.size)
        if ver != FORMAT_VERSION or schema != EVENT_SCHEMA:
            return out, "corrupt"
        (seq,) = struct.unpack_from("<Q", payload, PREFIX.size + SEQ_AT)
        if number != record + 1 or not follows(sequence, seq):
            return out, "out_of_order"
        record, sequence, offset = number, seq, start + length
        out.append(Record(offset, number, etype, sym.rstrip(b"\0").decode("ascii", "replace"), seq, payload))
    return out, "clean"


def plausible(data: bytes) -> bool:
    """The file starts with a frame header of a possible length (a log, if a corrupt one)."""
    return len(data) >= FRAME.size and PREFIX.size + SEQ_AT + 8 <= FRAME.unpack_from(data)[0] <= MAX_PAYLOAD


def encode_frame(number: int, symbol: str, sequence: int, etype: int = 0, body: int = 64) -> bytes:
    event = bytearray(body)
    struct.pack_into("<HxxxxxxQQ", event, 0, EVENT_SCHEMA, sequence, sequence * 1000)
    payload = PREFIX.pack(FORMAT_VERSION, etype, number, symbol.encode().ljust(16, b"\0")) + bytes(event)
    return FRAME.pack(len(payload), zlib.crc32(payload)) + payload


def synth(path: Path, n: int, symbol: str = "TEST") -> None:
    """n records, one event per command. Deterministic, so a longer file extends a shorter one."""
    path.write_bytes(b"".join(encode_frame(i, symbol, i) for i in range(1, n + 1)))


class Producer(Protocol):
    def publish(self, topic: str, records: list[Record]) -> None:
        """Return only once Kafka has acknowledged every record; raise otherwise."""


class KafkaProducer:
    def __init__(self, bootstrap: str):
        self.bootstrap, self._p = bootstrap, None

    def publish(self, topic: str, records: list[Record]) -> None:
        from kafka import KafkaProducer as KP  # optional dependency, only in the publisher image

        if self._p is None:
            # delivery_timeout_ms (>= linger + request timeout) is under the 40 s wait below, so a
            # failed batch has expired, not still queued, when the next step sends it again.
            self._p = KP(bootstrap_servers=self.bootstrap, acks="all", linger_ms=5,
                         request_timeout_ms=30000, delivery_timeout_ms=35000, max_block_ms=5000, retries=0)
        try:
            futs = [self._p.send(topic, key=r.symbol.encode(), value=r.payload,
                                 headers=[("record", str(r.number).encode()), ("type", str(r.etype).encode()),
                                          ("sequence", str(r.sequence).encode()),
                                          ("schema", str(EVENT_SCHEMA).encode())]) for r in records]
            self._p.flush(timeout=40)
            for f in futs:
                f.get(timeout=40)
        except Exception:
            try:
                self._p.close(timeout=1)  # close() flushes first, and that raises while Kafka is down
            finally:
                self._p = None  # a new producer next step, whatever close() did
            raise


class Publisher:
    def __init__(self, log_dir: Path, producer: Producer, state: Path, topic: str = "lob.events"):
        self.log_dir, self.producer, self.state, self.topic = log_dir, producer, state, topic
        self.checkpoint: dict[str, dict] = json.loads(state.read_text()) if state.exists() else {}
        self.lag: dict[str, int] = {}
        self.status: dict[str, str] = {}
        self.kafka_up = 0
        self.failures = 0  # consecutive failed publishes, for the retry backoff

    def _save(self) -> None:
        tmp = self.state.with_suffix(".tmp")
        with tmp.open("w") as f:
            f.write(json.dumps(self.checkpoint, sort_keys=True))
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, self.state)
        d = os.open(self.state.parent, os.O_RDONLY)
        try:
            os.fsync(d)  # the rename itself survives a crash
        finally:
            os.close(d)

    def _continues(self, f, size: int, cp: dict) -> bool:
        """The file still holds the last frame we published, ending at the checkpoint offset."""
        if cp["offset"] == 0:
            return True
        if size < cp["offset"]:
            return False  # shrunk: a log is append-only
        f.seek(cp["last_start"])
        head = f.read(FRAME.size)
        if len(head) != FRAME.size:
            return False
        length, crc = FRAME.unpack(head)
        if cp["last_start"] + FRAME.size + length != cp["offset"] or crc != cp["last_crc"]:
            return False
        return zlib.crc32(f.read(length)) == crc

    def _stop(self, name: str, cp: dict, why: str) -> None:
        """diverged or out_of_order: publishing on could skip or misorder records, so stop the file
        for good. An operator resets it by deleting its entry from the state file."""
        self.checkpoint[name] = {**cp, "stopped": why}
        self._save()
        self.status[name] = why
        log.error("%s: %s after record %d; stopped until an operator resets it", name, why, cp["record"])

    def step(self) -> None:
        for path in sorted(p for p in self.log_dir.iterdir()
                           if p.is_file() and not p.name.startswith(".") and p.suffix != ".lock"):  # <log>.lock
            name = path.name
            cp = self.checkpoint.get(name, {"offset": 0, "record": 0, "sequence": 0})
            if cp.get("stopped"):
                self.status[name] = cp["stopped"]
                continue
            with path.open("rb") as f:
                size = os.fstat(f.fileno()).st_size  # T09 rule: the size taken at open bounds this pass
                if not self._continues(f, size, cp):
                    self._stop(name, cp, "diverged")
                    continue
                self.lag[name] = size - cp["offset"]
                status = "clean"
                while cp["offset"] < size:
                    base = cp["offset"]
                    want = min(WINDOW, size - base)
                    f.seek(base)
                    data = f.read(want)
                    if len(data) != want:
                        raise OSError(f"{name}: short read at {base} before size {size} taken at open")
                    records, status = read_frames(data, 0, cp["record"], cp["sequence"])
                    if base == 0 and not records and status == "corrupt" and not plausible(data):
                        status = "not_a_log"  # e.g. a drill marker in the volume
                    if status == "partial" and base + want < size:
                        status = "clean"  # a frame crosses the window edge, not a torn tail
                    for i in range(0, len(records), BATCH):
                        batch = records[i : i + BATCH]
                        try:
                            self.producer.publish(self.topic, batch)
                        except Exception as e:
                            self.kafka_up, self.failures = 0, self.failures + 1
                            self.status[name] = status
                            log.warning("kafka publish failed, retrying from record %d: %s", cp["record"] + 1, e)
                            return
                        self.kafka_up, self.failures = 1, 0
                        last = batch[-1]
                        end = base + last.end  # Record.end is relative to the window
                        cp = {"offset": end, "record": last.number, "sequence": last.sequence,
                              "last_start": end - FRAME.size - len(last.payload), "last_crc": zlib.crc32(last.payload)}
                        self.checkpoint[name] = cp
                        self._save()
                        self.lag[name] = size - end
                    if status == "out_of_order":
                        self._stop(name, cp, status)
                    if status != "clean" or not records:
                        break  # torn tail at true EOF waits; corrupt or not a log stops
                self.status[name] = status

    def metrics(self) -> str:
        out = ["# TYPE lob_kafka_publisher_lag_bytes gauge",
               "# TYPE lob_kafka_publisher_published_record gauge",
               f"lob_kafka_publisher_kafka_up {self.kafka_up}"]
        for name in sorted(self.status):
            lbl = f'{{file="{name}",status="{self.status[name]}"}}'
            out.append(f"lob_kafka_publisher_lag_bytes{lbl} {self.lag.get(name, 0)}")
            out.append(f"lob_kafka_publisher_published_record{lbl} "
                       f"{self.checkpoint.get(name, {}).get('record', 0)}")
        return "\n".join(out) + "\n"


def serve_metrics(pub: Publisher, port: int) -> None:
    class H(BaseHTTPRequestHandler):
        def do_GET(self):
            body = pub.metrics().encode()
            self.send_response(200 if self.path == "/metrics" else 404)
            self.send_header("Content-Type", "text/plain; version=0.0.4")
            self.end_headers()
            self.wfile.write(body if self.path == "/metrics" else b"")

        def log_message(self, *a):
            pass

    threading.Thread(target=HTTPServer(("0.0.0.0", port), H).serve_forever, daemon=True).start()


def main(argv: list[str]) -> int:
    if argv[:1] == ["synth"]:
        synth(Path(argv[1]), int(argv[2]))
        return 0
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    pub = Publisher(Path(os.environ.get("LOB_LOG_DIR", "event-log")),
                    KafkaProducer(os.environ.get("LOB_KAFKA_BOOTSTRAP", "kafka:9092")),
                    Path(os.environ.get("LOB_KAFKA_STATE", "kafka-publisher.json")),
                    os.environ.get("LOB_KAFKA_TOPIC", "lob.events"))
    serve_metrics(pub, int(os.environ.get("LOB_KAFKA_METRICS_PORT", "9101")))
    while True:
        pub.step()
        time.sleep(min(MAX_BACKOFF, 2 ** pub.failures))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
