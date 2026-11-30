import { defineConfig } from "vite";

// `npm run dev` serves the page on 5173 and forwards the WebSocket to a running
// gateway (python standins/dev_stack.py or src/gateway/server.py on 8080).
// `npm run build` writes dist/, which the gateway serves on http://localhost:8080/.
export default defineConfig({
  base: "./",
  server: { proxy: { "/ws": { target: "ws://127.0.0.1:8080", ws: true } } },
  build: { outDir: "dist", emptyOutDir: true, chunkSizeWarningLimit: 600 },
});
