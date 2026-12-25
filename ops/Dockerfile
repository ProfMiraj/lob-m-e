FROM python:3.12.16-slim-trixie@sha256:df5f432ededef71dda688441d1e57f631b2427541ac6cce5cf65da41745d3f76
WORKDIR /app
COPY requirements-kafka.txt requirements-llm.txt ./
RUN pip install --no-cache-dir --require-hashes -r requirements-kafka.txt -r requirements-llm.txt
COPY . .
RUN python -m compileall -q lob_ops
# The approval queue and the audit log. A new volume on /data takes this owner. The user is set in
# docker-compose.yml, for the ops service only: kafka-publisher shares this image and its volume belongs to root.
RUN mkdir -p /data && chown 10001:10001 /data
CMD ["python", "-m", "lob_ops.service"]
