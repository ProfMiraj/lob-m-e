"""T31 acceptance: published eval set passes its gate; hits cite sources; off-topic is flagged."""
import json

from lob_ops import retrieval as r


def test_eval_set_meets_gate():
    ev = r.evaluate(r.Index(r.load_corpus()), json.loads(r.QUERIES.read_text(encoding="utf-8")))
    assert ev["passed"], (ev["recall"], ev["ndcg"], ev["neg_flagged"])


def test_hits_cite_path_lines_and_heading():
    res = r.Index(r.load_corpus()).search("what happens when the ring buffer is full")
    assert not res.low_confidence
    for h in res.hits:
        assert h.citation == f"{h.chunk.path}:{h.chunk.start}-{h.chunk.end} ({h.chunk.heading})"
        assert (r.REPO / h.chunk.path).is_file()


def test_off_topic_query_is_flagged():
    assert r.Index(r.load_corpus()).search("sourdough bread recipe").low_confidence
