FROM node:22-slim AS build
WORKDIR /app
COPY package.json package-lock.json ./
RUN npm ci
COPY . .
RUN npm run build && cp -r .next/static .next/standalone/.next/static

FROM node:22-slim
WORKDIR /app
COPY --from=build --chown=node /app/.next/standalone ./
USER node
ENV NODE_ENV=production PORT=3000 HOSTNAME=0.0.0.0
EXPOSE 3000
CMD ["node", "server.js"]
