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
at-least-once: consumers dedupe on (symbol, record). The core never talks to
Kafka, so Kafka down or absent cannot affect matching.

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
FRAME = struct.Struct("<II")  # payload length, CRC-32
PREFIX = struct.Struct("<HBQ16s")  # format version, event type, record number, symbol
SEQ_AT = 8  # EventHeader: u16 schema_version, padding, u64 sequence at offset 8 (LP64 layout)
MAX_PAYLOAD = 1 << 16  # far above sizeof(lob::Event); bounds a corrupt length
BATCH = 100  # also the most one ambiguous publish (sent, ack lost) can duplicate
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


def read_frames(data: bytes, offset: int) -> tuple[list[Record], str]:
    """Valid frames from offset on. Status: clean, partial (torn tail, wait) or corrupt (stop)."""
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
        if ver != FORMAT_VERSION:
            return out, "corrupt"
        (seq,) = struct.unpack_from("<Q", payload, PREFIX.size + SEQ_AT)
        offset = start + length
        out.append(Record(offset, number, etype, sym.rstrip(b"\0").decode("ascii", "replace"), seq, payload))
    return out, "clean"


def encode_frame(number: int, symbol: str, sequence: int, etype: int = 0, body: int = 64) -> bytes:
    event = bytearray(body)
    struct.pack_into("<HxxxxxxQQ", event, 0, 2, sequence, sequence * 1000)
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
            self._p = KP(bootstrap_servers=self.bootstrap, acks="all", linger_ms=5,
                         request_timeout_ms=30000, max_block_ms=5000, retries=0)
        try:
            futs = [self._p.send(topic, key=r.symbol.encode(), value=r.payload,
                                 headers=[("record", str(r.number).encode()), ("type", str(r.etype).encode()),
                                          ("sequence", str(r.sequence).encode())]) for r in records]
            self._p.flush(timeout=40)
            for f in futs:
                f.get(timeout=40)
        except Exception:
            self._p.close(timeout=1)  # start clean after an outage
            self._p = None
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

    def step(self) -> None:
        for path in sorted(p for p in self.log_dir.iterdir() if p.is_file() and not p.name.startswith(".")):
            cp = self.checkpoint.get(path.name, {"offset": 0, "record": 0})
            data = path.read_bytes()
            if len(data) < cp["offset"]:
                self.status[path.name] = "shrunk"  # a log is append-only; never republish over it
                continue
            records, status = read_frames(data, cp["offset"])
            if cp["offset"] == 0 and not records and status == "corrupt":
                self.status[path.name] = "not_a_log"  # e.g. a drill marker in the volume
                continue
            self.status[path.name], self.lag[path.name] = status, len(records)
            for i in range(0, len(records), BATCH):
                batch = records[i : i + BATCH]
                try:
                    self.producer.publish(self.topic, batch)
                except Exception as e:
                    self.kafka_up, self.failures = 0, self.failures + 1
                    log.warning("kafka publish failed, retrying from record %d: %s", cp["record"] + 1, e)
                    return
                self.kafka_up, self.failures = 1, 0
                cp = {"offset": batch[-1].end, "record": batch[-1].number}
                self.checkpoint[path.name] = cp
                self._save()
                self.lag[path.name] -= len(batch)

    def metrics(self) -> str:
        out = ["# TYPE lob_kafka_publisher_lag_records gauge",
               "# TYPE lob_kafka_publisher_published_record gauge",
               f"lob_kafka_publisher_kafka_up {self.kafka_up}"]
        for name in sorted(self.status):
            lbl = f'{{file="{name}",status="{self.status[name]}"}}'
            out.append(f"lob_kafka_publisher_lag_records{lbl} {self.lag.get(name, 0)}")
            out.append(f"lob_kafka_publisher_published_record{lbl} "
                       f"{self.checkpoint.get(name, {}).get('record', 0)}")
        return "\n".join(out) + "\n"


def serve_metrics(pub: Publisher, port: int) -> None:
    class H(BaseHTTPRequestHandler):
        def do_GET(self):  # noqa: N802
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
