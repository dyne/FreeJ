import { defineConfig } from 'vitepress'

const guide = [
  { text: 'Install the mixer', link: '/guide/start' },
  { text: 'FreeJ edit tutorial', link: '/guide/edit' },
  { text: 'Mix a live show', link: '/guide/live' },
  { text: 'Run a browser scene', link: '/guide/browser' },
  { text: 'Moving to v2', link: '/guide/migration' },
  { text: 'History and credits', link: '/guide/history' }
]

export default defineConfig({
  title: 'FreeJ video mixer',
  description: 'A live video editor and compositor from Dyne.org, with tools for post-production mixing and titling.',
  base: process.env.BASE_PATH || '/',
  srcExclude: ['README.md', 'vendor/**', 'live/**'],
  vite: { ssr: { noExternal: ['@dyne/vite-theme'] } },
  themeConfig: {
    logo: '/dyne-mark.svg',
    nav: [
      { text: 'Guide', link: '/guide/start', activeMatch: '/guide/(start|live|browser|edit|migration)' },
      { text: 'History', link: '/guide/history' }
    ],
    sidebar: { '/guide/': [{ text: 'FreeJ video mixer', items: guide }] },
    search: { provider: 'local' },
    socialLinks: [{ icon: 'github', link: 'https://github.com/dyne/FreeJ' }]
  }
})
