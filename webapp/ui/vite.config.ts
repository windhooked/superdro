import preact from "@preact/preset-vite";
import tailwindcss from "@tailwindcss/vite";
import { defineConfig } from "vite";

// Builds into webapp/static, which the Go server and the Android app both serve.
// Fixed file names: the result is checked in.
export default defineConfig({
  base: "./",
  plugins: [preact(), tailwindcss()],
  server: { proxy: { "/ws": { target: "ws://127.0.0.1:8080", ws: true } } },
  build: {
    outDir: "../static",
    emptyOutDir: true,
    target: "chrome111",
    modulePreload: false,
    rollupOptions: {
      output: { entryFileNames: "app.js", chunkFileNames: "[name].js", assetFileNames: "[name][extname]" },
    },
  },
});
