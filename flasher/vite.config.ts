import { execSync } from 'node:child_process';
import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';
import tailwindcss from '@tailwindcss/vite';

// The build's name in the page's footer: the last commit that changed flasher/ and its date
function flasherBuild() {
  try {
    const out = execSync('git log -1 --format="%h %cs" -- .', { encoding: 'utf8', stdio: 'pipe' }).trim();
    return out ? out.replace(' ', ' · ') : 'no git';
  } catch {
    return 'no git';
  }
}

// Relative asset URLs: one build works at / (preview) and under a project page (/FreeHDS/ on GitHub Pages).
// An absolute base, if wanted, comes from the command line: `npm run build -- --base /FreeHDS/`.
export default defineConfig(({ command }) => ({
  base: './',
  define: { __FLASHER_BUILD__: JSON.stringify(command === 'serve' ? 'dev' : flasherBuild()) },
  plugins: [react(), tailwindcss()],
}));
