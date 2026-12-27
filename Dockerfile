FROM debian:bookworm-slim AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    gcc libc6-dev make && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY backend/ ./backend/
RUN make -C backend clean && make -C backend

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    curl ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /app

COPY --from=builder /app/backend/restaurant_server /app/restaurant_server
COPY frontend/ /app/frontend/
RUN mkdir -p /app/database /app/uploads/food

ENV PORT=8080
ENV DB_PATH=/app/data/restaurant.db
ENV FRONTEND_DIR=/app/frontend
ENV UPLOADS_DIR=/app/data/uploads

EXPOSE 8080
CMD ["/bin/sh", "-c", "mkdir -p /app/data/uploads/food && /app/restaurant_server"]
