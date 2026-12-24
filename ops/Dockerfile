FROM python:3.12-slim
WORKDIR /app
COPY . .
RUN python -m compileall -q lob_ops
# Placeholder process until the ops service exists (T30); keeps the container up for its healthcheck.
CMD ["sleep","infinity"]
