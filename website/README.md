# FreeJ video mixer website

Use Node 24. From this directory run `npm ci` and `npm run dev`. The Vite-powered Vue homepage and VitePress guide build together with `npm run build`. Serve that output with `npm run preview`. Set the same `BASE_PATH` (including both slashes, e.g. `/freej/`) for a project-path build and preview.

GitHub Actions builds pull requests and publishes the static output to Pages on master. The deployment reads the actual site path from GitHub Pages configuration.

The vendored npm archive is the Dyne Vite theme 0.1.0 package from the [theme repository](https://github.com/dyne/vite-theme/tree/c485943e103fc1e7a50c6f45853d190f16f57583). It includes the upstream licence and brand notices. The site builds from a standalone checkout. Fonts are bundled locally.
