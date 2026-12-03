# The SkyPC online service. Plain HTTP on 8080: publish it only to a TLS reverse proxy (README.md).
FROM python:3.12-slim
RUN useradd --system --uid 10001 skypc && mkdir /data && chown skypc /data
COPY skypc_online.py /app/skypc_online.py
USER skypc
VOLUME /data
EXPOSE 8080
CMD ["python3", "-u", "/app/skypc_online.py", "serve", "--db", "/data/online.sqlite", "--bind", "0.0.0.0", "--port", "8080", "--trust-forwarded"]
