# ---- 1. build the web UI ----
FROM node:22-alpine AS web
WORKDIR /src/frontend
COPY app/frontend/package*.json ./
RUN npm ci --no-audit --no-fund
COPY app/frontend/ ./
RUN npm run build            # outputs to ../backend/web/dist

# ---- 2. build the Go backend (UI embedded) ----
FROM golang:1.27-alpine AS api
WORKDIR /src/backend
COPY app/backend/go.mod app/backend/go.sum ./
RUN go mod download
COPY app/backend/ ./
COPY --from=web /src/backend/web/dist ./web/dist
RUN CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o /relayhub . && mkdir -p /out/data

# ---- 3. minimal runtime ----
FROM gcr.io/distroless/static-debian12:nonroot
COPY --from=api /relayhub /relayhub
COPY --from=api --chown=65532:65532 /out/data /data
COPY emqx-ca.pem /etc/relayhub/emqx-ca.pem
ENV HTTP_ADDR=:8090 DB_PATH=/data/relayhub.db MQTT_CA_FILE=/etc/relayhub/emqx-ca.pem
VOLUME /data
EXPOSE 8090
HEALTHCHECK --interval=30s --timeout=5s --start-period=20s CMD ["/relayhub", "-healthcheck"]
USER nonroot
ENTRYPOINT ["/relayhub"]
