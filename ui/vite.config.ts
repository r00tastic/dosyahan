import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';
import { viteSingleFile } from 'vite-plugin-singlefile';

// One self-contained HTML file: the PS5 payload embeds it as /files.html.
export default defineConfig({
  plugins: [react(), viteSingleFile()],
  build: {
    target: ['safari13', 'chrome80'],
    cssTarget: 'safari13',
    assetsInlineLimit: 100000000,
    chunkSizeWarningLimit: 4000,
    minify: 'esbuild',
    sourcemap: false,
    outDir: 'dist',
    emptyOutDir: true,
  },
  server: { port: 5173 },
});
