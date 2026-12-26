FROM node:22-alpine

WORKDIR /app

# Zero npm dependencies — pure Node.js standard library
COPY package.json ./
COPY src ./src
COPY web-portal ./web-portal

ENV NODE_ENV=production
ENV BIND_HOST=0.0.0.0
ENV PORT=8443

EXPOSE 8443

USER node

HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
  CMD wget -qO- http://127.0.0.1:${PORT}/healthz || exit 1

CMD ["node", "src/server.mjs"]
