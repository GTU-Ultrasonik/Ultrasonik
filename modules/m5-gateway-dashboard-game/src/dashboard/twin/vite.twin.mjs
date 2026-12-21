// Builds M4's 3D twin (modules/m4-motion-model-twin/twin, TypeScript + Three.js) as one ES
// module, <build>/web/twin/twin.js, which the dashboard page loads into its twin box.
// M4's sources are used as they are; this file only tells Vite to make a library of them.
//
//   cmake --build build --target twin      (runs npm ci in M4's twin folder on first use)
//
// The output folder comes from M5_TWIN_OUT (set by the CMake target). No import here, so
// Vite can be the one installed in M4's twin folder.
import path from 'node:path';

const out = process.env.M5_TWIN_OUT;
if (!out) throw new Error('M5_TWIN_OUT is not set (use: cmake --build build --target twin)');

export default {
  logLevel: 'warn',
  build: {
    target: 'es2022',
    outDir: path.resolve(out),
    emptyOutDir: true,
    copyPublicDir: false,
    chunkSizeWarningLimit: 900,
    lib: {
      entry: path.resolve(process.cwd(), 'src/index.ts'),
      formats: ['es'],
      fileName: () => 'twin.js',
    },
  },
};
