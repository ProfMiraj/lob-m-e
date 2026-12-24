FROM python:3.12-slim
WORKDIR /app
COPY requirements-kafka.txt .
RUN pip install --no-cache-dir --require-hashes -r requirements-kafka.txt
COPY . .
RUN python -m compileall -q lob_ops
# Placeholder process until the ops service exists (T30); keeps the container up for its healthcheck.
CMD ["sleep","infinity"]
